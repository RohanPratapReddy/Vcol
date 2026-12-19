# Builds vcol.duckdb_extension (DuckDB stable C extension API v1.2.0 and later). Needs gcc/clang, python3 and zlib; libzstd is loaded at run time.
#   make -C duckdb            -> duckdb/build/vcol.duckdb_extension
#   LOAD 'duckdb/build/vcol.duckdb_extension';  (DuckDB must allow unsigned extensions: duckdb.connect(config={'allow_unsigned_extensions': 'true'}))
CC       ?= gcc
PLATFORM ?= $(shell python3 -c "import platform,sys;m=platform.machine();s=sys.platform;print(('osx_' if s=='darwin' else 'linux_')+('arm64' if m in ('arm64','aarch64') else 'amd64'))")
API      ?= v1.2.0
EXTLD    =
ifeq ($(shell uname -s),Darwin)
EXTLD    = -undefined dynamic_lookup
endif
OUT      = build

$(OUT)/vcol.duckdb_extension: vcol_duckdb.c ../native/vcol9_read.c ../native/vcol9_read.h include/duckdb_extension.h tools/append_extension_metadata.py
	mkdir -p $(OUT)
	$(CC) -O2 -fPIC -shared -std=gnu11 -Wall -Wextra -fvisibility=hidden -Iinclude -DDUCKDB_EXTENSION_NAME=vcol \
	  -DDUCKDB_EXTENSION_API_VERSION_MAJOR=1 -DDUCKDB_EXTENSION_API_VERSION_MINOR=2 -DDUCKDB_EXTENSION_API_VERSION_PATCH=0 \
	  vcol_duckdb.c ../native/vcol9_read.c -o $(OUT)/vcol.so $(EXTLD) -ldl -lz -lm -lpthread
	python3 tools/append_extension_metadata.py -l $(OUT)/vcol.so -n vcol -o $@ -p $(PLATFORM) -dv $(API) -ev 0.10.0 --abi-type C_STRUCT
	rm -f $(OUT)/vcol.so

clean:
	rm -rf $(OUT)
.PHONY: clean
