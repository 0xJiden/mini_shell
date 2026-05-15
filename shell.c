#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#include "shell.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include <signal.h>
#include <fcntl.h>
#include <errno.h>

#define MAX_INPUT 1024
#define MAX_ARGS  128
#define MAX_PIPES 16

static void sigchld_handler(int sig) {
    (void)sig;
    /* Reap background children without blocking */
    while (waitpid(-1, NULL, WNOHANG) > 0)
        ;
}

/* ── built-ins ─────────────────────────────────────────────────────────── */

static int builtin_cd(char **args) {
    const char *dir = args[1] ? args[1] : getenv("HOME");
    if (!dir) dir = "/";
    if (chdir(dir) != 0) {
        perror("cd");
        return 1;
    }
    return 0;
}

static int builtin_exit(char **args) {
    int code = args[1] ? atoi(args[1]) : 0;
    exit(code);
}

static const struct { const char *name; int (*fn)(char **); } builtins[] = {
    { "cd",   builtin_cd   },
    { "exit", builtin_exit },
    { NULL,   NULL         }
};

static int try_builtin(char **args) {
    for (int i = 0; builtins[i].name; i++)
        if (strcmp(args[0], builtins[i].name) == 0)
            return builtins[i].fn(args), 1;
    return 0;
}

/* ── tokeniser ─────────────────────────────────────────────────────────── */

/* Split line into argv; return argc. Caller must free argv[0..n-1] strings. */
static int tokenise(char *line, char **argv, int max) {
    int n = 0;
    char *tok = strtok(line, " \t\n");
    while (tok && n < max - 1) {
        argv[n++] = strdup(tok);
        tok = strtok(NULL, " \t\n");
    }
    argv[n] = NULL;
    return n;
}

static void free_args(char **args) {
    for (int i = 0; args[i]; i++) free(args[i]);
}

/* ── I/O redirection helpers ───────────────────────────────────────────── */

typedef struct {
    char *in_file;   /* < */
    char *out_file;  /* > */
    int   append;    /* >> */
} Redirect;

/* Strip redirection tokens from args[], fill rd. Returns new argc. */
static int parse_redirects(char **args, int argc, Redirect *rd) {
    rd->in_file = rd->out_file = NULL;
    rd->append  = 0;
    int j = 0;
    for (int i = 0; i < argc; i++) {
        if (strcmp(args[i], "<") == 0 && i + 1 < argc) {
            rd->in_file = args[++i];
        } else if (strcmp(args[i], ">>") == 0 && i + 1 < argc) {
            rd->out_file = args[++i]; rd->append = 1;
        } else if (strcmp(args[i], ">") == 0 && i + 1 < argc) {
            rd->out_file = args[++i]; rd->append = 0;
        } else {
            args[j++] = args[i];
        }
    }
    args[j] = NULL;
    return j;
}

static void apply_redirects(const Redirect *rd) {
    if (rd->in_file) {
        int fd = open(rd->in_file, O_RDONLY);
        if (fd < 0) { perror(rd->in_file); exit(1); }
        dup2(fd, STDIN_FILENO); close(fd);
    }
    if (rd->out_file) {
        int flags = O_WRONLY | O_CREAT | (rd->append ? O_APPEND : O_TRUNC);
        int fd = open(rd->out_file, flags, 0644);
        if (fd < 0) { perror(rd->out_file); exit(1); }
        dup2(fd, STDOUT_FILENO); close(fd);
    }
}

/* ── single-command executor ───────────────────────────────────────────── */

static void exec_simple(char **args, int argc, int background) {
    Redirect rd;
    argc = parse_redirects(args, argc, &rd);
    if (argc == 0) return;

    if (try_builtin(args)) return;

    pid_t pid = fork();
    if (pid < 0) { perror("fork"); return; }

    if (pid == 0) {
        /* child */
        if (background) {
            /* detach from controlling terminal input */
            int devnull = open("/dev/null", O_RDONLY);
            if (devnull >= 0) { dup2(devnull, STDIN_FILENO); close(devnull); }
        }
        apply_redirects(&rd);
        execvp(args[0], args);
        fprintf(stderr, "%s: %s\n", args[0], strerror(errno));
        exit(127);
    }

    /* parent */
    if (!background) {
        int status;
        waitpid(pid, &status, 0);
    } else {
        printf("[bg] %d\n", pid);
    }
}

