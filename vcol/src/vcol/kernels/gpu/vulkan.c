/* kernels/gpu/vulkan.c: the kernel on a Vulkan device of the caller. Part of vcol.c, which is not linked to Vulkan: the functions come from the caller's device.
 *
 * - Vcol takes no memory for data on the card: values, mask, working memory and the staging memory that all bytes travel through are the caller's. Its own are the kernel,
 *   two lists of commands and two fences, from w5vk_open to w5vk_close.
 * - The staging memory has two halves. One is filled while the card works on what the other brought; a half that is full is sent, and so is one whose kernel can begin.
 * - Everything goes through one queue in the order in which it is sent. The working memory is used again for every piece, so a barrier stands before each kernel and
 *   before the first copy behind one.
 * - No AMD card was at hand: until it ran on one, VCOL_UNTESTED=vulkan has to say that it may be used. */
static int vlk_say(const char *what, char *err, size_t errlen) { if (err && errlen) snprintf(err, errlen, "%s", what); return -1; }
static int vlk_fail(W5Vk *v, const char *what, int code, char *err, size_t errlen) {
    if (code == VLK_LOST) v->lost = 1;
    if (err && errlen) snprintf(err, errlen, "the graphics card: %s (Vulkan result %d)", what, code);
    return -1;
}
static void vlk_barrier(W5Vk *v, uint32_t stages, uint32_t uses) {
    const VlkBarrier b = {46, NULL, VLK_WRITE | VLK_COPY_WRITE, uses};
    v->CmdPipelineBarrier(v->slot[v->now].command, VLK_SHADER | VLK_COPY_STAGE, stages, 0, 1, &b, 0, NULL, 0, NULL);
    v->ran = 0;
}
#define VLK_NEXT VLK_SHADER | VLK_COPY_STAGE, VLK_READ | VLK_WRITE | VLK_COPY_READ | VLK_COPY_WRITE
static int vlk_done(W5Vk *v, VlkSlot *s, char *err, size_t errlen) {               /* waits until the card has done what this slot brought */
    if (!s->sent) return 0;
    s->sent = 0;
    int e = v->WaitForFences(v->own.device, 1, &s->fence, 1, UINT64_MAX);
    for (int k = 0; e && e != VLK_LOST && k < 1000; k++) {               /* no memory for the waiting itself: the card may still write, so this cannot be the end */
        v9_sleep_ms(1);
        e = v->WaitForFences(v->own.device, 1, &s->fence, 1, UINT64_MAX);
    }
    if (!e) e = v->ResetFences(v->own.device, 1, &s->fence);
    if (e) v->lost = 1;                                    /* the fence cannot be used again */
    return e ? vlk_fail(v, "the work was not finished", e, err, errlen) : 0;
}
static int vlk_begin(W5Vk *v, char *err, size_t errlen) {
    VlkSlot *s = &v->slot[v->now];
    if (v->lost) return vlk_fail(v, "it was lost by an earlier error", VLK_LOST, err, errlen);      /* another thread had it */
    if (s->open) return 0;
    if (vlk_done(v, s, err, errlen)) return -1;
    const VlkBeginInfo b = {42, NULL, 1, NULL};            /* ONE_TIME_SUBMIT */
    const int e = v->BeginCommandBuffer(s->command, &b);
    if (e) return vlk_fail(v, "no commands can be written", e, err, errlen);
    s->open = 1; s->used = 0;
    return 0;
}
static int vlk_send(W5Vk *v, char *err, size_t errlen) {
    VlkSlot *s = &v->slot[v->now];
    const int ran = v->ran;
    s->open = 0; v->ran = 1;                               /* if this fails, its barriers are lost with it */
    int e = v->EndCommandBuffer(s->command);
    if (e) return vlk_fail(v, "the commands cannot be ended", e, err, errlen);
    const VlkSubmitInfo i = {4, NULL, 0, NULL, NULL, 1, &s->command, 0, NULL};
    if (v->own.lock) v->own.lock(v->own.user);
    e = v->QueueSubmit(v->own.queue, 1, &i, s->fence);
    if (v->own.unlock) v->own.unlock(v->own.user);
    if (e) return vlk_fail(v, "the commands cannot be sent", e, err, errlen);
    v->ran = ran; s->sent = 1; v->now = (v->now + 1) % VLK_SLOTS;
    return 0;
}
static int vlk_blocks(const W5VkBuffer *b, const uint64_t *at, const uint64_t *size, int n, char *err, size_t errlen) {
    int some = 0;
    for (int k = 0; k < n; k++) {
        if (!size[k]) continue;
        if (!b || !b[k].buffer || !b[k].address || at[k] < b[k].address) return vlk_say("an address is not in the memory of a graphics card", err, errlen);
        if (at[k] - b[k].address > b[k].size || size[k] > b[k].size - (at[k] - b[k].address)) return vlk_say("the memory of the graphics card ends too early", err, errlen);
        some = 1;
    }
    return some ? 0 : vlk_say("no memory of a graphics card was given", err, errlen);
}
static int vlk_up(W5Vk *v, const W5VkBuffer *b, uint64_t to, const void *from, uint64_t n, char *err, size_t errlen) {
    const uint8_t *p = (const uint8_t *)from;
    while (n) {
        if (vlk_begin(v, err, errlen)) return -1;
        VlkSlot *s = &v->slot[v->now];
        const uint64_t room = v->half - s->used, m = n < room ? n : room;
        if (!m) { if (vlk_send(v, err, errlen)) return -1; continue; }
        const VlkCopy c = {(uint64_t)v->now * v->half + s->used, to - b->address, m};
        memcpy((uint8_t *)v->own.staging + c.from, p, m);
        if (v->ran) vlk_barrier(v, VLK_NEXT);
        v->CmdCopyBuffer(s->command, v->own.staging_buffer, b->buffer, 1, &c);
        s->used += m; p += m; to += m; n -= m;
    }
    return 0;
}
static int vlk_cells(W5Vk *v, uint64_t cells, uint64_t which, uint32_t groups, char *err, size_t errlen) {
    struct { uint64_t cells, which; uint32_t first; } a = {cells, which, 0};
    if (vlk_begin(v, err, errlen)) return -1;
    void *c = v->slot[v->now].command;
    vlk_barrier(v, VLK_NEXT);
    v->CmdBindPipeline(c, 1, v->kernel);
    for (uint32_t m; a.first < groups; a.first += m) {     /* so many groups at once every device can do */
        m = groups - a.first < 65535 ? groups - a.first : 65535;
        v->CmdPushConstants(c, v->layout, VLK_COMPUTE, 0, 20, &a);
        v->CmdDispatch(c, m, 1, 1);
    }
    v->ran = 1;
    return vlk_send(v, err, errlen);
}
static int vlk_wait(W5Vk *v, char *err, size_t errlen) {
    int rc = 0, some = 0;
    for (int k = 0; k < VLK_SLOTS; k++) some |= v->slot[k].open || v->slot[k].sent;
    if (!some) return 0;
    if (!v->lost) {                                        /* the last barrier: whatever the caller does next with the values sees them */
        rc = vlk_begin(v, err, errlen);
        if (!rc) { vlk_barrier(v, VLK_ALL, VLK_ANY_READ | VLK_ANY_WRITE); rc = vlk_send(v, err, errlen); }
    }
    for (int k = 0; k < VLK_SLOTS; k++) { v->slot[k].open = 0; if (vlk_done(v, &v->slot[k], rc ? NULL : err, rc ? 0 : errlen)) rc = -1; }
    return rc;
}

