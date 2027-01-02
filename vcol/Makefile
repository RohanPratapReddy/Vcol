# vcol, version 5 (v0.0.0): the C library (vcol/src/backend/vcol.c, vcol/src/backend/vcol.h)
# and the independent checking reader (vcol/src/backend/utils/checks/check.c). Needs zstd (with ZDICT), zlib and OpenSSL's libcrypto (signatures).
#   make -f vcol/Makefile                 .dmp/build/lib/libvcol.a, libvcol.so and vcol.pc
#   make -f vcol/Makefile cli             the programs .dmp/build/vcol (src/backend/cmd) and vcol-query (src/backend/db/cli)
#   make -f vcol/Makefile vcol-docker     the main process of a container (src/backend/porting/docker)
#   make -f vcol/Makefile check           run test suite and cross-check both readers on CHECK_FILES
#   make -f vcol/Makefile asan            the test suite and cross-check with AddressSanitizer and UBSan
#   make -f vcol/Makefile races           threads against each other under ThreadSanitizer
#   make -f vcol/Makefile watch           the test suite with the library's own checks of locks, memory and handles
#   make -f vcol/Makefile fuzz            libFuzzer targets .dmp/build/fuzz_{read,patch,cross,trees,files,safe,rows,db,cmd,dump,lookup,card,web} (clang; see src/tests/fuzz/fuzz.c)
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
    LIBS     = $(ZSTD_LIBS) -lcrypto -lz -lm -ladvapi32 -lws2_32 -luserenv -lntdll -ldbghelp -lsynchronization -lbcrypt -lcrypt32 -lshell32 -lole32 -luuid
    RUST_TARGET ?= x86_64-pc-windows-gnu
    PICFLAG  =
    CLI_LIBS = -lshell32
    CLI_RES  = $(B)/cmd.res.o
else ifneq (,$(filter Darwin FreeBSD OpenBSD NetBSD DragonFly,$(UNAME_S)))
    LIBS     = $(ZSTD_LIBS) -lcrypto -lz -lm -lpthread
    PICFLAG  = -fPIC
ifeq ($(UNAME_S),Darwin)
    LIBS    += -framework CoreServices -framework Security
endif
else
    LIBS     = $(ZSTD_LIBS) -lcrypto -ldl -lz -lm -lpthread
    PICFLAG  = -fPIC
endif
PREFIX      ?= /usr/local
# what the compiler has against overwritten stacks and changed return addresses; _FORTIFY_SOURCE is set in vcol.c. HARD= : without
ifeq ($(origin HARD),undefined)
HARD        := $(shell for f in -fstack-protector-strong -fstack-clash-protection -fcf-protection=full -mbranch-protection=standard; do echo 'int x;' | $(CC) -Werror $$f -x c -c -o /dev/null - 2>/dev/null && printf '%s ' $$f; done)
endif
override CFLAGS += $(HARD)
ifeq ($(UNAME_S),Linux)
    HARD_LINK = -Wl,-z,relro,-z,now,-z,noexecstack
endif
B            = $(REPO)/.dmp/build
# small files of which every byte is changed in turn
BYTE_FILES  ?= $(REPO)/.dmp/conformance/arrays_media.vcol $(REPO)/.dmp/conformance/lzma_optimize.vcol
CHECK_FILES ?= $(REPO)/.dmp/conformance/*.vcol

# the reader in Rust that every file from others goes through first (w5set_open_safe). Needs cargo
SAFE = $(TOP)/src/backend/_safe
RUST = $(B)/rust/$(if $(RUST_TARGET),$(RUST_TARGET)/)release/libvcol_safe_ffi.a
SYSLIBS := $(LIBS)
override LIBS := $(RUST) $(LIBS)
$(RUST): $(wildcard $(SAFE)/src/*.rs $(SAFE)/ffi/src/*.rs $(SAFE)/addons/src/*.rs $(SAFE)/addons/lists/*.json $(SAFE)/fs/src/*.rs $(SAFE)/wire/src/*.rs $(SAFE)/door/src/*.rs) $(SAFE)/wire/Cargo.toml $(SAFE)/door/Cargo.toml $(SAFE)/addons/Cargo.toml $(SAFE)/Cargo.toml $(SAFE)/ffi/Cargo.toml $(SAFE)/Cargo.lock
	cargo build --release --locked -p vcol-safe-ffi $(if $(RUST_TARGET),--target $(RUST_TARGET)) --manifest-path $(SAFE)/Cargo.toml --target-dir $(B)/rust

all: lib cli
$(B)/lib/libvcol.so $(B)/test $(B)/cross $(B)/make_vectors $(B)/safe $(B)/vcol $(B)/vcol-query asan fuzz replay install: $(RUST)

# vcol.c includes all the others: one unit for the compiler
MODULES = $(wildcard $(TOP)/src/backend/*.[ch] $(foreach d,core workers db/code utils/app/use utils/viewers/regex utils/viewers/regex/engine kernels kernels/cpu kernels/cpu/intel kernels/cpu/amd kernels/cpu/arm kernels/cpu/apple kernels/cpu/risc_v kernels/gpu kernels/gpu/nvidia kernels/gpu/amd kernels/gpu/intel kernels/gpu/apple kernels/accelerators kernels/router kernels/router/batch kernels/router/chunk kernels/router/stream kernels/threads kernels/threads/parallel kernels/threads/concurrent codec parse write read table safe utils utils/sys utils/os utils/replication utils/checkpoints utils/recovery utils/cleanup utils/partitions utils/history utils/partitions/lookups utils/archive utils/archive/algo utils/seal utils/seal/mlkem utils/seal/mlkem/src utils/seal/mlkem/src/fips202 utils/seal/mldsa utils/seal/mldsa/src utils/seal/mldsa/src/fips202 utils/seal/argon2 utils/seal/argon2/blake2 utils/blocks utils/dataset utils/config utils/notes utils/pc utils/filelog utils/identity utils/autosave utils/package utils/nested utils/viewers utils/viewers/md utils/viewers/md/viewer utils/viewers/md/editor utils/viewers/hex utils/viewers/hex/viewer utils/viewers/hex/viewer/exotic utils/viewers/hex/viewer/exotic/base utils/viewers/hex/viewer/exotic/structured utils/viewers/hex/viewer/exotic/text utils/viewers/hex/editor utils/viewers/text utils/viewers/text/viewer utils/viewers/text/editor utils/viewers/docx utils/viewers/docx/viewer utils/viewers/docx/editor utils/viewers/pdf utils/viewers/pdf/viewer utils/viewers/pdf/editor utils/viewers/data utils/viewers/data/formats utils/viewers/data/viewer utils/viewers/data/editor utils/viewers/media utils/viewers/media/images utils/viewers/media/audios utils/viewers/media/videos utils/viewing utils/viewers/external utils/viewers/external/libreoffice utils/viewers/external/ffmpeg utils/graphs utils/statemachine utils/versioning utils/versioning/external utils/versioning/external/git utils/versioning/external/code utils/versioning/lookups utils/perms utils/socks utils/app utils/users utils/settings utils/addons logging logging/audit logging/crash logging/data logging/db logging/errors logging/format logging/latency logging/leaks logging/levels logging/locks logging/queue logging/race logging/retention logging/sinks logging/telemetry logging/warnings db db/exec db/exec/codecs db/sql db/nosql fs fs/permissions fs/mount porting/tools/fs porting/tools/archive porting/tools/logs porting/tools/version porting/tools/connect porting/golang porting/rust,$(TOP)/src/backend/$(d)/*.[ch])) $(TOP)/src/backend/utils/viewers/hex/tables/tables_data.h
# the hosts of utils/addons/hosts are C files and texts that attach.c carries along, as bytes in hosts_data.h (every compiler, also without #embed)
HOSTS_DIR = $(TOP)/src/backend/utils/addons/hosts
MODULES += $(wildcard $(HOSTS_DIR)/*/*) $(HOSTS_DIR)/hosts_data.h $(REPO)/sdks/python/vcol_addon.py
$(B)/vcol.o: $(MODULES)
	mkdir -p $(B)
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) $(PICFLAG) -c $(TOP)/src/backend/vcol.c -o $@

