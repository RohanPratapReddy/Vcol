# vcol, version 5 (v0.0.0): the C library (vcol/src/vcol/vcol.c, vcol/src/vcol/vcol.h), the command line tool (vcol/src/cli/cli.c)
# and the independent checking reader (vcol/src/vcol/check.c). Needs zstd (with ZDICT), zlib and OpenSSL's libcrypto (signatures).
#   make -f vcol/mkfile/Makefile                 build/vcol (the tool), build/lib/libvcol.a, libvcol.so and vcol.pc
#   make -f vcol/mkfile/Makefile check           run test suite and cross-check both readers on CHECK_FILES
#   make -f vcol/mkfile/Makefile asan            the same tool, test suite and cross-check with AddressSanitizer and UBSan
#   make -f vcol/mkfile/Makefile fuzz            libFuzzer targets build/fuzz_read, fuzz_patch, fuzz_cross (clang)
#   make -f vcol/mkfile/Makefile replay          the same without libFuzzer
#   make -f vcol/mkfile/Makefile install PREFIX=/usr/local
TOP         := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/..)
REPO        := $(abspath $(TOP)/..)
VERSION      = 0.0.0
CC          ?= gcc
CFLAGS      ?= -O2
WARN         = -Wall -Wextra -Werror -std=gnu11 -Wno-missing-field-initializers -ffp-contract=off
ZSTD_CFLAGS ?=
ZSTD_LIBS   ?= -lzstd
LIBS         = $(ZSTD_LIBS) -lcrypto -ldl -lz -lm -lpthread
PREFIX      ?= /usr/local
B            = $(REPO)/build
CHECK_FILES ?= $(REPO)/conformance/*.vcol

all: $(B)/vcol lib

$(B)/vcol.o: $(TOP)/src/vcol/vcol.c $(TOP)/src/vcol/vcol.h
	mkdir -p $(B)
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) -fPIC -c $(TOP)/src/vcol/vcol.c -o $@

$(B)/vcol: $(TOP)/src/cli/cli.c $(B)/vcol.o
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) $(TOP)/src/cli/cli.c $(B)/vcol.o -o $@ $(LIBS)

lib: $(B)/lib/libvcol.a $(B)/lib/libvcol.so $(B)/lib/vcol.pc

$(B)/lib/libvcol.a: $(B)/vcol.o
	mkdir -p $(B)/lib
	rm -f $@ && ar rcs $@ $(B)/vcol.o

$(B)/lib/libvcol.so: $(B)/vcol.o
	mkdir -p $(B)/lib
	$(CC) -shared $(B)/vcol.o -o $@ $(LIBS)

$(B)/lib/vcol.pc: $(TOP)/mkfile/Makefile
	mkdir -p $(B)/lib
	printf 'prefix=$(PREFIX)\nlibdir=$${prefix}/lib\nincludedir=$${prefix}/include\n\nName: vcol\nDescription: reader and writer for .vcol columnar files\nVersion: $(VERSION)\nLibs: -L$${libdir} -lvcol\nLibs.private: $(LIBS)\nCflags: -I$${includedir}\n' > $@

# the independent checker and the program that compares both readers
$(B)/check.o: $(TOP)/src/vcol/check.c
	mkdir -p $(B)
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) -c $(TOP)/src/vcol/check.c -o $@

$(B)/cross: $(TOP)/src/tests/cross.c $(B)/vcol.o $(B)/check.o
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) $(TOP)/src/tests/cross.c $(B)/vcol.o $(B)/check.o -o $@ $(LIBS)

$(B)/make_vectors: $(REPO)/conformance/make_vectors.c $(B)/vcol.o
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) $(REPO)/conformance/make_vectors.c $(B)/vcol.o -o $@ $(LIBS)

$(B)/test: $(TOP)/src/tests/test.c $(B)/vcol.o
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) $(TOP)/src/tests/test.c $(B)/vcol.o -o $@ $(LIBS)

vectors: $(B)/make_vectors
	cd $(REPO) && rm -f conformance/*.vcol conformance/*.json && $(B)/make_vectors conformance

check: $(B)/vcol $(B)/test $(B)/cross
	cd $(REPO) && $(B)/test
	cd $(REPO) && $(B)/cross $(CHECK_FILES)
	cd $(REPO) && $(B)/cross --fuzz $(CHECK_FILES)

SAN = -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer
asan:
	mkdir -p $(B)/asan
	$(CC) $(SAN) $(WARN) $(ZSTD_CFLAGS) -c $(TOP)/src/vcol/vcol.c -o $(B)/asan/vcol.o
	$(CC) $(SAN) $(WARN) $(ZSTD_CFLAGS) $(TOP)/src/cli/cli.c $(B)/asan/vcol.o -o $(B)/asan/vcol $(LIBS)
	$(CC) $(SAN) $(WARN) $(ZSTD_CFLAGS) $(TOP)/src/tests/test.c $(B)/asan/vcol.o -o $(B)/asan/test $(LIBS)
	$(CC) $(SAN) $(WARN) $(ZSTD_CFLAGS) $(TOP)/src/tests/cross.c $(B)/asan/vcol.o $(TOP)/src/vcol/check.c -o $(B)/asan/cross $(LIBS)
	cd $(REPO) && $(B)/asan/test
	cd $(REPO) && $(B)/asan/cross $(CHECK_FILES)

# fuzzing: checksums are off in these builds so that changed bytes reach the decoders
FUZZ_C = -g -O1 -fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=undefined -DFUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION $(WARN) $(ZSTD_CFLAGS)
FUZZ   = -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -DFUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION $(WARN) $(ZSTD_CFLAGS)
fuzz:
	mkdir -p $(B)/fuzz
	clang $(FUZZ_C) -c $(TOP)/src/vcol/vcol.c -o $(B)/fuzz/vcol.o
	clang $(FUZZ) -DFUZZ_READ $(TOP)/src/fuzz/fuzz.c $(B)/fuzz/vcol.o -o $(B)/fuzz_read $(LIBS)
	clang $(FUZZ) -DFUZZ_PATCH $(TOP)/src/fuzz/fuzz.c $(B)/fuzz/vcol.o -o $(B)/fuzz_patch $(LIBS)
	clang $(FUZZ) -DFUZZ_CROSS $(TOP)/src/fuzz/fuzz.c $(B)/fuzz/vcol.o $(TOP)/src/vcol/check.c -o $(B)/fuzz_cross $(LIBS)

REPLAY = $(SAN) -DFUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION -DFUZZ_REPLAY $(WARN) $(ZSTD_CFLAGS)
replay:
	mkdir -p $(B)/replay
	$(CC) $(REPLAY) -c $(TOP)/src/vcol/vcol.c -o $(B)/replay/vcol.o
	$(CC) $(REPLAY) -DFUZZ_READ $(TOP)/src/fuzz/fuzz.c $(B)/replay/vcol.o -o $(B)/replay_read $(LIBS)
	$(CC) $(REPLAY) -DFUZZ_PATCH $(TOP)/src/fuzz/fuzz.c $(B)/replay/vcol.o -o $(B)/replay_patch $(LIBS)
	$(CC) $(REPLAY) -DFUZZ_CROSS $(TOP)/src/fuzz/fuzz.c $(B)/replay/vcol.o $(TOP)/src/vcol/check.c -o $(B)/replay_cross $(LIBS)

install: all
	rm -f $(B)/lib/vcol.pc && $(MAKE) -f $(TOP)/mkfile/Makefile --no-print-directory $(B)/lib/vcol.pc PREFIX=$(PREFIX)
	install -d $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(PREFIX)/lib/pkgconfig $(DESTDIR)$(PREFIX)/include
	install -m 755 $(B)/vcol $(DESTDIR)$(PREFIX)/bin/vcol
	install -m 755 $(B)/lib/libvcol.so $(DESTDIR)$(PREFIX)/lib/libvcol.so
	install -m 644 $(B)/lib/libvcol.a $(DESTDIR)$(PREFIX)/lib/libvcol.a
	install -m 644 $(B)/lib/vcol.pc $(DESTDIR)$(PREFIX)/lib/pkgconfig/vcol.pc
	install -m 644 $(TOP)/src/vcol/vcol.h $(DESTDIR)$(PREFIX)/include/vcol.h

clean:
	rm -rf $(B)

.PHONY: all lib vectors check asan fuzz replay install clean
