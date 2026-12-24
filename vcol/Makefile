# vcol, version 5 (v0.0.0): the C library (vcol/src/vcol/vcol.c, vcol/src/vcol/vcol.h)
# and the independent checking reader (vcol/src/vcol/checks/check.c). Needs zstd (with ZDICT), zlib and OpenSSL's libcrypto (signatures).
#   make -f vcol/Makefile                 .dmp/build/lib/libvcol.a, libvcol.so and vcol.pc
#   make -f vcol/Makefile check           run test suite and cross-check both readers on CHECK_FILES
#   make -f vcol/Makefile asan            the test suite and cross-check with AddressSanitizer and UBSan
#   make -f vcol/Makefile fuzz            libFuzzer targets .dmp/build/fuzz_read, fuzz_patch, fuzz_cross (clang)
#   make -f vcol/Makefile replay          the same without libFuzzer
#   make -f vcol/Makefile install PREFIX=/usr/local
TOP         := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
REPO        := $(abspath $(TOP)/..)
VERSION      = 0.0.0
CC          ?= gcc
CFLAGS      ?= -O2
WARN         = -DVCOL_SAFE_RUST -Wall -Wextra -Werror -std=gnu11 -Wno-missing-field-initializers -ffp-contract=off
ZSTD_CFLAGS ?=
ZSTD_LIBS   ?= -lzstd
UNAME_S     := $(shell uname -s 2>/dev/null || echo Unknown)
ifneq (,$(filter MINGW% MSYS% CYGWIN%,$(UNAME_S)))
    LIBS     = $(ZSTD_LIBS) -lcrypto -lz -lm -ladvapi32 -lws2_32 -luserenv -lntdll -ldbghelp -lsynchronization
    RUST_TARGET ?= x86_64-pc-windows-gnu
    PICFLAG  =
else ifneq (,$(filter Darwin FreeBSD OpenBSD NetBSD DragonFly,$(UNAME_S)))
    LIBS     = $(ZSTD_LIBS) -lcrypto -lz -lm -lpthread
    PICFLAG  = -fPIC
else
    LIBS     = $(ZSTD_LIBS) -lcrypto -ldl -lz -lm -lpthread
    PICFLAG  = -fPIC