lib: $(B)/lib/libvcol.a $(B)/lib/libvcol.so $(B)/lib/vcol.pc

$(B)/lib/libvcol.a: $(B)/vcol.o
	mkdir -p $(B)/lib
	rm -f $@ && ar rcs $@ $(B)/vcol.o

$(B)/lib/libvcol.so: $(B)/vcol.o
	mkdir -p $(B)/lib
	$(CC) -shared $(HARD_LINK) $(B)/vcol.o -o $@ $(LIBS)

# the programs for a terminal, with the library inside. db/cli is the program for queries: vcol-query, and a part of vcol
cli: $(B)/vcol $(B)/vcol-query
$(B)/cli.o: $(wildcard $(TOP)/src/backend/db/cli/*) $(wildcard $(TOP)/src/backend/cmd/*) $(B)/vcol.o
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) -c $(TOP)/src/backend/db/cli/cli.c -o $@
$(B)/vcol: $(TOP)/src/backend/utils/viewers/external/cli.c $(wildcard $(TOP)/src/backend/cmd/* $(TOP)/src/backend/utils/cmd/* $(TOP)/src/backend/utils/addons/*) $(TOP)/src/backend/utils/versioning/cli.c $(TOP)/src/backend/utils/versioning/external/cli.c $(B)/cli.o $(B)/vcol.o
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) $(TOP)/src/backend/cmd/cmd.c $(B)/cli.o $(B)/vcol.o $(CLI_RES) -o $@ $(HARD_LINK) $(LIBS) $(CLI_LIBS)
$(B)/vcol-query: $(TOP)/src/backend/db/cli/main.c $(B)/cli.o $(B)/vcol.o
	$(CC) $(CFLAGS) $(WARN) $(TOP)/src/backend/db/cli/main.c $(B)/cli.o $(B)/vcol.o $(CLI_RES) -o $@ $(HARD_LINK) $(LIBS) $(CLI_LIBS)

# only the versions beside a file, the same as "vcol ver": not part of all
vcol-ver: $(B)/vcol-ver
$(B)/vcol-ver: $(TOP)/src/backend/utils/versioning/cli.c $(B)/vcol.o $(RUST)
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) $(TOP)/src/backend/utils/versioning/cli.c $(B)/vcol.o -o $@ $(HARD_LINK) $(LIBS) $(CLI_LIBS)

# the main process of a container (src/backend/porting/docker/docker.h); Linux only, not part of all. Its Dockerfile makes it
vcol-docker: $(B)/vcol-docker
$(B)/vcol-docker: $(TOP)/src/backend/porting/docker/docker.c $(TOP)/src/backend/porting/docker/docker.h $(B)/vcol.o $(RUST)
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) $(TOP)/src/backend/porting/docker/docker.c $(B)/vcol.o -o $@ $(HARD_LINK) $(LIBS)
check-docker: $(B)/vcol-docker $(B)/vcol
	cd $(REPO) && python3 $(TOP)/src/tests/smoke_docker.py $(B)/vcol-docker

$(B)/lib/vcol.pc: $(TOP)/Makefile
	mkdir -p $(B)/lib
	printf 'prefix=$(PREFIX)\nlibdir=$${prefix}/lib\nincludedir=$${prefix}/include\n\nName: vcol\nDescription: reader and writer for .vcol columnar files\nVersion: $(VERSION)\nLibs: -L$${libdir} -lvcol\nLibs.private: -lvcol_safe_ffi $(SYSLIBS)\nCflags: -I$${includedir}\n' > $@

$(B)/cmd.res.o: $(TOP)/src/backend/cmd.rc $(TOP)/src/backend/cmd.manifest $(TOP)/src/backend/cmd.ico
	mkdir -p $(B)
	cd $(TOP)/src/backend && windres cmd.rc -O coff -o $@
$(B)/vcol $(B)/vcol-query: $(CLI_RES)

# the independent checker and the program that compares both readers
$(B)/check.o: $(TOP)/src/backend/utils/checks/check.c $(TOP)/src/backend/utils/checks/check.h
	mkdir -p $(B)
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) -c $(TOP)/src/backend/utils/checks/check.c -o $@

$(B)/cross: $(TOP)/src/tests/cross.c $(B)/vcol.o $(B)/check.o
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) $(TOP)/src/tests/cross.c $(B)/vcol.o $(B)/check.o -o $@ $(LIBS)

$(B)/make_vectors: $(TOP)/src/tests/make_vectors.c $(B)/vcol.o
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) $(TOP)/src/tests/make_vectors.c $(B)/vcol.o -o $@ $(LIBS)

$(B)/test: $(TOP)/src/tests/test.c $(B)/vcol.o
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) $(TOP)/src/tests/test.c $(B)/vcol.o -o $@ $(LIBS)

# processes and threads against each other; log, audit trail, crash reports, replication. Not on Windows (fork). cli.py runs the program vcol as a user would
$(B)/locks $(B)/beside $(B)/sys $(B)/apart $(B)/cluster $(B)/programs $(B)/uid: $(B)/%: $(TOP)/src/tests/%.c $(B)/vcol.o $(RUST)
	$(CC) $(CFLAGS) -D_GNU_SOURCE $(WARN) $(ZSTD_CFLAGS) $< $(B)/vcol.o -o $@ $(LIBS)
check-system: $(B)/locks $(B)/beside $(B)/sys $(B)/apart $(B)/cluster $(B)/programs $(B)/vcol $(B)/vcol-query
	cd $(REPO) && $(B)/sys
	cd $(REPO) && $(B)/locks 2
	cd $(REPO) && TMPDIR=$(B) $(B)/beside 3
	mkdir -p $(B)/apart.tmp && $(B)/apart $(B)/apart.tmp 25
	mkdir -p $(B)/cluster.tmp && $(B)/cluster $(B)/cluster.tmp 5 20
	mkdir -p $(B)/programs.tmp && $(B)/programs $(B)/programs.tmp
	cd $(REPO) && python3 $(TOP)/src/tests/cli.py $(B)/vcol
	cd $(REPO) && python3 $(TOP)/src/tests/names.py $(B)/vcol
	$(MAKE) -f $(TOP)/Makefile --no-print-directory check-addons
	cd $(REPO) && python3 $(TOP)/src/tests/app.py $(B)/vcol
	cd $(REPO) && python3 $(TOP)/src/tests/app_use.py $(B)/vcol
	cd $(REPO) && python3 $(TOP)/src/tests/foreign.py $(B)/vcol
	cd $(REPO) && python3 $(TOP)/src/tests/leftovers.py $(B)/vcol
	cd $(REPO) && python3 $(TOP)/src/tests/forbidden.py $(B)/vcol.o

# safe files (.dmp/SPEC-SAFE.md); the samples and their verdicts stay in $(B)/safe_files for the Rust reader
$(B)/safe: $(TOP)/src/tests/safe.c $(B)/vcol.o $(B)/check.o
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) -DC_ALONE $(TOP)/src/tests/safe.c $(B)/vcol.o $(B)/check.o -o $@ $(LIBS)

# the same tests with the reader in Rust in front, as it always is outside of $(B)/safe; then that reader's own tests
$(B)/safe_rust: $(TOP)/src/tests/safe.c $(B)/vcol.o $(B)/check.o $(RUST)
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) $(TOP)/src/tests/safe.c $(B)/vcol.o $(B)/check.o -o $@ $(LIBS)
rust-check: $(B)/safe $(B)/safe_rust
	cd $(REPO) && $(B)/safe $(B)/safe_files && $(B)/safe_rust $(B)/safe_files_rust
	VCOL_SAFE_FILES=$(B)/safe_files cargo test --release --locked --all-features --manifest-path $(SAFE)/Cargo.toml --target-dir $(B)/rust

# every version of the busiest loops against plain C; the test includes them itself
$(B)/kernels: $(TOP)/src/tests/kernels.c $(MODULES)
	mkdir -p $(B)
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) $< -o $@ $(SYSLIBS)

# the loops between an add-on and the media functions, in the same way
$(B)/addons: $(TOP)/src/tests/addons.c $(MODULES)
	mkdir -p $(B)
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) $< -o $@ $(SYSLIBS)
# add-ons from the command line to the locks, with one that tries what it must not do
# hosts_data.h belongs into git: `make hosts` writes it after a host or vcol_addon.py changed, check-hosts stops when it was forgotten
$(B)/make_hosts: $(HOSTS_DIR)/make_hosts.c
	@mkdir -p $(B)
	$(CC) -O2 -Wall -Wextra -Werror -std=c11 $< -o $@
hosts: $(B)/make_hosts
	$(B)/make_hosts $(HOSTS_DIR) $(REPO)/sdks/python/vcol_addon.py $(HOSTS_DIR)/hosts_data.h
check-hosts: $(B)/make_hosts
	$(B)/make_hosts --check $(HOSTS_DIR) $(REPO)/sdks/python/vcol_addon.py $(HOSTS_DIR)/hosts_data.h

check-addons: check-hosts $(B)/addons $(B)/vcol
	$(B)/addons
	cargo test --release --locked -p vcol-addons --manifest-path $(SAFE)/Cargo.toml --target-dir $(B)/rust
	cargo build --release --locked -p vcol-addons --examples --manifest-path $(SAFE)/Cargo.toml --target-dir $(B)/rust
	cd $(REPO) && python3 $(TOP)/src/tests/addons.py $(B)/vcol $(B)/rust/release/examples
	cd $(REPO) && python3 $(TOP)/src/tests/addon_functions.py $(B)/vcol $(B)/rust/release/examples
	cd $(REPO) && python3 $(TOP)/src/tests/start_lists.py $(B)/vcol $(B)/rust/release/examples
	cd $(REPO) && python3 $(TOP)/src/tests/own_commands.py $(B)/vcol
	cd $(REPO) && python3 $(TOP)/src/tests/pc.py $(B)/vcol
	cd $(REPO) && python3 $(TOP)/src/tests/pc_copy.py $(B)/vcol
	cd $(REPO) && python3 $(TOP)/src/tests/any_versions.py $(B)/vcol
	cd $(REPO) && python3 $(TOP)/src/tests/program_settings.py $(B)/vcol

# columns in the memory of a graphics card: a made one, and the real one if there is one
$(B)/card: $(TOP)/src/tests/card.c $(TOP)/src/tests/card.h $(MODULES) $(RUST)
	mkdir -p $(B)
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) $< -o $@ $(LIBS)
# the workers on this machine: the end of a program, the limit of memory, how busy its graphics cards are; also on Windows and macOS
# every command of SQL, documents and keys with the answer it must give
$(B)/commands: $(TOP)/src/tests/commands.c $(wildcard $(TOP)/src/tests/*_list.h) $(B)/vcol.o $(RUST)
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) $< $(B)/vcol.o -o $@ $(LIBS)
# SQL, documents and keys from many threads at once on one file: nothing may be lost
$(B)/threads: $(TOP)/src/tests/threads.c $(B)/vcol.o $(RUST)
	$(CC) $(CFLAGS) -D_GNU_SOURCE $(WARN) $(ZSTD_CFLAGS) $< $(B)/vcol.o -o $@ $(LIBS)
# file systems inside a file: against a model, damaged files, the core of a mount, writers at the same time, the server for macOS
$(B)/fs: $(TOP)/src/tests/fs.c $(B)/vcol.o $(RUST)
	$(CC) $(CFLAGS) -D_GNU_SOURCE $(WARN) $(ZSTD_CFLAGS) $< $(B)/vcol.o -o $@ $(LIBS)
# code in a file system, with the git of this computer. Not on Windows (fork). Without a git it says so and is content
$(B)/git: $(TOP)/src/tests/git.c $(B)/vcol.o $(RUST)
	$(CC) $(CFLAGS) -D_GNU_SOURCE $(WARN) $(ZSTD_CFLAGS) $< $(B)/vcol.o -o $@ $(LIBS)
check-git: $(B)/git
	for p in b w c k i p t; do rm -rf $(B)/git.tmp && mkdir -p $(B)/git.tmp && $(B)/git $$p "$$(cd $(B) && pwd)/git.tmp" || exit 1; done
# code in a file system, with the compilers of this computer; what is not installed is left out. Needs the program vcol, which sets the locks. The part w fetches from the network and is only for by hand
$(B)/dev: $(TOP)/src/tests/dev.c $(B)/vcol.o $(RUST)
	$(CC) $(CFLAGS) -D_GNU_SOURCE $(WARN) $(ZSTD_CFLAGS) $< $(B)/vcol.o -o $@ $(LIBS)
check-dev: $(B)/dev cli
	bad=0; for p in f c t l k i s b r g p n x u h; do rm -rf $(B)/dev.tmp && mkdir -p $(B)/dev.tmp && $(B)/dev $$p "$$(cd $(B) && pwd)/dev.tmp" "$$(cd $(B) && pwd)/vcol" || bad=1; done; exit $$bad
# the viewers of utils/viewers (tests/viewers.py), every part in a new folder. OFFICE, FFMPEG: whole paths of LibreOffice and ffmpeg, for what goes through them; without them those parts say so
VIEWS = md hex text docx pdf data media damage_notes damage_tables damage_pictures damage_sounds search threads leaks office films inside
$(B)/viewers: $(TOP)/src/tests/viewers.c $(B)/vcol.o $(RUST)
	$(CC) $(CFLAGS) -D_GNU_SOURCE $(WARN) $(ZSTD_CFLAGS) $< $(B)/vcol.o -o $@ $(LIBS)
check-viewers: $(B)/viewers $(B)/vcol
	mkdir -p $(B)/viewers.tmp
	for p in $(VIEWS); do VCOL="$$(cd $(B) && pwd)/vcol" python3 $(TOP)/src/tests/viewers.py $(B)/viewers "$$(mktemp -d "$$(cd $(B) && pwd)/viewers.tmp/XXXXXX")" $$p || exit 1; done
$(B)/workers: $(TOP)/src/tests/workers.c $(B)/vcol.o $(RUST)
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) $< $(B)/vcol.o -o $@ $(LIBS)
# partition files (SPEC 19.2), checkpoints, sets, the clean-up
# several tables in one plain file
$(B)/partset $(B)/tables: $(B)/%: $(TOP)/src/tests/%.c $(MODULES) $(B)/check.o $(RUST)
	mkdir -p $(B)
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) $< $(B)/check.o -o $@ $(LIBS)
# new numbers and digits (SPEC 19.5) in both readers, with changed bytes: checksums are off in this program alone
$(B)/first: $(TOP)/src/tests/first.c $(TOP)/src/tests/cross.c $(MODULES) $(TOP)/src/backend/utils/checks/check.c $(RUST)
	mkdir -p $(B)
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) -Wno-unused-function -DVCOL_FUZZ_SKIP_CRC -DFUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION $< $(TOP)/src/backend/utils/checks/check.c -o $@ $(LIBS)
# the libraries of others in utils/seal against the official values of NIST and RFC 9106
$(B)/seal_libs: $(TOP)/src/tests/seal_libs.c $(MODULES) $(wildcard $(TOP)/src/backend/utils/seal/*/src/*.inc)
	mkdir -p $(B)
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) $< -o $@ $(SYSLIBS)
# what AVX-512 gives beside AVX2 on this processor
$(B)/wide: $(TOP)/src/tests/wide.c $(MODULES) $(RUST)
	mkdir -p $(B)
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) $< -o $@ $(LIBS)
# writing with Intel QAT: a made plugin with and without faults, and the real one if there is one (Linux)
$(B)/qat: $(TOP)/src/tests/qat.c $(B)/vcol.o $(B)/check.o $(RUST)
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) -DPLUGIN -fPIC -shared $< -o $(B)/qat_made.so
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) $< $(B)/vcol.o $(B)/check.o -o $@ $(LIBS)
# the kernel for NVIDIA cards, after a change of cells_device.h: CLANG=clang-21
ptx:
	sh $(TOP)/src/backend/kernels/gpu/nvidia/ptx.sh
# the kernel for Vulkan devices, after a change of cells.comp
spirv:
	sh $(TOP)/src/backend/kernels/gpu/spirv.sh

# trees, graphs and state machines: both readers on files made by hand (SPEC 19.16 to 19.18); files: from and to other programs (19.22); code: words that nothing runs (19.23)
$(B)/trees $(B)/graphs $(B)/machines $(B)/changes $(B)/runs $(B)/ids $(B)/files $(B)/code $(B)/join $(B)/lists $(B)/parts $(B)/ident $(B)/names $(B)/blocks $(B)/excel $(B)/history $(B)/desk $(B)/dataset $(B)/config $(B)/notes $(B)/late: $(B)/%: $(TOP)/src/tests/%.c $(TOP)/src/tests/trees.c $(TOP)/src/tests/graphs.c $(TOP)/src/tests/machines.c $(TOP)/src/tests/changes.c $(B)/vcol.o $(B)/check.o $(RUST)
	$(CC) $(CFLAGS) $(WARN) $(ZSTD_CFLAGS) $< $(B)/vcol.o $(B)/check.o -o $@ $(LIBS)

vectors: $(B)/make_vectors
	mkdir -p $(REPO)/.dmp/conformance
	cd $(REPO) && rm -f .dmp/conformance/*.vcol .dmp/conformance/*.json && $(B)/make_vectors .dmp/conformance

# these three let processes work against each other and kill them: not on Windows (fork)
FORKS = $(if $(filter MINGW% MSYS% CYGWIN%,$(UNAME_S)),,$(B)/dataset $(B)/config $(B)/notes $(B)/late $(B)/uid)
check: $(B)/test $(B)/cross $(B)/safe $(B)/safe_rust $(B)/trees $(B)/graphs $(B)/machines $(B)/changes $(B)/runs $(B)/ids $(B)/files $(B)/code $(B)/join $(B)/lists $(B)/parts $(B)/ident $(B)/names $(B)/blocks $(B)/excel $(B)/kernels $(B)/card $(B)/workers $(B)/partset $(B)/first $(B)/tables $(B)/history $(B)/desk $(FORKS) $(B)/seal_libs $(B)/commands $(B)/threads $(B)/make_vectors
	if [ ! -f $(REPO)/.dmp/conformance/numeric.vcol ]; then mkdir -p $(REPO)/.dmp/conformance && cd $(REPO) && $(B)/make_vectors .dmp/conformance; fi
	cd $(REPO) && $(B)/test
	$(B)/kernels
	cd $(B) && TMPDIR=$(B) $(B)/card
	cd $(B) && TMPDIR=$(B) $(B)/workers
	cd $(B) && TMPDIR=$(B) $(B)/partset
	cd $(B) && TMPDIR=$(B) $(B)/first
	cd $(B) && TMPDIR=$(B) $(B)/history
	cd $(B) && TMPDIR=$(B) $(B)/desk
	if [ -n "$(FORKS)" ]; then set -e; cd $(B); export TMPDIR=$(B); rm -rf late.tmp; mkdir -p dataset.tmp config.tmp notes.tmp late.tmp; ./dataset $(B)/dataset.tmp; ./config $(B)/config.tmp; ./notes $(B)/notes.tmp; ./late $(B)/late.tmp all 3; rm -rf uid.tmp; mkdir uid.tmp; ./uid $(B)/uid.tmp; fi
	cd $(B) && TMPDIR=$(B) $(B)/tables $(REPO)/.dmp/conformance/*.vcol
	mkdir -p $(B)/commands.tmp && $(B)/commands $(B)/commands.tmp
	$(B)/threads $(B)/commands.tmp
	$(B)/seal_libs $(TOP)/src/tests/seal_values.txt
	if [ "$$(uname)" = Linux ]; then $(MAKE) -f $(TOP)/Makefile --no-print-directory $(B)/qat && cd $(B) && TMPDIR=$(B) $(B)/qat $(B)/qat_made.so; fi
	cd $(B) && TMPDIR=$(B) $(B)/trees
	cd $(B) && TMPDIR=$(B) $(B)/graphs
	cd $(B) && TMPDIR=$(B) $(B)/machines
	cd $(B) && TMPDIR=$(B) $(B)/changes
	cd $(B) && TMPDIR=$(B) $(B)/runs
	cd $(B) && TMPDIR=$(B) $(B)/join
	cd $(B) && TMPDIR=$(B) $(B)/blocks
	cd $(B) && $(B)/excel .
	cd $(B) && TMPDIR=$(B) $(B)/lists
	cd $(B) && TMPDIR=$(B) $(B)/parts
	mkdir -p $(B)/ident.tmp && $(B)/ident $(B)/ident.tmp
	cd $(B) && TMPDIR=$(B) $(B)/names
	cd $(B) && TMPDIR=$(B) $(B)/ids
	cd $(B) && TMPDIR=$(B) $(B)/files
	cd $(B) && TMPDIR=$(B) $(B)/code
	cd $(REPO) && $(B)/cross $(CHECK_FILES)
	cd $(REPO) && $(B)/cross --fuzz $(CHECK_FILES)
	cd $(REPO) && $(B)/cross --bytes $(B)/bytes.tmp $(BYTE_FILES)
	$(MAKE) -f $(TOP)/Makefile --no-print-directory rust-check

SAN = -O1 -g -Wno-maybe-uninitialized -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer
asan: $(B)/make_vectors
	if [ ! -f $(REPO)/.dmp/conformance/numeric.vcol ]; then mkdir -p $(REPO)/.dmp/conformance && cd $(REPO) && $(B)/make_vectors .dmp/conformance; fi
	mkdir -p $(B)/asan
	$(CC) $(SAN) $(WARN) $(ZSTD_CFLAGS) -c $(TOP)/src/backend/vcol.c -o $(B)/asan/vcol.o
	$(CC) $(SAN) $(WARN) $(ZSTD_CFLAGS) $(TOP)/src/tests/test.c $(B)/asan/vcol.o -o $(B)/asan/test $(LIBS)
	$(CC) $(SAN) $(WARN) $(ZSTD_CFLAGS) $(TOP)/src/tests/cross.c $(B)/asan/vcol.o $(TOP)/src/backend/utils/checks/check.c -o $(B)/asan/cross $(LIBS)
	$(CC) $(SAN) $(WARN) $(ZSTD_CFLAGS) $(TOP)/src/tests/safe.c $(B)/asan/vcol.o $(TOP)/src/backend/utils/checks/check.c -o $(B)/asan/safe $(LIBS)
	$(CC) $(SAN) $(WARN) $(ZSTD_CFLAGS) $(TOP)/src/tests/card.c -o $(B)/asan/card $(LIBS)
	cd $(B)/asan && TMPDIR=$(B)/asan ASAN_OPTIONS=protect_shadow_gap=0 $(B)/asan/card 6
	cd $(REPO) && $(B)/asan/test
	cd $(REPO) && $(B)/asan/cross $(CHECK_FILES)
	cd $(REPO) && $(B)/asan/safe $(B)/asan/safe_files

# threads of one program against each other under ThreadSanitizer. OpenSSL is not built for it: what is seen inside of it is left out. fork and cancelled processes are not for it: only these parts
RACE = -O1 -g -fsanitize=thread -fno-omit-frame-pointer
# newer GCC says of every fence that this check does not know it (logging/queue); the queue is checked through its other steps
RACE       += $(if $(findstring clang,$(shell $(CC) --version)),,-Wno-tsan)
RACE_PARTS = everything clearing old_values counted create cancel_join
races: $(RUST)
	mkdir -p $(B)/races
	$(CC) $(RACE) $(WARN) $(ZSTD_CFLAGS) -c $(TOP)/src/backend/vcol.c -o $(B)/races/vcol.o
	$(CC) $(RACE) -D_GNU_SOURCE $(WARN) $(ZSTD_CFLAGS) $(TOP)/src/tests/locks.c $(B)/races/vcol.o -o $(B)/races/locks $(LIBS)
	echo 'called_from_lib:libcrypto.so' > $(B)/races/ignored
	cd $(REPO) && for p in $(RACE_PARTS); do TSAN_OPTIONS="die_after_fork=0 exitcode=66 suppressions=$(B)/races/ignored" $(B)/races/locks 10 $$p || exit 1; done
	$(CC) $(RACE) -D_GNU_SOURCE $(WARN) $(ZSTD_CFLAGS) $(TOP)/src/tests/threads.c $(B)/races/vcol.o -o $(B)/races/threads $(LIBS)
	TSAN_OPTIONS="exitcode=66 suppressions=$(B)/races/ignored" $(B)/races/threads $(B)/races 5

# the test suite with the library watching its own locks, memory and handles (logging/checks.h). The tests give memory back through the same names (-include).
# Fails when two locks were taken in both orders or two threads were in one handle; what was not freed is only listed: asan and valgrind judge that
WATCH = -O1 -g -DVCOL_LOG_LOCKS -DVCOL_LOG_LEAKS -DVCOL_LOG_RACE
WATCH_TEST = $(WATCH) -D_GNU_SOURCE= -include $(TOP)/src/backend/logging/checks.h
watch: $(RUST)
	mkdir -p $(B)/watch
	$(CC) $(WATCH) $(WARN) $(ZSTD_CFLAGS) -c $(TOP)/src/backend/vcol.c -o $(B)/watch/vcol.o
	$(CC) $(WATCH_TEST) $(WARN) $(ZSTD_CFLAGS) $(TOP)/src/tests/test.c $(B)/watch/vcol.o -o $(B)/watch/test $(LIBS)
	rm -f $(B)/watch/report.json
	cd $(REPO) && VCOL_CHECKS=$(B)/watch/report.json $(B)/watch/test
	test -s $(B)/watch/report.json
	! grep -qE '"both_orders":\[\[|"mistakes":[1-9]' $(B)/watch/report.json
	@echo "locks and open memory: $(B)/watch/report.json"

# fuzzing: checksums are off in these builds so that changed bytes reach the decoders
FUZZ_C = -g -O1 -fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=undefined -DFUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION $(WARN) $(ZSTD_CFLAGS)
FUZZ   = -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -DFUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION $(WARN) $(ZSTD_CFLAGS)
fuzz:
	mkdir -p $(B)/fuzz
	clang $(FUZZ_C) -c $(TOP)/src/backend/vcol.c -o $(B)/fuzz/vcol.o
	clang $(FUZZ) -DFUZZ_READ $(TOP)/src/tests/fuzz/fuzz.c $(B)/fuzz/vcol.o -o $(B)/fuzz_read $(LIBS)
	clang $(FUZZ) -DFUZZ_PATCH $(TOP)/src/tests/fuzz/fuzz.c $(B)/fuzz/vcol.o -o $(B)/fuzz_patch $(LIBS)
	clang $(FUZZ) -DFUZZ_CROSS $(TOP)/src/tests/fuzz/fuzz.c $(B)/fuzz/vcol.o $(TOP)/src/backend/utils/checks/check.c -o $(B)/fuzz_cross $(LIBS)
	clang $(FUZZ) -DFUZZ_ROWS $(TOP)/src/tests/fuzz/fuzz.c $(B)/fuzz/vcol.o -o $(B)/fuzz_rows $(LIBS)
	clang $(FUZZ) -DFUZZ_TREES $(TOP)/src/tests/fuzz/fuzz.c $(B)/fuzz/vcol.o $(TOP)/src/backend/utils/checks/check.c -o $(B)/fuzz_trees $(LIBS)
	clang $(FUZZ) -DFUZZ_FILES $(TOP)/src/tests/fuzz/fuzz.c $(B)/fuzz/vcol.o $(TOP)/src/backend/utils/checks/check.c -o $(B)/fuzz_files $(LIBS)
	clang $(FUZZ) -DFUZZ_DB $(TOP)/src/tests/fuzz/fuzz.c $(B)/fuzz/vcol.o $(TOP)/src/backend/utils/checks/check.c -o $(B)/fuzz_db $(LIBS)
	clang $(FUZZ) -DFUZZ_CMD $(TOP)/src/tests/fuzz/fuzz.c $(B)/fuzz/vcol.o $(TOP)/src/backend/utils/checks/check.c -o $(B)/fuzz_cmd $(LIBS)
	clang $(FUZZ) -DFUZZ_DUMP $(TOP)/src/tests/fuzz/fuzz.c $(B)/fuzz/vcol.o $(TOP)/src/backend/utils/checks/check.c -o $(B)/fuzz_dump $(LIBS)
	clang $(FUZZ) -DFUZZ_LOOKUP $(TOP)/src/tests/fuzz/fuzz.c $(B)/fuzz/vcol.o $(TOP)/src/backend/utils/checks/check.c -o $(B)/fuzz_lookup $(LIBS)
	clang $(FUZZ) -DFUZZ_CARD $(TOP)/src/tests/fuzz/fuzz.c -o $(B)/fuzz_card $(LIBS)
	clang $(FUZZ) -DFUZZ_WEB $(TOP)/src/tests/fuzz/fuzz.c -o $(B)/fuzz_web $(LIBS)

# files from others: all checksums stay on (the target makes them right), and the reader in Rust counts its own branches, so that the fuzzer sees them too
RUST_COV = -Cpasses=sancov-module -Cllvm-args=-sanitizer-coverage-level=4 -Cllvm-args=-sanitizer-coverage-inline-8bit-counters -Cllvm-args=-sanitizer-coverage-pc-table -Cllvm-args=-sanitizer-coverage-trace-compares -Cdebug-assertions=on
FUZZ_S   = -g -O1 -fno-sanitize-recover=undefined $(WARN) $(ZSTD_CFLAGS)
RUST_HOST = $(shell rustc -vV | sed -n 's/^host: //p')
fuzz: fuzz-safe
fuzz-safe:
	mkdir -p $(B)/fuzz
	RUSTFLAGS="$(RUST_COV)" CARGO_PROFILE_RELEASE_LTO=off CARGO_PROFILE_RELEASE_CODEGEN_UNITS=8 cargo build --release --locked -p vcol-safe-ffi --target $(RUST_HOST) --manifest-path $(SAFE)/Cargo.toml --target-dir $(B)/fuzz/rust
	clang $(FUZZ_S) -fsanitize=fuzzer-no-link,address,undefined -c $(TOP)/src/backend/vcol.c -o $(B)/fuzz/vcol_safe.o
	clang $(FUZZ_S) -fsanitize=fuzzer,address,undefined -DFUZZ_SAFE $(TOP)/src/tests/fuzz/fuzz.c $(B)/fuzz/vcol_safe.o $(TOP)/src/backend/utils/checks/check.c -o $(B)/fuzz_safe $(B)/fuzz/rust/$(RUST_HOST)/release/libvcol_safe_ffi.a $(SYSLIBS)

REPLAY = $(SAN) -DFUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION -DFUZZ_REPLAY $(WARN) $(ZSTD_CFLAGS)
replay:
	mkdir -p $(B)/replay
	$(CC) $(REPLAY) -c $(TOP)/src/backend/vcol.c -o $(B)/replay/vcol.o
	$(CC) $(REPLAY) -DFUZZ_READ $(TOP)/src/tests/fuzz/fuzz.c $(B)/replay/vcol.o -o $(B)/replay_read $(LIBS)
	$(CC) $(REPLAY) -DFUZZ_PATCH $(TOP)/src/tests/fuzz/fuzz.c $(B)/replay/vcol.o -o $(B)/replay_patch $(LIBS)
	$(CC) $(REPLAY) -DFUZZ_CROSS $(TOP)/src/tests/fuzz/fuzz.c $(B)/replay/vcol.o $(TOP)/src/backend/utils/checks/check.c -o $(B)/replay_cross $(LIBS)

# One folder with the programs, LICENSE, NOTICE, README.md and config/ side by side (.dmp/design/install-folder.md). vcol setup makes config/ and never writes over a file that is there
FOLDER ?= $(HOME)/Vcol
install-folder: cli
	install -d $(DESTDIR)$(FOLDER)
	install -m 755 $(B)/vcol $(B)/vcol-query $(DESTDIR)$(FOLDER)/
	install -m 644 $(TOP)/../LICENSE $(TOP)/../NOTICE $(TOP)/../README.md $(DESTDIR)$(FOLDER)/
	$(DESTDIR)$(FOLDER)/vcol setup $(DESTDIR)$(FOLDER)

install: all
	rm -f $(B)/lib/vcol.pc && $(MAKE) -f $(TOP)/Makefile --no-print-directory $(B)/lib/vcol.pc PREFIX=$(PREFIX)
	install -d $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(PREFIX)/lib/pkgconfig $(DESTDIR)$(PREFIX)/include/utils $(DESTDIR)$(PREFIX)/include/db/sql $(DESTDIR)$(PREFIX)/include/db/nosql $(DESTDIR)$(PREFIX)/include/porting/golang $(DESTDIR)$(PREFIX)/include/porting/rust $(DESTDIR)$(PREFIX)/include/porting/tools/archive $(DESTDIR)$(PREFIX)/include/porting/tools/fs $(DESTDIR)$(PREFIX)/include/utils/viewers/regex $(DESTDIR)$(PREFIX)/include/porting/tools/logs $(DESTDIR)$(PREFIX)/include/porting/tools/version $(DESTDIR)$(PREFIX)/include/porting/tools/connect $(DESTDIR)$(PREFIX)/include/logging/audit $(DESTDIR)$(PREFIX)/include/logging/crash $(DESTDIR)$(PREFIX)/include/workers $(DESTDIR)$(PREFIX)/include/utils/blocks $(DESTDIR)$(PREFIX)/include/utils/dataset $(DESTDIR)$(PREFIX)/include/utils/config $(DESTDIR)$(PREFIX)/include/utils/notes $(DESTDIR)$(PREFIX)/include/utils/filelog $(DESTDIR)$(PREFIX)/include/utils/identity $(DESTDIR)$(PREFIX)/include/utils/autosave $(DESTDIR)$(PREFIX)/include/utils/package $(DESTDIR)$(PREFIX)/include/utils/nested $(DESTDIR)$(PREFIX)/include/utils/partitions $(DESTDIR)$(PREFIX)/include/utils/viewing $(DESTDIR)$(PREFIX)/include/utils/viewers $(DESTDIR)$(PREFIX)/include/utils/viewers/md $(DESTDIR)$(PREFIX)/include/utils/viewers/hex $(DESTDIR)$(PREFIX)/include/utils/viewers/text $(DESTDIR)$(PREFIX)/include/utils/viewers/docx $(DESTDIR)$(PREFIX)/include/utils/viewers/pdf $(DESTDIR)$(PREFIX)/include/utils/viewers/data $(DESTDIR)$(PREFIX)/include/utils/viewers/media $(DESTDIR)$(PREFIX)/include/utils/viewers/external $(DESTDIR)$(PREFIX)/include/utils/viewers/external/libreoffice $(DESTDIR)$(PREFIX)/include/utils/viewers/external/ffmpeg $(DESTDIR)$(PREFIX)/include/utils/versioning/external $(DESTDIR)$(PREFIX)/include/utils/versioning/external/git $(DESTDIR)$(PREFIX)/include/utils/versioning/external/code
	install -m 755 $(B)/vcol $(DESTDIR)$(PREFIX)/bin/vcol
	install -m 755 $(B)/vcol-query $(DESTDIR)$(PREFIX)/bin/vcol-query
	install -m 755 $(B)/lib/libvcol.so $(DESTDIR)$(PREFIX)/lib/libvcol.so
	install -m 644 $(B)/lib/libvcol.a $(DESTDIR)$(PREFIX)/lib/libvcol.a
	install -m 644 $(RUST) $(DESTDIR)$(PREFIX)/lib/libvcol_safe_ffi.a
	install -m 644 $(B)/lib/vcol.pc $(DESTDIR)$(PREFIX)/lib/pkgconfig/vcol.pc
	install -m 644 $(TOP)/src/backend/vcol.h $(DESTDIR)$(PREFIX)/include/vcol.h
	install -m 644 $(TOP)/src/backend/utils/utils.h $(DESTDIR)$(PREFIX)/include/utils/utils.h
	install -m 644 $(TOP)/src/backend/db/db.h $(DESTDIR)$(PREFIX)/include/db/db.h
	install -m 644 $(TOP)/src/backend/db/sql/sql.h $(DESTDIR)$(PREFIX)/include/db/sql/sql.h
	install -m 644 $(TOP)/src/backend/db/nosql/nosql.h $(DESTDIR)$(PREFIX)/include/db/nosql/nosql.h
	install -m 644 $(TOP)/src/backend/logging/logging.h $(DESTDIR)$(PREFIX)/include/logging/logging.h
	install -m 644 $(TOP)/src/backend/logging/audit/audit.h $(DESTDIR)$(PREFIX)/include/logging/audit/audit.h
	install -m 644 $(TOP)/src/backend/logging/crash/crash.h $(DESTDIR)$(PREFIX)/include/logging/crash/crash.h
	install -m 644 $(TOP)/src/backend/porting/tools/archive/archive.h $(DESTDIR)$(PREFIX)/include/porting/tools/archive/archive.h
	install -m 644 $(TOP)/src/backend/porting/tools/fs/fs.h $(DESTDIR)$(PREFIX)/include/porting/tools/fs/fs.h
	install -m 644 $(TOP)/src/backend/porting/tools/logs/logs.h $(DESTDIR)$(PREFIX)/include/porting/tools/logs/logs.h
	install -m 644 $(TOP)/src/backend/porting/tools/connect/connect.h $(DESTDIR)$(PREFIX)/include/porting/tools/connect/connect.h
	install -m 644 $(TOP)/src/backend/porting/tools/connect/parts.h $(DESTDIR)$(PREFIX)/include/porting/tools/connect/parts.h
	install -m 644 $(TOP)/src/backend/porting/tools/version/version.h $(DESTDIR)$(PREFIX)/include/porting/tools/version/version.h
	install -m 644 $(TOP)/src/backend/utils/blocks/blocks.h $(DESTDIR)$(PREFIX)/include/utils/blocks/blocks.h
	install -m 644 $(TOP)/src/backend/utils/dataset/dataset.h $(DESTDIR)$(PREFIX)/include/utils/dataset/dataset.h
	install -m 644 $(TOP)/src/backend/utils/config/config.h $(DESTDIR)$(PREFIX)/include/utils/config/config.h
	install -m 644 $(TOP)/src/backend/utils/notes/notes.h $(DESTDIR)$(PREFIX)/include/utils/notes/notes.h
	install -m 644 $(TOP)/src/backend/utils/filelog/filelog.h $(DESTDIR)$(PREFIX)/include/utils/filelog/filelog.h
	install -m 644 $(TOP)/src/backend/utils/identity/identity.h $(DESTDIR)$(PREFIX)/include/utils/identity/identity.h
	install -m 644 $(TOP)/src/backend/utils/autosave/autosave.h $(DESTDIR)$(PREFIX)/include/utils/autosave/autosave.h
	install -m 644 $(TOP)/src/backend/utils/package/package.h $(DESTDIR)$(PREFIX)/include/utils/package/package.h
	install -m 644 $(TOP)/src/backend/utils/nested/nested.h $(DESTDIR)$(PREFIX)/include/utils/nested/nested.h
	install -m 644 $(TOP)/src/backend/utils/viewing/viewing.h $(DESTDIR)$(PREFIX)/include/utils/viewing/viewing.h
	install -m 644 $(TOP)/src/backend/utils/viewers/regex/regex.h $(DESTDIR)$(PREFIX)/include/utils/viewers/regex/regex.h
	install -m 644 $(TOP)/src/backend/utils/viewers/linker.h $(DESTDIR)$(PREFIX)/include/utils/viewers/linker.h
	install -m 644 $(TOP)/src/backend/utils/viewers/md/md.h $(DESTDIR)$(PREFIX)/include/utils/viewers/md/md.h
	install -m 644 $(TOP)/src/backend/utils/viewers/hex/hex.h $(DESTDIR)$(PREFIX)/include/utils/viewers/hex/hex.h
	install -m 644 $(TOP)/src/backend/utils/viewers/text/text.h $(DESTDIR)$(PREFIX)/include/utils/viewers/text/text.h
	install -m 644 $(TOP)/src/backend/utils/viewers/docx/docx.h $(DESTDIR)$(PREFIX)/include/utils/viewers/docx/docx.h
	install -m 644 $(TOP)/src/backend/utils/viewers/pdf/pdf.h $(DESTDIR)$(PREFIX)/include/utils/viewers/pdf/pdf.h
	install -m 644 $(TOP)/src/backend/utils/viewers/data/data.h $(DESTDIR)$(PREFIX)/include/utils/viewers/data/data.h
	install -m 644 $(TOP)/src/backend/utils/viewers/media/media.h $(DESTDIR)$(PREFIX)/include/utils/viewers/media/media.h
	install -m 644 $(TOP)/src/backend/utils/viewers/viewers.h $(DESTDIR)$(PREFIX)/include/utils/viewers/viewers.h
	install -m 644 $(TOP)/src/backend/utils/viewers/external/external.h $(DESTDIR)$(PREFIX)/include/utils/viewers/external/external.h
	install -m 644 $(TOP)/src/backend/utils/viewers/external/libreoffice/libreoffice.h $(DESTDIR)$(PREFIX)/include/utils/viewers/external/libreoffice/libreoffice.h
	install -m 644 $(TOP)/src/backend/utils/viewers/external/ffmpeg/ffmpeg.h $(DESTDIR)$(PREFIX)/include/utils/viewers/external/ffmpeg/ffmpeg.h
	install -m 644 $(TOP)/src/backend/utils/versioning/external/external.h $(DESTDIR)$(PREFIX)/include/utils/versioning/external/external.h
	install -m 644 $(TOP)/src/backend/utils/versioning/external/git/git.h $(DESTDIR)$(PREFIX)/include/utils/versioning/external/git/git.h
	install -m 644 $(TOP)/src/backend/utils/versioning/external/code/code.h $(DESTDIR)$(PREFIX)/include/utils/versioning/external/code/code.h
	install -m 644 $(TOP)/src/backend/utils/partitions/sets.h $(DESTDIR)$(PREFIX)/include/utils/partitions/sets.h
	install -m 644 $(TOP)/src/backend/db/tables.h $(DESTDIR)$(PREFIX)/include/db/tables.h
	install -m 644 $(TOP)/src/backend/workers/workport.h $(DESTDIR)$(PREFIX)/include/workers/workport.h
	install -m 644 $(TOP)/src/backend/porting/golang/goport.h $(DESTDIR)$(PREFIX)/include/porting/golang/goport.h
	install -m 644 $(TOP)/src/backend/porting/rust/rsport.h $(DESTDIR)$(PREFIX)/include/porting/rust/rsport.h
	mkdir -p $(DESTDIR)$(PREFIX)/share/doc/vcol
	install -m 644 $(TOP)/../LICENSE $(TOP)/../NOTICE $(DESTDIR)$(PREFIX)/share/doc/vcol/

clean:
	rm -rf $(B)


.PHONY: hosts check-hosts install-folder ptx spirv all lib cli vcol-ver vcol-docker check-docker vectors check check-system check-git check-dev check-viewers check-addons rust-check asan races watch fuzz fuzz-safe replay install clean
