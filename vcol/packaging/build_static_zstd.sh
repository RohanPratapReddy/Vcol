#!/bin/sh
# Builds a static, position-independent libzstd from the official source release into PREFIX (lib/libzstd.a, include/zstd.h), for release wheels:
#     sh packaging/build_static_zstd.sh /opt/zstd-static
#     VCOL_STATIC_ZSTD=1 VCOL_ZSTD_PREFIX=/opt/zstd-static python -m build      (see setup.py)
# The tarball is checked against a pinned SHA-256 (the one the zstd project publishes next to the release), so a changed download stops the build.
set -eu
PREFIX=${1:?usage: build_static_zstd.sh PREFIX}
VER=1.5.7
SHA256=eb33e51f49a15e023950cd7825ca74a4a2b43db8354825ac24fc1b7ee09e6fa3
URL="https://github.com/facebook/zstd/releases/download/v$VER/zstd-$VER.tar.gz"
if [ "$(uname -s)" = Darwin ]; then export MACOSX_DEPLOYMENT_TARGET=${MACOSX_DEPLOYMENT_TARGET:-11.0}; fi
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
curl -fsSL --retry 3 -o "$WORK/zstd.tar.gz" "$URL"
if command -v sha256sum >/dev/null 2>&1; then GOT=$(sha256sum "$WORK/zstd.tar.gz" | cut -d' ' -f1); else GOT=$(shasum -a 256 "$WORK/zstd.tar.gz" | cut -d' ' -f1); fi
if [ "$GOT" != "$SHA256" ]; then echo "zstd-$VER.tar.gz has SHA-256 $GOT, expected $SHA256" >&2; exit 1; fi
tar -xzf "$WORK/zstd.tar.gz" -C "$WORK"
cd "$WORK/zstd-$VER/lib"
make -j4 libzstd.a CFLAGS="-O2 -fPIC" >/dev/null
make install-static install-includes PREFIX="$PREFIX" >/dev/null
ls -l "$PREFIX/lib/libzstd.a" "$PREFIX/include/zstd.h"
