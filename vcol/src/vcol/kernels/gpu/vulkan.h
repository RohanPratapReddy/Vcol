/* kernels/gpu/vulkan.h: the graphics card of a program that has a Vulkan device (AMD, Intel, and others). Part of vcol.c. */
#ifndef VCOL_KERNELS_GPU_VULKAN_H
#define VCOL_KERNELS_GPU_VULKAN_H
/* what vulkan.h of the Vulkan SDK says, as far as it is used here, so that nobody needs the SDK to compile Vcol; tests/card.c compares the two. Handles of 64 bits, others are pointers */
#ifdef _WIN32
#define VLK_CALL __stdcall
#else
#define VLK_CALL
#endif
enum { VLK_LOST = -4, VLK_COMPUTE = 0x20, VLK_COPY_STAGE = 0x1000, VLK_SHADER = 0x800, VLK_ALL = 0x10000, VLK_READ = 0x20, VLK_WRITE = 0x40, VLK_COPY_READ = 0x800, VLK_COPY_WRITE = 0x1000, VLK_ANY_READ = 0x8000, VLK_ANY_WRITE = 0x10000 };
typedef struct { int type; const void *next; uint32_t flags, family; } VlkPoolInfo;
typedef struct { int type; const void *next; uint64_t pool; int level; uint32_t count; } VlkCommandInfo;
typedef struct { int type; const void *next; uint32_t flags; const void *from; } VlkBeginInfo;
typedef struct { int type; const void *next; uint32_t flags; } VlkFenceInfo;
typedef struct { int type; const void *next; uint32_t nwait; const uint64_t *wait; const uint32_t *stages; uint32_t ncommand; void *const *command; uint32_t nsignal; const uint64_t *signal; } VlkSubmitInfo;
typedef struct { int type; const void *next; uint32_t from, to; } VlkBarrier;
typedef struct { uint64_t from, to, size; } VlkCopy;
typedef struct { uint32_t stages, offset, size; } VlkPush;
typedef struct { int type; const void *next; uint32_t flags, nsets; const uint64_t *sets; uint32_t npush; const VlkPush *push; } VlkLayoutInfo;
typedef struct { int type; const void *next; uint32_t flags; size_t size; const uint32_t *code; } VlkCodeInfo;
typedef struct { int type; const void *next; uint32_t flags; int stage; uint64_t code; const char *name; const void *constants; } VlkStageInfo;
typedef struct { int type; const void *next; uint32_t flags; VlkStageInfo stage; uint64_t layout, base; int index; } VlkKernelInfo;

enum { VLK_SLOTS = 2 };                                    /* one is filled while the card works on the other */
typedef struct { void *command; uint64_t fence, used; int open, sent; } VlkSlot;
struct W5Vk {
    W5Vulkan own;                                          /* what the caller gave */
    pthread_mutex_t lock;                                  /* one read at a time */
    uint64_t pool, layout, code, kernel, half;             /* half: bytes of the staging memory for each slot */
    VlkSlot slot[VLK_SLOTS];
    int now, ran, lost;                                    /* the slot that is filled; a kernel ran since the last barrier; the device is gone */
#define VLK_CALLS(F) \
    F(int, CreateCommandPool, (void *, const VlkPoolInfo *, const void *, uint64_t *)) F(void, DestroyCommandPool, (void *, uint64_t, const void *)) \
    F(int, AllocateCommandBuffers, (void *, const VlkCommandInfo *, void **)) F(int, BeginCommandBuffer, (void *, const VlkBeginInfo *)) F(int, EndCommandBuffer, (void *)) \
    F(int, CreateFence, (void *, const VlkFenceInfo *, const void *, uint64_t *)) F(void, DestroyFence, (void *, uint64_t, const void *)) \
    F(int, ResetFences, (void *, uint32_t, const uint64_t *)) F(int, WaitForFences, (void *, uint32_t, const uint64_t *, uint32_t, uint64_t)) \
    F(int, CreatePipelineLayout, (void *, const VlkLayoutInfo *, const void *, uint64_t *)) F(void, DestroyPipelineLayout, (void *, uint64_t, const void *)) \
    F(int, CreateShaderModule, (void *, const VlkCodeInfo *, const void *, uint64_t *)) F(void, DestroyShaderModule, (void *, uint64_t, const void *)) \
    F(int, CreateComputePipelines, (void *, uint64_t, uint32_t, const VlkKernelInfo *, const void *, uint64_t *)) F(void, DestroyPipeline, (void *, uint64_t, const void *)) \
    F(void, CmdBindPipeline, (void *, int, uint64_t)) F(void, CmdPushConstants, (void *, uint64_t, uint32_t, uint32_t, uint32_t, const void *)) F(void, CmdDispatch, (void *, uint32_t, uint32_t, uint32_t)) \
    F(void, CmdCopyBuffer, (void *, uint64_t, uint64_t, uint32_t, const VlkCopy *)) \
    F(void, CmdPipelineBarrier, (void *, uint32_t, uint32_t, uint32_t, uint32_t, const VlkBarrier *, uint32_t, const void *, uint32_t, const void *)) \
    F(int, QueueSubmit, (void *, uint32_t, const VlkSubmitInfo *, uint64_t))
#define VLK_FIELD(result, name, args) result (VLK_CALL *name) args;
    VLK_CALLS(VLK_FIELD)
#undef VLK_FIELD
};
/* where the addresses at[k] lie: block[k] is the buffer of the caller that holds size[k] bytes from there */
static int vlk_blocks(const W5VkBuffer *block, const uint64_t *at, const uint64_t *size, int n, char *err, size_t errlen);
static int vlk_up(W5Vk *v, const W5VkBuffer *block, uint64_t to, const void *from, uint64_t n, char *err, size_t errlen);      /* returns when `from` may be used again */
static int vlk_cells(W5Vk *v, uint64_t cells, uint64_t which, uint32_t groups, char *err, size_t errlen);
static int vlk_wait(W5Vk *v, char *err, size_t errlen);
#endif
