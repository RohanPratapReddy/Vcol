# Builds the shared library used by the Python wrapper and the standalone `vcol` tool.
CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra -Werror -std=gnu11
SAN     ?=

all: vcol libvcol_core.so

libvcol_core.so: vcol_core.c vcol_core.h
	$(CC) $(CFLAGS) $(SAN) -shared -fPIC vcol_core.c -o $@

vcol: vcol_cli.c vcol_read.c vcol_read.h vcol_core.c vcol_core.h
	$(CC) $(CFLAGS) $(SAN) vcol_cli.c vcol_read.c vcol_core.c -o $@ -ldl -lz -lm

clean:
	rm -f vcol libvcol_core.so

.PHONY: all clean