static int vlk_make(W5Vk *v, char *err, size_t errlen) {
    void *d = v->own.device, *command[VLK_SLOTS] = {NULL};
    const VlkPoolInfo pool = {39, NULL, 2, v->own.family};               /* RESET_COMMAND_BUFFER */
    int e = v->CreateCommandPool(d, &pool, NULL, &v->pool);
    if (e) { v->pool = 0; return vlk_fail(v, "no commands can be made", e, err, errlen); }
    const VlkCommandInfo commands = {40, NULL, v->pool, 0, VLK_SLOTS};
    if ((e = v->AllocateCommandBuffers(d, &commands, command))) return vlk_fail(v, "no commands can be made", e, err, errlen);
    for (int k = 0; k < VLK_SLOTS; k++) {
        const VlkFenceInfo fence = {8, NULL, 0};
        v->slot[k].command = command[k];
        if ((e = v->CreateFence(d, &fence, NULL, &v->slot[k].fence))) { v->slot[k].fence = 0; return vlk_fail(v, "no fence can be made", e, err, errlen); }
    }
    const VlkPush push = {VLK_COMPUTE, 0, 20};
    const VlkLayoutInfo layout = {30, NULL, 0, 0, NULL, 1, &push};
    if ((e = v->CreatePipelineLayout(d, &layout, NULL, &v->layout))) { v->layout = 0; return vlk_fail(v, "the kernel cannot be loaded", e, err, errlen); }
    const VlkCodeInfo code = {16, NULL, 0, sizeof cells_spv, cells_spv};
    if ((e = v->CreateShaderModule(d, &code, NULL, &v->code))) { v->code = 0; return vlk_fail(v, "the kernel cannot be loaded", e, err, errlen); }
    const VlkKernelInfo kernel = {29, NULL, 0, {18, NULL, 0, VLK_COMPUTE, v->code, "main", NULL}, v->layout, 0, -1};
    if ((e = v->CreateComputePipelines(d, 0, 1, &kernel, NULL, &v->kernel))) { v->kernel = 0; return vlk_fail(v, "the kernel cannot be made for this device", e, err, errlen); }
    v->DestroyShaderModule(d, v->code, NULL); v->code = 0;
    return 0;
}
void w5vk_close(W5Vk *v) {
    if (!v) return;
    void *d = v->own.device;
    if (v->kernel) v->DestroyPipeline(d, v->kernel, NULL);
    if (v->code) v->DestroyShaderModule(d, v->code, NULL);
    if (v->layout) v->DestroyPipelineLayout(d, v->layout, NULL);
    for (int k = 0; k < VLK_SLOTS; k++) if (v->slot[k].fence) v->DestroyFence(d, v->slot[k].fence, NULL);
    if (v->pool) v->DestroyCommandPool(d, v->pool, NULL);  /* and the commands in it */
    pthread_mutex_destroy(&v->lock);
    free(v);
}
W5Vk *w5vk_open(const W5Vulkan *own, char *err, size_t errlen) {
    const char *may = getenv("VCOL_UNTESTED");
    typedef void (VLK_CALL *Any)(void);
    Any (VLK_CALL *get)(void *, const char *);
    if (err && errlen) err[0] = 0;
    if (!may || !strstr(may, "vulkan")) { vlk_say("reading onto a Vulkan device has not been tested on a real AMD card yet; VCOL_UNTESTED=vulkan uses it all the same", err, errlen); return NULL; }
    if (!own || !own->get || !own->device || !own->queue || !own->staging || !own->staging_buffer || !own->lock != !own->unlock) { vlk_say("a Vulkan device, its queue, vkGetDeviceProcAddr and staging memory are needed", err, errlen); return NULL; }
    if (own->staging_size < W5VK_STAGING_LEAST) { vlk_say("the staging memory is too small", err, errlen); return NULL; }
    W5Vk *v = (W5Vk *)calloc(1, sizeof *v);
    if (!v) { vlk_say("out of memory", err, errlen); return NULL; }
    pthread_mutex_init(&v->lock, NULL);
    v->own = *own; v->half = own->staging_size / VLK_SLOTS / 256 * 256;
    memcpy(&get, &own->get, sizeof get);
    int all = 1;
#define VLK_GET(result, name, args) do { const Any fn = get(own->device, "vk" #name); if (fn) memcpy(&v->name, &fn, sizeof fn); else all = 0; } while (0);
    VLK_CALLS(VLK_GET)
#undef VLK_GET
    if (!all) { pthread_mutex_destroy(&v->lock); free(v); vlk_say("the Vulkan device does not have the functions that are needed", err, errlen); return NULL; }
    if (vlk_make(v, err, errlen)) { w5vk_close(v); return NULL; }
    return v;
}
