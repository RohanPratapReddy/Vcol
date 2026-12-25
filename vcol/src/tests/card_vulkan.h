/* card_vulkan.h: a real Vulkan device for tests/card.c: the program that owns the device, its queue and all its memory. Needs vulkan.h of the SDK; the loader is opened when it runs */
#ifndef VCOL_TESTS_CARD_VULKAN_H
#define VCOL_TESTS_CARD_VULKAN_H
/* what the library has written down of vulkan.h is the same */
#define TV_SIZE(a, b) _Static_assert(sizeof(a) == sizeof(b), #b)
#define TV_AT(a, x, b, y) _Static_assert(offsetof(a, x) == offsetof(b, y) && sizeof(((a *)0)->x) == sizeof(((b *)0)->y), #b "." #y)
TV_SIZE(VlkPoolInfo, VkCommandPoolCreateInfo); TV_AT(VlkPoolInfo, family, VkCommandPoolCreateInfo, queueFamilyIndex); TV_AT(VlkPoolInfo, flags, VkCommandPoolCreateInfo, flags);
TV_SIZE(VlkCommandInfo, VkCommandBufferAllocateInfo); TV_AT(VlkCommandInfo, pool, VkCommandBufferAllocateInfo, commandPool); TV_AT(VlkCommandInfo, level, VkCommandBufferAllocateInfo, level); TV_AT(VlkCommandInfo, count, VkCommandBufferAllocateInfo, commandBufferCount);
TV_SIZE(VlkBeginInfo, VkCommandBufferBeginInfo); TV_AT(VlkBeginInfo, flags, VkCommandBufferBeginInfo, flags); TV_AT(VlkBeginInfo, from, VkCommandBufferBeginInfo, pInheritanceInfo);
TV_SIZE(VlkFenceInfo, VkFenceCreateInfo); TV_AT(VlkFenceInfo, flags, VkFenceCreateInfo, flags);
TV_SIZE(VlkSubmitInfo, VkSubmitInfo); TV_AT(VlkSubmitInfo, nwait, VkSubmitInfo, waitSemaphoreCount); TV_AT(VlkSubmitInfo, wait, VkSubmitInfo, pWaitSemaphores); TV_AT(VlkSubmitInfo, stages, VkSubmitInfo, pWaitDstStageMask);
TV_AT(VlkSubmitInfo, ncommand, VkSubmitInfo, commandBufferCount); TV_AT(VlkSubmitInfo, command, VkSubmitInfo, pCommandBuffers); TV_AT(VlkSubmitInfo, nsignal, VkSubmitInfo, signalSemaphoreCount); TV_AT(VlkSubmitInfo, signal, VkSubmitInfo, pSignalSemaphores);
TV_SIZE(VlkBarrier, VkMemoryBarrier); TV_AT(VlkBarrier, from, VkMemoryBarrier, srcAccessMask); TV_AT(VlkBarrier, to, VkMemoryBarrier, dstAccessMask);
TV_SIZE(VlkCopy, VkBufferCopy); TV_AT(VlkCopy, from, VkBufferCopy, srcOffset); TV_AT(VlkCopy, to, VkBufferCopy, dstOffset); TV_AT(VlkCopy, size, VkBufferCopy, size);
TV_SIZE(VlkPush, VkPushConstantRange); TV_AT(VlkPush, stages, VkPushConstantRange, stageFlags); TV_AT(VlkPush, offset, VkPushConstantRange, offset); TV_AT(VlkPush, size, VkPushConstantRange, size);
TV_SIZE(VlkLayoutInfo, VkPipelineLayoutCreateInfo); TV_AT(VlkLayoutInfo, nsets, VkPipelineLayoutCreateInfo, setLayoutCount); TV_AT(VlkLayoutInfo, sets, VkPipelineLayoutCreateInfo, pSetLayouts); TV_AT(VlkLayoutInfo, npush, VkPipelineLayoutCreateInfo, pushConstantRangeCount); TV_AT(VlkLayoutInfo, push, VkPipelineLayoutCreateInfo, pPushConstantRanges);
TV_SIZE(VlkCodeInfo, VkShaderModuleCreateInfo); TV_AT(VlkCodeInfo, size, VkShaderModuleCreateInfo, codeSize); TV_AT(VlkCodeInfo, code, VkShaderModuleCreateInfo, pCode);
TV_SIZE(VlkStageInfo, VkPipelineShaderStageCreateInfo); TV_AT(VlkStageInfo, stage, VkPipelineShaderStageCreateInfo, stage); TV_AT(VlkStageInfo, code, VkPipelineShaderStageCreateInfo, module); TV_AT(VlkStageInfo, name, VkPipelineShaderStageCreateInfo, pName); TV_AT(VlkStageInfo, constants, VkPipelineShaderStageCreateInfo, pSpecializationInfo);
TV_SIZE(VlkKernelInfo, VkComputePipelineCreateInfo); TV_AT(VlkKernelInfo, stage, VkComputePipelineCreateInfo, stage); TV_AT(VlkKernelInfo, layout, VkComputePipelineCreateInfo, layout); TV_AT(VlkKernelInfo, base, VkComputePipelineCreateInfo, basePipelineHandle); TV_AT(VlkKernelInfo, index, VkComputePipelineCreateInfo, basePipelineIndex);
_Static_assert(VK_STRUCTURE_TYPE_SUBMIT_INFO == 4 && VK_STRUCTURE_TYPE_FENCE_CREATE_INFO == 8 && VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO == 16 && VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO == 18
    && VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO == 29 && VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO == 30 && VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO == 39 && VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO == 40
    && VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO == 42 && VK_STRUCTURE_TYPE_MEMORY_BARRIER == 46, "types");
