# Makefile - ocsh : mini-shell en C
#
#   make         compile l'exécutable ./ocsh
#   make run     compile puis lance le shell
#   make test    lance les tests automatiques (code/tests.sh)
#   make clean   supprime les fichiers générés

CC      = gcc
# _DEFAULT_SOURCE : active les fonctions POSIX (strdup, setenv, sigaction,
# tcsetpgrp...) qui sont masquées par -std=c11 sous Linux/glibc.
CFLAGS  = -Wall -Wextra -std=c11 -D_DEFAULT_SOURCE -g
TARGET  = ocsh
SRCS    = code/main.c code/parser.c code/exec.c code/jobs.c \
          code/lineedit.c code/script.c
OBJS    = $(SRCS:.c=.o)

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS)

# Chaque .c est compilé en .o ; tout recompiler si ocsh.h change
code/%.o: code/%.c code/ocsh.h
	$(CC) $(CFLAGS) -c $< -o $@

run: $(TARGET)
	./$(TARGET)

test: $(TARGET)
	sh code/tests.sh

clean:
	rm -f $(TARGET) $(OBJS)
	rm -rf $(TARGET).dSYM

.PHONY: all run test clean
