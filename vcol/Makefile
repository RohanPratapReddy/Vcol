# Builds the C reader (libvcol9.so) and its test/fuzz tools. No other native code is needed.
CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra -Werror -std=gnu11
SAN     ?=

all: libvcol9.so

libvcol9.so: vcol9_read.c vcol9_read.h
	$(CC) $(CFLAGS) $(SAN) -shared -fPIC vcol9_read.c -o $@ -ldl -lz -lm -lpthread

clean:
	rm -f libvcol9.so fuzz/fuzz_vcol9 fuzz/replay9 tests/threads_check tests/threads_check_asan

.PHONY: all clean

# libFuzzer harness (needs clang). Checksums are skipped in this build only, so mutations reach the decoders.
fuzz9: fuzz/fuzz_vcol9.c vcol9_read.c vcol9_read.h
	clang -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -DVCOL_FUZZ_SKIP_CRC -std=gnu11 \
	    fuzz/fuzz_vcol9.c vcol9_read.c -o fuzz/fuzz_vcol9 -ldl -lz -lm -lpthread

# replay saved inputs without libFuzzer (any compiler with sanitizers): ./fuzz/replay9 FILE...
replay9: fuzz/replay_main.c fuzz/fuzz_vcol9.c vcol9_read.c
	$(CC) -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -DVCOL_FUZZ_SKIP_CRC -std=gnu11 \
	    fuzz/replay_main.c fuzz/fuzz_vcol9.c vcol9_read.c -o fuzz/replay9 -ldl -lz -lm -lpthread

# thread checks for the parallel reader
tsan9: tests/threads_check.c vcol9_read.c vcol9_read.h
	clang -g -O1 -fsanitize=thread -std=gnu11 tests/threads_check.c vcol9_read.c -o tests/threads_check -ldl -lz -lm -lpthread

asan9: tests/threads_check.c vcol9_read.c vcol9_read.h
	$(CC) -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -std=gnu11 tests/threads_check.c vcol9_read.c -o tests/threads_check_asan -ldl -lz -lm -lpthread

.PHONY: fuzz9 replay9 tsan9 asan9

# distributable wheel (needs: pip install build setuptools wheel). The C library is optional at install time.
wheel:
	python -m pip wheel . --no-deps -w dist
.PHONY: wheel