_Static_assert(VLK_LOST == (int)VK_ERROR_DEVICE_LOST && VLK_COMPUTE == (int)VK_SHADER_STAGE_COMPUTE_BIT && VLK_COPY_STAGE == (int)VK_PIPELINE_STAGE_TRANSFER_BIT && VLK_SHADER == (int)VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT && VLK_ALL == (int)VK_PIPELINE_STAGE_ALL_COMMANDS_BIT
    && VLK_READ == (int)VK_ACCESS_SHADER_READ_BIT && VLK_WRITE == (int)VK_ACCESS_SHADER_WRITE_BIT && VLK_COPY_READ == (int)VK_ACCESS_TRANSFER_READ_BIT && VLK_COPY_WRITE == (int)VK_ACCESS_TRANSFER_WRITE_BIT && VLK_ANY_READ == (int)VK_ACCESS_MEMORY_READ_BIT
    && VLK_ANY_WRITE == (int)VK_ACCESS_MEMORY_WRITE_BIT && VK_PIPELINE_BIND_POINT_COMPUTE == 1 && VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT == 2 && VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT == 1, "bits");

#define TV_CALLS(F) F(vkEnumeratePhysicalDevices) F(vkGetPhysicalDeviceProperties) F(vkGetPhysicalDeviceFeatures2) F(vkGetPhysicalDeviceMemoryProperties) F(vkGetPhysicalDeviceQueueFamilyProperties) F(vkCreateDevice) F(vkDestroyDevice) F(vkGetDeviceProcAddr) \
    F(vkGetDeviceQueue) F(vkCreateBuffer) F(vkDestroyBuffer) F(vkGetBufferMemoryRequirements) F(vkAllocateMemory) F(vkFreeMemory) F(vkBindBufferMemory) F(vkMapMemory) F(vkGetBufferDeviceAddress) F(vkCreateCommandPool) F(vkDestroyCommandPool) \
    F(vkAllocateCommandBuffers) F(vkBeginCommandBuffer) F(vkEndCommandBuffer) F(vkCmdCopyBuffer) F(vkQueueSubmit) F(vkQueueWaitIdle)
