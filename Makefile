CC      = gcc
CFLAGS  = -Wall -Wextra -Wpedantic -std=c11 -g
TARGET  = minishell

.PHONY: all clean valgrind

all: $(TARGET)

$(TARGET): shell.c shell.h
	$(CC) $(CFLAGS) -o $@ shell.c

valgrind: $(TARGET)
	valgrind --leak-check=full --track-origins=yes ./$(TARGET)

clean:
	rm -f $(TARGET)
