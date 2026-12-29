#!/bin/sh
# ptx.sh : cells_device.h -> cells_ptx.h. CLANG: a clang that knows nvptx64 (20 or later)
set -eu
cd "$(dirname "$0")"
{
    echo '/* kernels/gpu/nvidia/cells_ptx.h: made from cells_device.h by ptx.sh; do not edit. Lines, because some compilers allow only short texts. */'
    echo 'static const char *const cells_ptx[] = {'
    "${CLANG:-clang}" --target=nvptx64-nvidia-cuda -march=sm_52 -O2 -ffreestanding -ffp-contract=off -nostdlib -Wall -Wextra -Werror -x c -S cells_device.h -o - |
        sed -e 's,[[:space:]]*//.*$,,' -e '/^[[:space:]]*$/d' -e 's/\\/\\\\/g' -e 's/"/\\"/g' -e 's/	/ /g' -e 's/^/    "/' -e 's/$/\\n",/'
    echo '};'
} > cells_ptx.h.new
mv cells_ptx.h.new cells_ptx.h