endif
PREFIX      ?= /usr/local
B            = $(REPO)/.dmp/build
# small files of which every byte is changed in turn
BYTE_FILES  ?= $(REPO)/.dmp/conformance/arrays_media.vcol $(REPO)/.dmp/conformance/lzma_optimize.vcol
CHECK_FILES ?= $(REPO)/.dmp/conformance/*.vcol

# the reader in Rust that every file from others goes through first (w5set_open_safe). Needs cargo
SAFE = $(TOP)/src/vcol/_safe
RUST = $(B)/rust/$(if $(RUST_TARGET),$(RUST_TARGET)/)release/libvcol_safe_ffi.a
SYSLIBS := $(LIBS)
override LIBS := $(RUST) $(LIBS)
$(RUST): $(wildcard $(SAFE)/src/*.rs $(SAFE)/ffi/src/*.rs) $(SAFE)/Cargo.toml $(SAFE)/ffi/Cargo.toml $(SAFE)/Cargo.lock
	cargo build --release --locked -p vcol-safe-ffi $(if $(RUST_TARGET),--target $(RUST_TARGET)) --manifest-path $(SAFE)/Cargo.toml --target-dir $(B)/rust

all: lib
$(B)/lib/libvcol.so $(B)/test $(B)/cross $(B)/make_vectors $(B)/safe asan fuzz replay install: $(RUST)

$(B)/vcol.o: $(TOP)/src/vcol/vcol.c $(TOP)/src/vcol/vcol.h $(TOP)/src/vcol/utils/utils.c $(TOP)/src/vcol/utils/utils.h $(wildcard $(TOP)/src/vcol/db/*.[ch] $(TOP)/src/vcol/db/*/*.[ch] $(TOP)/src/vcol/porting/golang/*.[ch] $(TOP)/src/vcol/porting/rust/*.[ch])
	mkdir -p $(B)
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) $(PICFLAG) -c $(TOP)/src/vcol/vcol.c -o $@

lib: $(B)/lib/libvcol.a $(B)/lib/libvcol.so $(B)/lib/vcol.pc

$(B)/lib/libvcol.a: $(B)/vcol.o
	mkdir -p $(B)/lib
	rm -f $@ && ar rcs $@ $(B)/vcol.o

$(B)/lib/libvcol.so: $(B)/vcol.o
	mkdir -p $(B)/lib
	$(CC) -shared $(B)/vcol.o -o $@ $(LIBS)

$(B)/lib/vcol.pc: $(TOP)/Makefile
	mkdir -p $(B)/lib
	printf 'prefix=$(PREFIX)\nlibdir=$${prefix}/lib\nincludedir=$${prefix}/include\n\nName: vcol\nDescription: reader and writer for .vcol columnar files\nVersion: $(VERSION)\nLibs: -L$${libdir} -lvcol\nLibs.private: -lvcol_safe_ffi $(SYSLIBS)\nCflags: -I$${includedir}\n' > $@

# the independent checker and the program that compares both readers
$(B)/check.o: $(TOP)/src/vcol/checks/check.c $(TOP)/src/vcol/checks/check.h
	mkdir -p $(B)
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) -c $(TOP)/src/vcol/checks/check.c -o $@

$(B)/cross: $(TOP)/src/tests/cross.c $(B)/vcol.o $(B)/check.o
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) $(TOP)/src/tests/cross.c $(B)/vcol.o $(B)/check.o -o $@ $(LIBS)

$(B)/make_vectors: $(TOP)/src/tests/make_vectors.c $(B)/vcol.o
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) $(TOP)/src/tests/make_vectors.c $(B)/vcol.o -o $@ $(LIBS)

$(B)/test: $(TOP)/src/tests/test.c $(B)/vcol.o
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) $(TOP)/src/tests/test.c $(B)/vcol.o -o $@ $(LIBS)

# safe files (.dmp/SPEC-SAFE.md); the samples and their verdicts stay in $(B)/safe_files for the Rust reader
$(B)/safe: $(TOP)/src/tests/safe.c $(B)/vcol.o $(B)/check.o
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) -DC_ALONE $(TOP)/src/tests/safe.c $(B)/vcol.o $(B)/check.o -o $@ $(LIBS)

# the same tests with the reader in Rust in front, as it always is outside of $(B)/safe; then that reader's own tests
$(B)/safe_rust: $(TOP)/src/tests/safe.c $(B)/vcol.o $(B)/check.o $(RUST)
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) $(TOP)/src/tests/safe.c $(B)/vcol.o $(B)/check.o -o $@ $(LIBS)
rust-check: $(B)/safe $(B)/safe_rust
	cd $(REPO) && $(B)/safe $(B)/safe_files && $(B)/safe_rust $(B)/safe_files_rust
	VCOL_SAFE_FILES=$(B)/safe_files cargo test --release --locked --all-features --manifest-path $(SAFE)/Cargo.toml --target-dir $(B)/rust

vectors: $(B)/make_vectors
	mkdir -p $(REPO)/.dmp/conformance
	cd $(REPO) && rm -f .dmp/conformance/*.vcol .dmp/conformance/*.json && $(B)/make_vectors .dmp/conformance

check: $(B)/test $(B)/cross $(B)/safe $(B)/safe_rust $(B)/make_vectors
	if [ ! -f $(REPO)/.dmp/conformance/numeric.vcol ]; then mkdir -p $(REPO)/.dmp/conformance && cd $(REPO) && $(B)/make_vectors .dmp/conformance; fi
	cd $(REPO) && $(B)/test
	cd $(REPO) && $(B)/cross $(CHECK_FILES)
	cd $(REPO) && $(B)/cross --fuzz $(CHECK_FILES)
	cd $(REPO) && $(B)/cross --bytes $(B)/bytes.tmp $(BYTE_FILES)
	$(MAKE) -f $(TOP)/Makefile --no-print-directory rust-check

SAN = -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer
asan: $(B)/make_vectors
	if [ ! -f $(REPO)/.dmp/conformance/numeric.vcol ]; then mkdir -p $(REPO)/.dmp/conformance && cd $(REPO) && $(B)/make_vectors .dmp/conformance; fi
	mkdir -p $(B)/asan
	$(CC) $(SAN) $(WARN) $(ZSTD_CFLAGS) -c $(TOP)/src/vcol/vcol.c -o $(B)/asan/vcol.o
	$(CC) $(SAN) $(WARN) $(ZSTD_CFLAGS) $(TOP)/src/tests/test.c $(B)/asan/vcol.o -o $(B)/asan/test $(LIBS)
	$(CC) $(SAN) $(WARN) $(ZSTD_CFLAGS) $(TOP)/src/tests/cross.c $(B)/asan/vcol.o $(TOP)/src/vcol/checks/check.c -o $(B)/asan/cross $(LIBS)
	$(CC) $(SAN) $(WARN) $(ZSTD_CFLAGS) $(TOP)/src/tests/safe.c $(B)/asan/vcol.o $(TOP)/src/vcol/checks/check.c -o $(B)/asan/safe $(LIBS)
	cd $(REPO) && $(B)/asan/test
	cd $(REPO) && $(B)/asan/cross $(CHECK_FILES)
	cd $(REPO) && $(B)/asan/safe $(B)/asan/safe_files

# fuzzing: checksums are off in these builds so that changed bytes reach the decoders
FUZZ_C = -g -O1 -fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=undefined -DFUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION $(WARN) $(ZSTD_CFLAGS)
FUZZ   = -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -DFUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION $(WARN) $(ZSTD_CFLAGS)
fuzz:
	mkdir -p $(B)/fuzz
	clang $(FUZZ_C) -c $(TOP)/src/vcol/vcol.c -o $(B)/fuzz/vcol.o
	clang $(FUZZ) -DFUZZ_READ $(TOP)/src/tests/fuzz/fuzz.c $(B)/fuzz/vcol.o -o $(B)/fuzz_read $(LIBS)
	clang $(FUZZ) -DFUZZ_PATCH $(TOP)/src/tests/fuzz/fuzz.c $(B)/fuzz/vcol.o -o $(B)/fuzz_patch $(LIBS)
	clang $(FUZZ) -DFUZZ_CROSS $(TOP)/src/tests/fuzz/fuzz.c $(B)/fuzz/vcol.o $(TOP)/src/vcol/checks/check.c -o $(B)/fuzz_cross $(LIBS)

REPLAY = $(SAN) -DFUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION -DFUZZ_REPLAY $(WARN) $(ZSTD_CFLAGS)
replay:
	mkdir -p $(B)/replay
	$(CC) $(REPLAY) -c $(TOP)/src/vcol/vcol.c -o $(B)/replay/vcol.o
	$(CC) $(REPLAY) -DFUZZ_READ $(TOP)/src/tests/fuzz/fuzz.c $(B)/replay/vcol.o -o $(B)/replay_read $(LIBS)
	$(CC) $(REPLAY) -DFUZZ_PATCH $(TOP)/src/tests/fuzz/fuzz.c $(B)/replay/vcol.o -o $(B)/replay_patch $(LIBS)
	$(CC) $(REPLAY) -DFUZZ_CROSS $(TOP)/src/tests/fuzz/fuzz.c $(B)/replay/vcol.o $(TOP)/src/vcol/checks/check.c -o $(B)/replay_cross $(LIBS)

install: all
	rm -f $(B)/lib/vcol.pc && $(MAKE) -f $(TOP)/Makefile --no-print-directory $(B)/lib/vcol.pc PREFIX=$(PREFIX)
	install -d $(DESTDIR)$(PREFIX)/lib/pkgconfig $(DESTDIR)$(PREFIX)/include/utils $(DESTDIR)$(PREFIX)/include/db/sql $(DESTDIR)$(PREFIX)/include/db/nosql $(DESTDIR)$(PREFIX)/include/porting/golang $(DESTDIR)$(PREFIX)/include/porting/rust
	install -m 755 $(B)/lib/libvcol.so $(DESTDIR)$(PREFIX)/lib/libvcol.so
	install -m 644 $(B)/lib/libvcol.a $(DESTDIR)$(PREFIX)/lib/libvcol.a
	install -m 644 $(RUST) $(DESTDIR)$(PREFIX)/lib/libvcol_safe_ffi.a
	install -m 644 $(B)/lib/vcol.pc $(DESTDIR)$(PREFIX)/lib/pkgconfig/vcol.pc
	install -m 644 $(TOP)/src/vcol/vcol.h $(DESTDIR)$(PREFIX)/include/vcol.h
	install -m 644 $(TOP)/src/vcol/utils/utils.h $(DESTDIR)$(PREFIX)/include/utils/utils.h
	install -m 644 $(TOP)/src/vcol/db/db.h $(DESTDIR)$(PREFIX)/include/db/db.h
	install -m 644 $(TOP)/src/vcol/db/sql/sql.h $(DESTDIR)$(PREFIX)/include/db/sql/sql.h
	install -m 644 $(TOP)/src/vcol/db/nosql/nosql.h $(DESTDIR)$(PREFIX)/include/db/nosql/nosql.h
	install -m 644 $(TOP)/src/vcol/porting/golang/goport.h $(DESTDIR)$(PREFIX)/include/porting/golang/goport.h
	install -m 644 $(TOP)/src/vcol/porting/rust/rsport.h $(DESTDIR)$(PREFIX)/include/porting/rust/rsport.h

clean:
	rm -rf $(B)


.PHONY: all lib vectors check rust-check asan fuzz replay install clean