/* ── pipeline executor ─────────────────────────────────────────────────── */

/* segments[i] is a NULL-terminated argv for pipe stage i */
static void exec_pipeline(char **segments[], int nseg, int background) {
    if (nseg == 1) {
        /* count args */
        int argc = 0; while (segments[0][argc]) argc++;
        exec_simple(segments[0], argc, background);
        return;
    }

    int pipes[MAX_PIPES][2];
    for (int i = 0; i < nseg - 1; i++) {
        if (pipe(pipes[i]) < 0) { perror("pipe"); return; }
    }

    pid_t pids[MAX_PIPES + 1];

    for (int i = 0; i < nseg; i++) {
        int argc = 0; while (segments[i][argc]) argc++;
        Redirect rd;
        argc = parse_redirects(segments[i], argc, &rd);

        pids[i] = fork();
        if (pids[i] < 0) { perror("fork"); return; }

        if (pids[i] == 0) {
            /* wire up pipe ends */
            if (i > 0)        { dup2(pipes[i-1][0], STDIN_FILENO);  }
            if (i < nseg - 1) { dup2(pipes[i][1],   STDOUT_FILENO); }

            /* close all pipe fds in child */
            for (int k = 0; k < nseg - 1; k++) {
                close(pipes[k][0]); close(pipes[k][1]);
            }

            apply_redirects(&rd);
            execvp(segments[i][0], segments[i]);
            fprintf(stderr, "%s: %s\n", segments[i][0], strerror(errno));
            exit(127);
        }
    }

    /* parent: close all pipe fds */
    for (int i = 0; i < nseg - 1; i++) {
        close(pipes[i][0]); close(pipes[i][1]);
    }

    if (!background) {
        for (int i = 0; i < nseg; i++) waitpid(pids[i], NULL, 0);
    } else {
        printf("[bg pipeline] %d…%d\n", pids[0], pids[nseg-1]);
    }
}

/* ── line parser: splits on '|' ────────────────────────────────────────── */

static void execute_line(char *line) {
    /* check background */
    int len = strlen(line);
    int background = 0;
    while (len > 0 && (line[len-1] == '\n' || line[len-1] == ' ')) len--;
    if (len > 0 && line[len-1] == '&') {
        background = 1; line[--len] = '\0';
    }

    /* split on '|' */
    char *args_storage[MAX_PIPES + 1][MAX_ARGS];
    char **seg_ptrs[MAX_PIPES + 1];
    int nseg = 0;

    char *rest = line;
    char *pipe_tok;
    while ((pipe_tok = strsep(&rest, "|")) != NULL && nseg < MAX_PIPES) {
        /* skip empty segments */
        while (*pipe_tok == ' ') pipe_tok++;
        if (*pipe_tok == '\0') continue;
        tokenise(pipe_tok, args_storage[nseg], MAX_ARGS);
        seg_ptrs[nseg] = args_storage[nseg];
        nseg++;
    }

    if (nseg == 0) return;

    exec_pipeline(seg_ptrs, nseg, background);

    /* free duplicated strings */
    for (int i = 0; i < nseg; i++)
        free_args(args_storage[i]);
}

/* ── main loop ─────────────────────────────────────────────────────────── */

int main(void) {
    struct sigaction sa;
    sa.sa_handler = sigchld_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART | SA_NOCLDSTOP;
    sigaction(SIGCHLD, &sa, NULL);

    /* Ignore Ctrl-C in the shell itself */
    signal(SIGINT, SIG_IGN);

    char input[MAX_INPUT];

    while (1) {
        char cwd[256];
        if (getcwd(cwd, sizeof cwd))
            printf("\033[1;32m%s\033[0m $ ", cwd);
        else
            printf("$ ");
        fflush(stdout);

        if (!fgets(input, sizeof input, stdin)) {
            printf("\n");
            break;
        }

        /* skip blank lines */
        char *trimmed = input;
        while (*trimmed == ' ' || *trimmed == '\t') trimmed++;
        if (*trimmed == '\n' || *trimmed == '\0') continue;

        execute_line(trimmed);
    }

    return 0;
}


