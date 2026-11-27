CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra -std=c11 -D_POSIX_C_SOURCE=200809L

.PHONY: all clean
all: crg

crg: src/crg.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f crg
