CC ?= cc
CFLAGS ?= -O3 -march=native -Wall -Wextra -pedantic -std=c11 -D_POSIX_C_SOURCE=200809L

.PHONY: all clean test benchmark
all: crg

crg: src/crg.c src/regex_engine.c src/regex_engine.h
	$(CC) $(CFLAGS) -o $@ src/crg.c src/regex_engine.c

test: crg
	python3 tests/test_crg.py

benchmark: crg
	python3 tests/benchmark_crg.py

clean:
	rm -f crg
