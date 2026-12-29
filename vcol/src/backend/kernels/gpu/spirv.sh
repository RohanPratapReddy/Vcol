#!/bin/sh
# spirv.sh : cells.comp -> cells_spv.h. Needs glslang-tools and spirv-tools; TOOLS: the folder they are in, with a / at the end
set -eu
cd "$(dirname "$0")"
W=$(mktemp -d)
trap 'rm -f "${W:?}/a.spv" "${W:?}/b.spv"; rmdir "${W:?}"' EXIT
"${TOOLS:-}glslangValidator" --target-env vulkan1.2 -V cells.comp -o "$W/a.spv" > /dev/null
"${TOOLS:-}spirv-opt" -O "$W/a.spv" -o "$W/b.spv"
"${TOOLS:-}spirv-val" --target-env vulkan1.2 --scalar-block-layout "$W/b.spv"
{
    echo '/* kernels/gpu/cells_spv.h: made from cells.comp by spirv.sh; do not edit */'
    echo 'static const uint32_t cells_spv[] = {'
    od -An -v -tx4 "$W/b.spv" | sed 's/ *\([0-9a-f]\{8\}\)/0x\1,/g'
    echo '};'
} > cells_spv.h.new
mv cells_spv.h.new cells_spv.h
