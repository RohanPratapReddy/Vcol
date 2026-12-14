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

# ---- VCL9 reader (vcol9_read.c)
libvcol9.so: vcol9_read.c vcol9_read.h
	$(CC) $(CFLAGS) $(SAN) -shared -fPIC vcol9_read.c -o $@ -ldl -lz -lm -lpthread

fuzz9: fuzz/fuzz_vcol9.c vcol9_read.c vcol9_read.h
	clang -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -DVCOL_FUZZ_SKIP_CRC -std=gnu11 \
	    fuzz/fuzz_vcol9.c vcol9_read.c -o fuzz/fuzz_vcol9 -ldl -lz -lm -lpthread

replay9: fuzz/replay_main.c fuzz/fuzz_vcol9.c vcol9_read.c
	$(CC) -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -DVCOL_FUZZ_SKIP_CRC -std=gnu11 \
	    fuzz/replay_main.c fuzz/fuzz_vcol9.c vcol9_read.c -o fuzz/replay9 -ldl -lz -lm -lpthread

.PHONY: fuzz9 replay9

tsan9: tests/threads_check.c vcol9_read.c vcol9_read.h
	clang -g -O1 -fsanitize=thread -std=gnu11 tests/threads_check.c vcol9_read.c -o tests/threads_check -ldl -lz -lm -lpthread

asan9: tests/threads_check.c vcol9_read.c vcol9_read.h
	$(CC) -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -std=gnu11 tests/threads_check.c vcol9_read.c -o tests/threads_check_asan -ldl -lz -lm -lpthread

.PHONY: tsan9 asan9