#define TV_F(n) static PFN_##n t_##n;
TV_CALLS(TV_F)
#undef TV_F
#define TV_MUST(x) do { const int r_ = (int)(x); if (r_) { printf("card_vulkan.h line %d: result %d\n", __LINE__, r_); exit(2); } } while (0)
typedef struct { VkBuffer b; VkDeviceMemory m; uint64_t at, n; uint8_t *p; } TvBlock;
enum { TV_BLOCKS = 16, TV_STAGE = 4 << 20 };
static TvBlock tv_blocks[TV_BLOCKS], tv_stage, tv_shuttle;
static VkInstance tv_in; static VkDevice tv_dev; static VkQueue tv_queue; static VkCommandPool tv_pool; static VkCommandBuffer tv_cmd; static VkPhysicalDeviceMemoryProperties tv_mem;
static char tv_name[300]; static int tv_complaints;
static VKAPI_ATTR VkBool32 VKAPI_CALL tv_complain(VkDebugUtilsMessageSeverityFlagBitsEXT how, VkDebugUtilsMessageTypeFlagsEXT what, const VkDebugUtilsMessengerCallbackDataEXT *d, void *user) {
    (void)how; (void)what; (void)user;
    if (tv_complaints++ < 5) printf("validation layer: %.900s\n", d->pMessage);
    return 0;
}
static TvBlock tv_buffer(uint64_t n, int host) {
    TvBlock o = {0}; VkMemoryRequirements q;
    const VkBufferCreateInfo i = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = host == 1 ? VK_BUFFER_USAGE_TRANSFER_SRC_BIT : host ? VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT
        : VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT};      /* the source is for the test, which reads it back */
    TV_MUST(t_vkCreateBuffer(tv_dev, &i, NULL, &o.b));
    t_vkGetBufferMemoryRequirements(tv_dev, o.b, &q);
    const uint32_t want = host ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | (host == 2 ? VK_MEMORY_PROPERTY_HOST_CACHED_BIT : 0) : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    uint32_t t = 0;
    while (t < tv_mem.memoryTypeCount && !((q.memoryTypeBits >> t & 1) && (tv_mem.memoryTypes[t].propertyFlags & want) == want)) t++;
    TV_MUST(t == tv_mem.memoryTypeCount);
    const VkMemoryAllocateFlagsInfo f = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, .flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT};
    const VkMemoryAllocateInfo a = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = host ? NULL : &f, .allocationSize = q.size, .memoryTypeIndex = t};
    TV_MUST(t_vkAllocateMemory(tv_dev, &a, NULL, &o.m));
    TV_MUST(t_vkBindBufferMemory(tv_dev, o.b, o.m, 0));
    if (host) TV_MUST(t_vkMapMemory(tv_dev, o.m, 0, VK_WHOLE_SIZE, 0, (void **)&o.p));
    const VkBufferDeviceAddressInfo d = {.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .buffer = o.b};
    if (!host) o.at = t_vkGetBufferDeviceAddress(tv_dev, &d);
    o.n = n;
    return o;
}
static void tv_free(TvBlock *b) { t_vkDestroyBuffer(tv_dev, b->b, NULL); t_vkFreeMemory(tv_dev, b->m, NULL); memset(b, 0, sizeof *b); }
static TvBlock *tv_of(uint64_t at) { for (int k = 0; k < TV_BLOCKS; k++) if (tv_blocks[k].n && at >= tv_blocks[k].at && at < tv_blocks[k].at + tv_blocks[k].n) return &tv_blocks[k]; return NULL; }
static void tv_block(uint64_t at, W5VkBuffer *o) { const TvBlock *b = tv_of(at); if (b) { memcpy(&o->buffer, &b->b, sizeof b->b); o->address = b->at; o->size = b->n; } }
static void tv_move(uint64_t at, void *host, uint64_t n, int to_card) {
    const TvBlock *b = tv_of(at);
    for (uint64_t k = 0, m; k < n; k += m) {
        m = n - k < tv_shuttle.n ? n - k : tv_shuttle.n;
        const VkBufferCopy c = {to_card ? 0 : at - b->at + k, to_card ? at - b->at + k : 0, m};
        const VkCommandBufferBeginInfo i = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        const VkSubmitInfo s = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &tv_cmd};
        if (to_card) memcpy(tv_shuttle.p, (uint8_t *)host + k, m);
        TV_MUST(t_vkBeginCommandBuffer(tv_cmd, &i));
        t_vkCmdCopyBuffer(tv_cmd, to_card ? tv_shuttle.b : b->b, to_card ? b->b : tv_shuttle.b, 1, &c);
        TV_MUST(t_vkEndCommandBuffer(tv_cmd)); TV_MUST(t_vkQueueSubmit(tv_queue, 1, &s, VK_NULL_HANDLE)); TV_MUST(t_vkQueueWaitIdle(tv_queue));
        if (!to_card) memcpy((uint8_t *)host + k, tv_shuttle.p, m);
    }
}
static uint64_t tv_take(uint64_t n, uint64_t edge) {       /* marked bytes on both sides, and marked inside */
    int k = 0;
    while (k < TV_BLOCKS && tv_blocks[k].n) k++;
    if (k == TV_BLOCKS) abort();
    tv_blocks[k] = tv_buffer(n + 2 * edge, 0);
    uint8_t *mark = (uint8_t *)malloc(n + 2 * edge);
    if (!mark) abort();
    memset(mark, 0xA5, n + 2 * edge); tv_move(tv_blocks[k].at, mark, n + 2 * edge, 1); free(mark);
    return tv_blocks[k].at + edge;
}
static void tv_give(uint64_t at) { TvBlock *b = tv_of(at); if (!b) abort(); tv_free(b); }
static int tv_start(void) {
#ifdef _WIN32
    void *h = (void *)LoadLibraryExA("vulkan-1.dll", NULL, 0x800);
#else
    void *h = v9_dlopen("libvulkan.so.1");
#endif
    PFN_vkGetInstanceProcAddr get = NULL; PFN_vkCreateInstance make; PFN_vkCreateDebugUtilsMessengerEXT listen; PFN_vkVoidFunction f; VkDebugUtilsMessengerEXT ear;
    if (h) { NvFn g = (NvFn)v9_dlsym(h, "vkGetInstanceProcAddr"); memcpy(&get, &g, sizeof g); }
    if (!get) { puts("no Vulkan here"); return 0; }
    const char *layer = "VK_LAYER_KHRONOS_validation", *more = VK_EXT_DEBUG_UTILS_EXTENSION_NAME; const int check = getenv("VCOL_CHECK") != NULL;
    const VkValidationFeatureEnableEXT on = VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT;
    const VkValidationFeaturesEXT features = {.sType = VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT, .enabledValidationFeatureCount = 1, .pEnabledValidationFeatures = &on};
    const VkApplicationInfo a = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_2};
    const VkInstanceCreateInfo i = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pNext = check ? &features : NULL, .pApplicationInfo = &a, .enabledLayerCount = (uint32_t)check, .ppEnabledLayerNames = &layer, .enabledExtensionCount = (uint32_t)check, .ppEnabledExtensionNames = &more};
    f = get(NULL, "vkCreateInstance"); memcpy(&make, &f, sizeof f);
    const int e = (int)make(&i, NULL, &tv_in);
    if (e) { printf("no Vulkan instance: result %d\n", e); if (check) tv_complaints++; return 0; }
