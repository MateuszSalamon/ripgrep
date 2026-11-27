# ICU provides versioned, locale-independent Unicode simple case folding.
CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra -std=c11 -D_POSIX_C_SOURCE=200809L
ICU_CFLAGS := $(shell pkg-config --cflags icu-uc 2>/dev/null)
ICU_LIBS := $(shell pkg-config --libs icu-uc 2>/dev/null)

ifeq ($(strip $(ICU_LIBS)),)
$(error ICU development files are required (pkg-config icu-uc))
endif

.PHONY: all clean test benchmark
all: crg

crg: src/crg.c src/regex_engine.c src/regex_engine.h
	$(CC) $(CFLAGS) $(ICU_CFLAGS) -o $@ src/crg.c src/regex_engine.c $(ICU_LIBS)

test: crg
	python3 tests/test_crg.py

benchmark: crg
	python3 tests/benchmark_crg.py

clean:
	rm -f crg
