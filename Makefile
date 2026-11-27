CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra -pedantic -std=c11 -D_POSIX_C_SOURCE=200809L

.PHONY: all clean test
all: crg

crg: src/crg.c src/regex_engine.c src/regex_engine.h
	$(CC) $(CFLAGS) -o $@ src/crg.c src/regex_engine.c

test: crg
	python3 tests/test_crg.py

clean:
	rm -f crg