#define TV_F(n) f = get(tv_in, #n); memcpy(&t_##n, &f, sizeof f); if (!f) return 0;
    TV_CALLS(TV_F)
#undef TV_F
    if (check) {
        const VkDebugUtilsMessengerCreateInfoEXT d = {.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT, .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
            .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT, .pfnUserCallback = tv_complain};
        f = get(tv_in, "vkCreateDebugUtilsMessengerEXT"); memcpy(&listen, &f, sizeof f); TV_MUST(listen(tv_in, &d, NULL, &ear));
        puts("the validation layer listens");
    }
    return 1;
}
/* device number k as a program would open it -> 0: there are no more. vulkan stays NULL when it does not fit */
static int tv_on(int k) {
    VkPhysicalDevice all[8]; uint32_t n = 8, nq = 16, q = 0; VkQueueFamilyProperties fam[16]; VkPhysicalDeviceProperties p; const float one = 1; VkCommandPool pool;
    if (!k && !tv_start()) return 0;
    const int e_ = (int)t_vkEnumeratePhysicalDevices(tv_in, &n, all);
    if ((e_ && e_ != VK_INCOMPLETE) || (uint32_t)k >= n) return 0;
    t_vkGetPhysicalDeviceProperties(all[k], &p); t_vkGetPhysicalDeviceMemoryProperties(all[k], &tv_mem);
    snprintf(tv_name, sizeof tv_name, "Vulkan on %s", p.deviceName);
    VkPhysicalDeviceVulkan12Features f12 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES}; VkPhysicalDeviceVulkan11Features f11 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, .pNext = &f12};
    VkPhysicalDeviceFeatures2 f = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &f11};
    if (p.apiVersion >= VK_API_VERSION_1_2) t_vkGetPhysicalDeviceFeatures2(all[k], &f);
    if (!f12.bufferDeviceAddress || !f12.storageBuffer8BitAccess || !f12.scalarBlockLayout || !f11.storageBuffer16BitAccess || !f.features.shaderInt64 || p.limits.maxComputeWorkGroupInvocations < 256 || p.limits.maxComputeWorkGroupSize[0] < 256) {
        printf("%s: does not fit\n", tv_name); return 1; }
    const VkPhysicalDeviceVulkan12Features u12 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, .bufferDeviceAddress = 1, .storageBuffer8BitAccess = 1, .scalarBlockLayout = 1};
    const VkPhysicalDeviceVulkan11Features u11 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, .pNext = (void *)&u12, .storageBuffer16BitAccess = 1};
    const VkPhysicalDeviceFeatures2 u = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = (void *)&u11, .features = {.shaderInt64 = 1}};
    t_vkGetPhysicalDeviceQueueFamilyProperties(all[k], &nq, fam);
    while (q < nq && !(fam[q].queueFlags & VK_QUEUE_COMPUTE_BIT)) q++;
    const VkDeviceQueueCreateInfo qi = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = q, .queueCount = 1, .pQueuePriorities = &one};
    const VkDeviceCreateInfo di = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &u, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi};
    TV_MUST(t_vkCreateDevice(all[k], &di, NULL, &tv_dev)); t_vkGetDeviceQueue(tv_dev, q, 0, &tv_queue);
    const VkCommandPoolCreateInfo pi = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = q};
    TV_MUST(t_vkCreateCommandPool(tv_dev, &pi, NULL, &pool)); tv_pool = pool;
    const VkCommandBufferAllocateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .commandBufferCount = 1};
    TV_MUST(t_vkAllocateCommandBuffers(tv_dev, &ci, &tv_cmd));
    tv_stage = tv_buffer(TV_STAGE, 1); tv_shuttle = tv_buffer(16 << 20, 2);
    W5Vulkan v = {0};
    memcpy(&v.get, &t_vkGetDeviceProcAddr, sizeof v.get); v.device = tv_dev; v.queue = tv_queue; v.family = q; memcpy(&v.staging_buffer, &tv_stage.b, sizeof tv_stage.b); v.staging = tv_stage.p; v.staging_size = TV_STAGE;
    vulkan = w5vk_open(&v, e, sizeof e);
    OK(vulkan != NULL, "%s: %s", tv_name, e);
    return 1;
}
static void tv_off(void) {
    if (!tv_dev) return;
    tv_free(&tv_stage); tv_free(&tv_shuttle);
    t_vkDestroyCommandPool(tv_dev, tv_pool, NULL); t_vkDestroyDevice(tv_dev, NULL); tv_dev = NULL;      /* the layer complains here about everything that was left over */
}
#endif
