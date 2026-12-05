# One-pass 8086 assembler / simulator / calculator (C11)
CC      ?= gcc
CFLAGS  ?= -std=c11 -O2 -Wall -Wextra -pedantic -D_POSIX_C_SOURCE=200809L
SRC     := src/util.c src/assembler.c src/simulator.c src/calculator.c
OBJ     := $(SRC:.c=.o)

all: onepass

onepass: $(OBJ) src/main.o
	$(CC) $(CFLAGS) -o $@ $^

tests/test_onepass: $(OBJ) tests/test_onepass.o
	$(CC) $(CFLAGS) -Isrc -o $@ $^

%.o: %.c
	$(CC) $(CFLAGS) -Isrc -c $< -o $@

test: tests/test_onepass onepass
	./tests/test_onepass
	sh tests/cli_tests.sh ./onepass

clean:
	rm -f $(OBJ) src/main.o tests/test_onepass tests/test_onepass.o onepass *.com *.lst

.PHONY: all test clean
