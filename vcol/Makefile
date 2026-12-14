# Builds the shared library used by the Python wrapper and the standalone `vcol` tool.
CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra -Werror -std=gnu11
SAN     ?=

all: vcol libvcol_core.so

libvcol_core.so: vcol_core.c vcol_core.h vcol_read.c vcol_read.h
	$(CC) $(CFLAGS) $(SAN) -shared -fPIC vcol_core.c vcol_read.c -o $@ -ldl -lz -lm

vcol: vcol_cli.c vcol_read.c vcol_read.h vcol_core.c vcol_core.h
	$(CC) $(CFLAGS) $(SAN) vcol_cli.c vcol_read.c vcol_core.c -o $@ -ldl -lz -lm

clean:
	rm -f vcol libvcol_core.so

.PHONY: all clean

# libFuzzer harness (needs clang). CRC checks are skipped in this build only.
fuzz: fuzz/fuzz_reader.c vcol_read.c vcol_core.c vcol_read.h vcol_core.h
	clang -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -DVCOL_FUZZ_SKIP_CRC -std=gnu11 \
	    fuzz/fuzz_reader.c vcol_read.c vcol_core.c -o fuzz/fuzz_reader -ldl -lz -lm

.PHONY: fuzz

# replay saved fuzz inputs without libFuzzer (any compiler with sanitizers)
replay: fuzz/replay_main.c fuzz/fuzz_reader.c vcol_read.c vcol_core.c
	$(CC) -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -DVCOL_FUZZ_SKIP_CRC -std=gnu11 \
	    fuzz/replay_main.c fuzz/fuzz_reader.c vcol_read.c vcol_core.c -o fuzz/replay -ldl -lz -lm

.PHONY: replay
