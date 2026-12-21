# Builds DuckDB C extension shared library for vcol (pure C; no Python required).
#   make -f vcol/mkfile/duckdb.mk   -> build/duckdb/vcol.so
TOP      := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/..)
REPO     := $(abspath $(TOP)/..)
CC       ?= gcc
ZSTD_CFLAGS ?=
ZSTD_LIBS   ?= -lzstd
EXTLD    =
ifeq ($(shell uname -s),Darwin)
EXTLD    = -undefined dynamic_lookup
endif
OUT      = $(REPO)/build/duckdb

$(OUT)/vcol.so: $(TOP)/src/duckdb/duckdb.c $(TOP)/src/vcol/vcol.c $(TOP)/src/vcol/vcol.h $(TOP)/src/duckdb/include/duckdb_extension.h
	mkdir -p $(OUT)
	$(CC) -O2 -fPIC -shared -std=gnu11 -Wall -Wextra -fvisibility=hidden $(ZSTD_CFLAGS) -I$(TOP)/src/duckdb/include \
	  -DDUCKDB_EXTENSION_NAME=vcol \
	  -DDUCKDB_EXTENSION_API_VERSION_MAJOR=1 -DDUCKDB_EXTENSION_API_VERSION_MINOR=2 -DDUCKDB_EXTENSION_API_VERSION_PATCH=0 \
	  $(TOP)/src/duckdb/duckdb.c $(TOP)/src/vcol/vcol.c -o $@ $(EXTLD) $(ZSTD_LIBS) -lcrypto -ldl -lz -lm -lpthread

clean:
	rm -rf $(OUT)

.PHONY: clean
