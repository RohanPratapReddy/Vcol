/* kernels/gpu/gpu.c: the graphics cards behind one set of calls. Part of vcol.c. NVIDIA finds everything by the addresses; a Vulkan device is opened by the caller (w5vk_open). */
#include "nvidia/cells_ptx.h"
#include "nvidia/nvidia.h"
#include "nvidia/nvidia.c"
#include "cells_spv.h"
#include "vulkan.h"
#include "vulkan.c"

typedef struct { NvCard nv; W5Vk *vk; const W5VkBuffer *block; } GpuCard;            /* vk NULL: NVIDIA. block: of the values, the mask and the working memory */
static int gpu_open(GpuCard *c, W5Vk *vk, const W5VkBuffer *block, const uint64_t at[3], const uint64_t size[3], char *err, size_t errlen) {
    memset(c, 0, sizeof *c);
    if (!vk) return nv_open(&c->nv, at, size, 3, err, errlen);
    c->vk = vk; c->block = block;
    return vk->lost ? vlk_say("the graphics card was lost by an earlier error: open it again", err, errlen) : vlk_blocks(block, at, size, 3, err, errlen);
}
static int gpu_ready(GpuCard *c, char *err, size_t errlen) { return c->vk ? 0 : nv_ready(&c->nv, err, errlen); }
static void gpu_close(GpuCard *c) { if (!c->vk) nv_close(&c->nv); }
enum { GPU_VALUES, GPU_MASK, GPU_WORK };
static int gpu_up(const GpuCard *c, int where, uint64_t to, const void *from, uint64_t n, char *err, size_t errlen) {
    return c->vk ? vlk_up(c->vk, &c->block[where], to, from, n, err, errlen) : nv_up(&c->nv, to, from, n, err, errlen);
}
static int gpu_cells(const GpuCard *c, uint64_t cells, uint64_t which, uint32_t groups, char *err, size_t errlen) {
    return c->vk ? vlk_cells(c->vk, cells, which, groups, err, errlen) : nv_cells(&c->nv, cells, which, groups, err, errlen);
}
static int gpu_wait(const GpuCard *c, char *err, size_t errlen) { return c->vk ? vlk_wait(c->vk, err, errlen) : nv_wait(&c->nv, err, errlen); }
