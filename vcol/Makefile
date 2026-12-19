# Builds the C extension (vcol/_vcolc*.so) and its test/fuzz tools. No other native code is needed.
CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra -Werror -std=gnu11
SAN     ?=
SRC     = native/vcol9_read.c native/vcol9_engine.c native/vcol9_write.c
HDR     = native/v9os.h native/vcol9_read.h native/vcol9_engine.h native/vcol9_write.h

# The Python extension vcol/_vcolc<suffix>: the C sources plus native/vcol9_py.c (needs the Python and NumPy headers of $(PY)).
# The same shared object is also loaded with ctypes for the plain C entry points, so locks and caches are one set per process.
PY      ?= python3
EXT     := $(shell $(PY) -c "import sysconfig;print(sysconfig.get_config_var('EXT_SUFFIX'))" 2>/dev/null)
# macOS: a Python extension leaves the interpreter's symbols undefined at link time (resolved when it is loaded), and the system linker refuses that unless told.
ifeq ($(shell uname -s),Darwin)
EXTLD   = -undefined dynamic_lookup
endif
PYINC   := $(shell $(PY) -c "import sysconfig,numpy;print('-I'+sysconfig.get_paths()['include']+' -I'+numpy.get_include())" 2>/dev/null)

all: ext

ext: vcol/_vcolc$(EXT)

vcol/_vcolc$(EXT): $(SRC) native/vcol.c native/vcol.h native/vcol9_py.c $(HDR)
	$(CC) -O2 -Wall -Wextra -std=gnu11 -Wno-missing-field-initializers -Wno-cast-function-type $(SAN) -shared -fPIC -fvisibility=default $(PYINC) $(SRC) native/vcol.c native/vcol9_py.c -o $@ $(EXTLD) -ldl -lz -lm -lpthread

vcol/libvcol9.so: $(SRC) $(HDR)
	$(CC) $(CFLAGS) $(SAN) -shared -fPIC $(SRC) -o $@ -ldl -lz -lm -lpthread

# Optional GS-RVQ codecs (vcol/gsrvq.py, loaded with ctypes). Needs the zstd headers and library with ZDICT: ZSTD_CFLAGS/ZSTD_LIBS override the system ones.
ZSTD_CFLAGS ?=
ZSTD_LIBS   ?= -lzstd
GSSRC   = native/codecs/gs_rvq.c native/codecs/gs_rvq_t.c native/codecs/vcol_gs.c native/codecs/mrtd.c native/codecs/entropy.c native/codecs/vdoc.c

v4: vcol/_v4.so
V4SRC   = native/vcol9_read.c native/vcol9_write.c native/vcol9v4.c native/codecs/gs_rvq.c native/codecs/gs_rvq_t.c native/codecs/vcol_gs.c native/codecs/entropy.c native/codecs/vdoc.c native/codecs/mrtd.c
vcol/_v4.so: $(V4SRC) native/vcol9v4.h $(HDR)
	$(CC) -O2 -Wall -Wextra -std=gnu11 -Wno-missing-field-initializers -ffp-contract=off $(ZSTD_CFLAGS) $(SAN) -shared -fPIC $(V4SRC) -o $@ $(ZSTD_LIBS) -ldl -lz -lm -lpthread

fuzzv4: fuzz/fuzz_vcol9v4.c $(V4SRC) native/vcol9v4.h $(HDR)
	clang -g -O1 -std=gnu11 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -DFUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION -ffp-contract=off $(ZSTD_CFLAGS) \
	    fuzz/fuzz_vcol9v4.c $(V4SRC) -o fuzz/fuzz_vcol9v4 $(ZSTD_LIBS) -ldl -lz -lm -lpthread

gs: vcol/_gsrvq.so

vcol/_gsrvq.so: $(GSSRC) native/codecs/gs_rvq.h native/codecs/gs_rvq_t.h native/codecs/entropy.h
	$(CC) -O3 -Wall -Wextra -std=gnu11 $(SAN) -shared -fPIC -fvisibility=hidden -ffp-contract=off $(ZSTD_CFLAGS) $(GSSRC) -o $@ $(ZSTD_LIBS) -lm

# libvcol: the C library (native/vcol.h). build/lib/libvcol.so, libvcol.a and vcol.pc; `make install PREFIX=/usr/local`. Needs only libc, zlib and (at run time, found with dlopen) libzstd.so.1.
PREFIX  ?= /usr/local
LIBDIR  = build/lib
LIBSRC  = $(SRC) native/vcol.c
LIBFLAGS = $(CFLAGS) -Wno-missing-field-initializers
VERSION = $(shell sed -n 's/^__version__ = "\(.*\)"/\1/p' vcol/__init__.py)

