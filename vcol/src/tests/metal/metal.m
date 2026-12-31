/* metal.m: would Metal make reading faster on a Mac? The kernel in cells.metal against the same steps on the processor, then the speed of both. A trial, not part of the library:
 *   clang -O2 -fobjc-arc vcol/src/tests/metal/metal.m -framework Foundation -framework Metal -o metal && ./metal vcol/src/tests/metal/cells.metal
 * Processor and card share the memory, so nothing is copied. */
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../../backend/vcol.h"
/* kernels ask for their variables as the library does; here there is no settings.json */
static const char *sys_env(const char *name) { const char *s = getenv(name); return s && *s ? s : NULL; }
#include "../../backend/kernels/kernel.c"
#include "jobs.h"
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

static double ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6; }
static id<MTLCommandQueue> queue;
static id<MTLComputePipelineState> steps;
static id<MTLBuffer> in, to;
/* -> milliseconds until it is done; on_card: those of the card alone */
static double go(const Jobs *j, double *on_card) {
    const uint64_t push[2] = {j->cells, j->which};
    const double t = ms();
    id<MTLCommandBuffer> b = [queue commandBuffer];
    id<MTLComputeCommandEncoder> e = [b computeCommandEncoder];
    [e setComputePipelineState:steps];
    [e setBuffer:in offset:0 atIndex:0];
    [e setBuffer:to offset:0 atIndex:1];
    [e setBytes:push length:sizeof push atIndex:2];
    [e setThreadgroupMemoryLength:4096 atIndex:0];
    [e dispatchThreadgroups:MTLSizeMake(j->groups, 1, 1) threadsPerThreadgroup:MTLSizeMake(256, 1, 1)];
    [e endEncoding];
    [b commit];
    [b waitUntilCompleted];
    if (b.status != MTLCommandBufferStatusCompleted) { printf("the card failed: %s\n", b.error.localizedDescription.UTF8String); exit(1); }
    *on_card = (b.GPUEndTime - b.GPUStartTime) * 1e3;
    return ms() - t;
}
int main(int c, char **v) {
    @autoreleasepool {
        id<MTLDevice> card = MTLCreateSystemDefaultDevice();
        if (!card || c < 2) { puts(card ? "metal cells.metal" : "no Metal device here"); return card ? 2 : 0; }
        printf("%s, shared memory %d, %ld processors\n", card.name.UTF8String, (int)card.hasUnifiedMemory, sysconf(_SC_NPROCESSORS_ONLN));
        NSError *bad = nil;
        NSString *text = [NSString stringWithContentsOfFile:@(v[1]) encoding:NSUTF8StringEncoding error:&bad];
        double t = ms();
        id<MTLLibrary> lib = text ? [card newLibraryWithSource:text options:nil error:&bad] : nil;
        id<MTLFunction> f = lib ? [lib newFunctionWithName:@"vcol_cells"] : nil;
        steps = f ? [card newComputePipelineStateWithFunction:f error:&bad] : nil;
        if (!steps) { printf("the kernel was refused: %s\n", bad.localizedDescription.UTF8String); return 1; }
        printf("kernel made in %.1f ms, up to %lu threads in a group\n", ms() - t, (unsigned long)steps.maxTotalThreadsPerThreadgroup);
        if (steps.maxTotalThreadsPerThreadgroup < 256) { puts("too few threads in a group"); return 1; }
        queue = [card newCommandQueue];
        in = [card newBufferWithLength:ROOM_IN options:MTLResourceStorageModeShared];
        to = [card newBufferWithLength:ROOM_TO options:MTLResourceStorageModeShared];
        uint8_t *host = (uint8_t *)malloc(ROOM_IN), *want = (uint8_t *)malloc(ROOM_TO), *tmp = (uint8_t *)malloc(2 * 65536 * 8 + 256);
        if (!queue || !in || !to || !host || !want || !tmp) { puts("no memory"); return 1; }
        uint64_t bytes = 0; int wrong = 0, rounds = 0; double x;
        for (t = ms(); rounds < 400 && ms() - t < 20000; rounds++) @autoreleasepool {
            job_seed = (uint64_t)rounds + 1; memset(host, 0, 64); const Jobs a = jobs_make(host, (uint64_t)(uintptr_t)host, (uint64_t)(uintptr_t)want, 24, -1);
            memset(want, 0x5A, a.out + 64); jobs_run(&a);
            job_seed = (uint64_t)rounds + 1; const Jobs b = jobs_make((uint8_t *)in.contents, 0, 0, 24, -1);
            memset(to.contents, 0x5A, b.out + 64); go(&b, &x);
            bytes += a.out;
            if (memcmp(want, to.contents, a.out + 64) && !wrong++) for (int k = 0; k < 24; k++) {
                const CardCell *q = (const CardCell *)(uintptr_t)a.cells + k; const uint64_t o = q->out - (uint64_t)(uintptr_t)want;
                if (memcmp(want + o, (uint8_t *)to.contents + o, (uint64_t)q->n * q->w)) printf("round %d job %d: kind %u sw %u w %u bits %u sums %u table %d by %g\n", rounds, k, q->kind, q->sw, q->w, q->bits, q->sums, q->table != 0, q->by);
            }
        }
        printf("%d rounds, %.0f MB compared, %d wrong\n", rounds, (double)bytes / 1e6, wrong);
        static const char *what[STYLES] = {"sums of 2 planes", "13 bits", "20 bits / 100", "table by bytes", "6 planes", "runs of 100"};
        for (int k = 0; k < STYLES; k++) {
            double whole = 1e9, only = 1e9, cpu = 1e9; int has = 1;
            job_seed = 5; const Jobs a = jobs_make(host, (uint64_t)(uintptr_t)host, (uint64_t)(uintptr_t)want, 64, k);
            job_seed = 5; const Jobs b = jobs_make((uint8_t *)in.contents, 0, 0, 64, k);
            for (int r = 0; r < 25; r++) @autoreleasepool {
                double y = go(&b, &x);
                if (y < whole) whole = y;
                if (x < only) only = x;
                y = ms(); has = jobs_library(&a, k, tmp); y = ms() - y;
                if (y < cpu) cpu = y;
            }
            printf("%-18s %5.1f MB: card %6.2f ms (%6.2f without the way there) = %5.1f GB/s", what[k], (double)b.out / 1e6, whole, only, (double)b.out / whole / 1e6);
            if (has) printf("; processor, 1 thread %6.2f ms = %5.1f GB/s\n", cpu, (double)b.out / cpu / 1e6); else puts("");
        }
        return wrong != 0;
    }
}
