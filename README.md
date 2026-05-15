# Mini Shell (C)

A UNIX-like command-line shell written in C.

## Features
- **Piping** — chain commands with `|`
- **I/O Redirection** — `<`, `>`, `>>`
- **Background processes** — append `&`
- **Built-ins** — `cd [dir]`, `exit [code]`
- **Signal handling** — `SIGCHLD` reaps background children; `SIGINT` ignored in shell

## Build
```
make
```

## Run
```
./minishell
```

## Valgrind
```
make valgrind
```

## Examples
```sh
/home/user $ ls -la | grep ".c" > out.txt
/home/user $ cat < out.txt
/home/user $ sleep 5 &
[bg] 12345
/home/user $ cd /tmp
/tmp $ exit
```
