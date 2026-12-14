# Builds the C reader (vcol/libvcol9.so) and its test/fuzz tools. No other native code is needed.
CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra -Werror -std=gnu11
SAN     ?=
SRC     = native/vcol9_read.c
HDR     = native/vcol9_read.h

all: vcol/libvcol9.so

vcol/libvcol9.so: $(SRC) $(HDR)
	$(CC) $(CFLAGS) $(SAN) -shared -fPIC $(SRC) -o $@ -ldl -lz -lm -lpthread

clean:
	rm -f vcol/libvcol9.so fuzz/fuzz_vcol9 fuzz/replay9 tests/threads_check tests/threads_check_asan

.PHONY: all clean

# libFuzzer harness (needs clang). Checksums are skipped in this build only, so mutations reach the decoders.
fuzz9: fuzz/fuzz_vcol9.c $(SRC) $(HDR)
	clang -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -DVCOL_FUZZ_SKIP_CRC -std=gnu11 \
	    fuzz/fuzz_vcol9.c $(SRC) -o fuzz/fuzz_vcol9 -ldl -lz -lm -lpthread

# replay saved inputs without libFuzzer (any compiler with sanitizers): ./fuzz/replay9 FILE...
replay9: fuzz/replay_main.c fuzz/fuzz_vcol9.c $(SRC)
	$(CC) -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -DVCOL_FUZZ_SKIP_CRC -std=gnu11 \
	    fuzz/replay_main.c fuzz/fuzz_vcol9.c $(SRC) -o fuzz/replay9 -ldl -lz -lm -lpthread

# thread checks for the parallel reader
tsan9: tests/threads_check.c $(SRC) $(HDR)
	clang -g -O1 -fsanitize=thread -std=gnu11 tests/threads_check.c $(SRC) -o tests/threads_check -ldl -lz -lm -lpthread

asan9: tests/threads_check.c $(SRC) $(HDR)
	$(CC) -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -std=gnu11 tests/threads_check.c $(SRC) -o tests/threads_check_asan -ldl -lz -lm -lpthread

.PHONY: fuzz9 replay9 tsan9 asan9

# distributable wheel (needs: pip install build setuptools wheel). The C library is optional at install time.
wheel:
	python -m pip wheel . --no-deps -w dist
.PHONY: wheel