lib: $(LIBDIR)/libvcol.so $(LIBDIR)/libvcol.a $(LIBDIR)/vcol.pc

$(LIBDIR)/libvcol.so: $(LIBSRC) native/vcol.h $(HDR)
	mkdir -p $(LIBDIR)
	$(CC) $(LIBFLAGS) $(SAN) -shared -fPIC -fvisibility=hidden $(LIBSRC) -o $@ -ldl -lz -lm -lpthread

$(LIBDIR)/libvcol.a: $(LIBSRC) native/vcol.h $(HDR)
	mkdir -p $(LIBDIR)/obj
	for f in $(LIBSRC); do $(CC) $(LIBFLAGS) $(SAN) -fPIC -c $$f -o $(LIBDIR)/obj/$$(basename $$f .c).o || exit 1; done
	rm -f $@ && ar rcs $@ $(LIBDIR)/obj/*.o

$(LIBDIR)/vcol.pc: vcol/__init__.py Makefile
	mkdir -p $(LIBDIR)
	printf 'prefix=$(PREFIX)\nlibdir=$${prefix}/lib\nincludedir=$${prefix}/include\n\nName: vcol\nDescription: reader and writer for .vcol (VCL9) columnar files\nVersion: $(VERSION)\nLibs: -L$${libdir} -lvcol\nLibs.private: -ldl -lz -lm -lpthread\nCflags: -I$${includedir}\n' > $@

tests/lib_check: tests/lib_check.c $(LIBDIR)/libvcol.a
	$(CC) -O1 -g -Wall -Wextra -Wno-missing-field-initializers -std=gnu11 $(SAN) tests/lib_check.c $(LIBDIR)/libvcol.a -o $@ -ldl -lz -lm -lpthread

libcheck: tests/lib_check
	cd tests && ./lib_check

install: lib
	rm -f $(LIBDIR)/vcol.pc && $(MAKE) --no-print-directory $(LIBDIR)/vcol.pc PREFIX=$(PREFIX)
	install -d $(DESTDIR)$(PREFIX)/lib/pkgconfig $(DESTDIR)$(PREFIX)/include
	install -m 755 $(LIBDIR)/libvcol.so $(DESTDIR)$(PREFIX)/lib/libvcol.so
	install -m 644 $(LIBDIR)/libvcol.a $(DESTDIR)$(PREFIX)/lib/libvcol.a
	install -m 644 $(LIBDIR)/vcol.pc $(DESTDIR)$(PREFIX)/lib/pkgconfig/vcol.pc
	install -m 644 native/vcol.h $(DESTDIR)$(PREFIX)/include/vcol.h

clean:
	rm -f tests/table_check tests/table_check_asan tests/filter_check tests/filter_check_asan tests/writer_check tests/writer_check_asan tests/engine_check tests/engine_check_asan vcol/libvcol9.so vcol/_vcolc*.so vcol/_gsrvq.so vcol/_v4.so fuzz/fuzz_vcol9v4 fuzz/fuzz_vcol9 fuzz/fuzz_writer fuzz/fuzz_engine fuzz/replay9 fuzz/fuzz_gsrvq fuzz/fuzz_mrtd fuzz/fuzz_entropy fuzz/fuzz_vdoc tests/threads_check tests/threads_check_asan tests/lib_check tests/lib_check_asan

.PHONY: all clean ext v4 fuzzv4 gs lib install libcheck

# libFuzzer harness (needs clang). Checksums are skipped in this build only, so mutations reach the decoders.
fuzz9: fuzz/fuzz_vcol9.c $(SRC) $(HDR)
	clang -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -DVCOL_FUZZ_SKIP_CRC -std=gnu11 \
	    fuzz/fuzz_vcol9.c $(SRC) -o fuzz/fuzz_vcol9 -ldl -lz -lm -lpthread

# libFuzzer harness for the writer and the spill writer (round trip, spill == memory, verify) and one for the engine's dataset manifests and lock files
fuzzw9: fuzz/fuzz_writer.c $(SRC) native/vcol.c $(HDR) native/vcol.h
	clang -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -std=gnu11 -Wno-missing-field-initializers \
	    fuzz/fuzz_writer.c $(SRC) native/vcol.c -o fuzz/fuzz_writer -ldl -lz -lm -lpthread

fuzze9: fuzz/fuzz_engine.c $(SRC) $(HDR)
	clang -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -DVCOL_FUZZ_SKIP_CRC -std=gnu11 \
	    fuzz/fuzz_engine.c $(SRC) -o fuzz/fuzz_engine -ldl -lz -lm -lpthread

# replay saved inputs without libFuzzer (any compiler with sanitizers): ./fuzz/replay9 FILE...
replay9: fuzz/replay_main.c fuzz/fuzz_vcol9.c $(SRC)
	$(CC) -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -DVCOL_FUZZ_SKIP_CRC -std=gnu11 \
	    fuzz/replay_main.c fuzz/fuzz_vcol9.c $(SRC) -o fuzz/replay9 -ldl -lz -lm -lpthread

# thread checks for the parallel reader
tsan9: tests/threads_check.c tests/engine_check.c $(SRC) $(HDR)
	clang -g -O1 -fsanitize=thread -std=gnu11 tests/threads_check.c $(SRC) -o tests/threads_check -ldl -lz -lm -lpthread
	clang -g -O1 -fsanitize=thread -std=gnu11 tests/engine_check.c $(SRC) -o tests/engine_check -ldl -lz -lm -lpthread
	clang -g -O1 -fsanitize=thread -std=gnu11 tests/writer_check.c $(SRC) -o tests/writer_check -ldl -lz -lm -lpthread
	clang -g -O1 -fsanitize=thread -std=gnu11 tests/table_check.c $(SRC) -o tests/table_check -ldl -lz -lm -lpthread
	clang -g -O1 -fsanitize=thread -std=gnu11 tests/filter_check.c $(SRC) -o tests/filter_check -ldl -lz -lm -lpthread

asan9: tests/threads_check.c tests/engine_check.c $(SRC) $(HDR)
	$(CC) -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -std=gnu11 tests/threads_check.c $(SRC) -o tests/threads_check_asan -ldl -lz -lm -lpthread
	$(CC) -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -std=gnu11 tests/engine_check.c $(SRC) -o tests/engine_check_asan -ldl -lz -lm -lpthread
	$(CC) -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -std=gnu11 tests/writer_check.c $(SRC) -o tests/writer_check_asan -ldl -lz -lm -lpthread
	$(CC) -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -std=gnu11 tests/table_check.c $(SRC) -o tests/table_check_asan -ldl -lz -lm -lpthread
	$(CC) -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -std=gnu11 tests/filter_check.c $(SRC) -o tests/filter_check_asan -ldl -lz -lm -lpthread
	$(CC) -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -std=gnu11 tests/dec_check.c $(SRC) -o tests/dec_check_asan -ldl -lz -lm -lpthread

.PHONY: fuzz9 fuzzw9 fuzze9 replay9 tsan9 asan9

# distributable wheel (needs: pip install build setuptools wheel). The C library is optional at install time.
wheel:
	python -m pip wheel . --no-deps -w dist
.PHONY: wheel

# libFuzzer harness for the GS-RVQ decoders (needs clang)
fuzzgs: fuzz/fuzz_gsrvq.c $(GSSRC)
	clang -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -std=gnu11 $(ZSTD_CFLAGS) \
	    fuzz/fuzz_gsrvq.c native/codecs/gs_rvq.c native/codecs/gs_rvq_t.c -o fuzz/fuzz_gsrvq $(ZSTD_LIBS) -lm

fuzzmrtd: fuzz/fuzz_mrtd.c native/codecs/mrtd.c native/codecs/entropy.c
	clang -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -std=gnu11 -ffp-contract=off $(ZSTD_CFLAGS) \
	    fuzz/fuzz_mrtd.c native/codecs/entropy.c -o fuzz/fuzz_mrtd $(ZSTD_LIBS) -lm

fuzzent: fuzz/fuzz_entropy.c native/codecs/entropy.c native/codecs/entropy.h
	clang -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -std=gnu11 -Inative/codecs $(ZSTD_CFLAGS) \
	    fuzz/fuzz_entropy.c -o fuzz/fuzz_entropy $(ZSTD_LIBS)

fuzzdoc: fuzz/fuzz_vdoc.c native/codecs/vdoc.c native/codecs/entropy.c
	clang -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -std=gnu11 -DVDOC_FUZZ -Inative/codecs $(ZSTD_CFLAGS) \
	    fuzz/fuzz_vdoc.c native/codecs/entropy.c -o fuzz/fuzz_vdoc $(ZSTD_LIBS)
