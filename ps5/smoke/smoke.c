// YATMB PS5 smoke title: proves the toolchain, RADV on VideoOut, ScePad and file logging on the console.
// Shows a colour that changes with the pad: Cross/Circle/Square/Triangle pick colours, OPTIONS quits (30 s timeout).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

extern VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(VkInstance, const char *);
int sceUserServiceInitialize(void *);
int sceUserServiceGetInitialUser(int32_t *);
int scePadInit(void);
int scePadOpen(int32_t user, int32_t type, int32_t index, void *param);
int scePadReadState(int32_t handle, void *data);
int sceKernelDebugOutText(int channel, const char *text);

static FILE *g_log;
static void lg(const char *fmt, ...) {
    char b[512]; va_list a; va_start(a, fmt); vsnprintf(b, sizeof b, fmt, a); va_end(a);
    if (g_log) { fprintf(g_log, "%s\n", b); fflush(g_log); }
    strncat(b, "\n", sizeof b - strlen(b) - 1); sceKernelDebugOutText(0, b);
}
#define CK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { lg("FAIL %s = %d", #x, r_); return 1; } } while (0)

static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

int main(void) {
    mkdir("/data/yatmb-ps5", 0777);
    g_log = fopen("/data/yatmb-ps5/smoke.log", "w");
    lg("yatmb-ps5 smoke: start");

    volkInitializeCustom(vk_icdGetInstanceProcAddr);
    if (!vkCreateInstance) { lg("FAIL no RADV entry point"); return 1; }
    const char *iext[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_DISPLAY_EXTENSION_NAME};
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "yatmb-ps5-smoke", .apiVersion = VK_API_VERSION_1_3};
    VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app, .enabledExtensionCount = 2, .ppEnabledExtensionNames = iext};
    VkInstance inst; CK(vkCreateInstance(&ici, NULL, &inst));
    volkLoadInstance(inst);
    uint32_t n = 1; VkPhysicalDevice pd; CK(vkEnumeratePhysicalDevices(inst, &n, &pd) < 0 ? -1 : 0);
    VkPhysicalDeviceProperties pp; vkGetPhysicalDeviceProperties(pd, &pp);
    lg("device: %s api %u.%u.%u driver %x", pp.deviceName, VK_API_VERSION_MAJOR(pp.apiVersion), VK_API_VERSION_MINOR(pp.apiVersion), VK_API_VERSION_PATCH(pp.apiVersion), pp.driverVersion);

    // features YATMB requires (vk.h): log them so the port knows what RADV-on-PS5 gives
    uint32_t ne = 0; vkEnumerateDeviceExtensionProperties(pd, NULL, &ne, NULL);
    VkExtensionProperties *ex = calloc(ne, sizeof *ex); vkEnumerateDeviceExtensionProperties(pd, NULL, &ne, ex);
    const char *want[] = {"VK_KHR_swapchain", "VK_KHR_push_descriptor", "VK_EXT_depth_clip_control", "VK_EXT_external_memory_host",
                          "VK_EXT_mesh_shader", "VK_KHR_maintenance5", "VK_KHR_maintenance6", "VK_EXT_extended_dynamic_state3", "VK_EXT_graphics_pipeline_library"};
    for (unsigned w = 0; w < sizeof want / sizeof *want; w++) {
        int f = 0; for (uint32_t i = 0; i < ne; i++) if (!strcmp(ex[i].extensionName, want[w])) f = 1;
        lg("ext %-36s %s", want[w], f ? "yes" : "NO");
    }
    VkPhysicalDeviceFeatures pf; vkGetPhysicalDeviceFeatures(pd, &pf);
    lg("features: geometryShader=%d textureCompressionBC=%d shaderInt64=%d samplerAnisotropy=%d independentBlend=%d",
       pf.geometryShader, pf.textureCompressionBC, pf.shaderInt64, pf.samplerAnisotropy, pf.independentBlend);
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    for (uint32_t i = 0; i < mp.memoryHeapCount; i++) lg("heap %u: %llu MiB flags %x", i, (unsigned long long)(mp.memoryHeaps[i].size >> 20), mp.memoryHeaps[i].flags);

    // display surface (same sequence as Pit Stop's ps5_window.c): first display, mode closest to 1080p60
    uint32_t nd = 0, npl = 0;
    vkGetPhysicalDeviceDisplayPropertiesKHR(pd, &nd, NULL); vkGetPhysicalDeviceDisplayPlanePropertiesKHR(pd, &npl, NULL);
    lg("displays %u planes %u", nd, npl);
    if (!nd || !npl) { lg("FAIL no display"); return 1; }
    VkDisplayPropertiesKHR *dp = calloc(nd, sizeof *dp); vkGetPhysicalDeviceDisplayPropertiesKHR(pd, &nd, dp);
    uint32_t nm = 0; vkGetDisplayModePropertiesKHR(pd, dp[0].display, &nm, NULL);
    VkDisplayModePropertiesKHR *md = calloc(nm, sizeof *md); vkGetDisplayModePropertiesKHR(pd, dp[0].display, &nm, md);
    int best = 0; long bs = 1L << 60;
    for (uint32_t i = 0; i < nm; i++) {
        VkDisplayModeParametersKHR m = md[i].parameters;
        lg("mode %u: %ux%u @ %.3f", i, m.visibleRegion.width, m.visibleRegion.height, m.refreshRate / 1000.0);
        long s = labs((long)m.visibleRegion.width - 1920) + labs((long)m.visibleRegion.height - 1080) + labs((long)m.refreshRate - 60000) / 1000;
        if (s < bs) { bs = s; best = i; }
    }
    VkDisplayPlaneCapabilitiesKHR caps; vkGetDisplayPlaneCapabilitiesKHR(pd, md[best].displayMode, 0, &caps);
    VkDisplaySurfaceCreateInfoKHR dsci = {VK_STRUCTURE_TYPE_DISPLAY_SURFACE_CREATE_INFO_KHR, .displayMode = md[best].displayMode, .planeIndex = 0,
        .transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR, .globalAlpha = 1.0f,
        .alphaMode = (VkDisplayPlaneAlphaFlagBitsKHR)(caps.supportedAlpha & (0u - caps.supportedAlpha)), .imageExtent = md[best].parameters.visibleRegion};
    VkSurfaceKHR surf; CK(vkCreateDisplayPlaneSurfaceKHR(inst, &dsci, NULL, &surf));
    VkExtent2D ext = md[best].parameters.visibleRegion;

    uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, NULL);
    VkQueueFamilyProperties *qf = calloc(nq, sizeof *qf); vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, qf);
    uint32_t fam = 0; for (uint32_t i = 0; i < nq; i++) { VkBool32 ok = 0; vkGetPhysicalDeviceSurfaceSupportKHR(pd, i, surf, &ok); if ((qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && ok) { fam = i; break; } }
    float pr = 1; VkDeviceQueueCreateInfo qci = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = fam, .queueCount = 1, .pQueuePriorities = &pr};
    const char *dext[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci, .enabledExtensionCount = 1, .ppEnabledExtensionNames = dext};
    VkDevice dev; CK(vkCreateDevice(pd, &dci, NULL, &dev)); volkLoadDevice(dev);
    VkQueue q; vkGetDeviceQueue(dev, fam, 0, &q);

    uint32_t nf = 0; vkGetPhysicalDeviceSurfaceFormatsKHR(pd, surf, &nf, NULL);
    VkSurfaceFormatKHR *sf = calloc(nf, sizeof *sf); vkGetPhysicalDeviceSurfaceFormatsKHR(pd, surf, &nf, sf);
    VkSurfaceCapabilitiesKHR sc; vkGetPhysicalDeviceSurfaceCapabilitiesKHR(pd, surf, &sc);
    lg("surface %ux%u format %d, images %u..%u", ext.width, ext.height, sf[0].format, sc.minImageCount, sc.maxImageCount);
    VkSwapchainCreateInfoKHR sci = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, .surface = surf, .minImageCount = sc.minImageCount < 2 ? 2 : sc.minImageCount,
        .imageFormat = sf[0].format, .imageColorSpace = sf[0].colorSpace, .imageExtent = ext, .imageArrayLayers = 1,
        .imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, .preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
        .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, .presentMode = VK_PRESENT_MODE_FIFO_KHR, .clipped = 1};
    VkSwapchainKHR sw; CK(vkCreateSwapchainKHR(dev, &sci, NULL, &sw));
    uint32_t ni = 0; vkGetSwapchainImagesKHR(dev, sw, &ni, NULL);
    VkImage *img = calloc(ni, sizeof *img); vkGetSwapchainImagesKHR(dev, sw, &ni, img);

    VkCommandPoolCreateInfo cpi = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = fam};
    VkCommandPool cp; CK(vkCreateCommandPool(dev, &cpi, NULL, &cp));
    VkCommandBufferAllocateInfo cai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = cp, .commandBufferCount = 1};
    VkCommandBuffer cb; CK(vkAllocateCommandBuffers(dev, &cai, &cb));
    VkSemaphoreCreateInfo sei = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkSemaphore acq, done; vkCreateSemaphore(dev, &sei, NULL, &acq); vkCreateSemaphore(dev, &sei, NULL, &done);
    VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; VkFence fe; vkCreateFence(dev, &fci, NULL, &fe);

    int32_t user = -1; sceUserServiceInitialize(NULL); sceUserServiceGetInitialUser(&user);
    int pin = scePadInit(); int pad = scePadOpen(user, 0, 0, NULL);
    lg("pad: init=%d user=%d handle=%d", pin, user, pad);

    float col[3] = {0.1f, 0.3f, 0.9f}; uint32_t last = 0; int frames = 0; double t0 = now_s();
    while (now_s() - t0 < 30) {
        uint8_t ps[128] = {0}; uint32_t btn = 0;
        if (pad >= 0 && scePadReadState(pad, ps) == 0) memcpy(&btn, ps, 4);
        if (btn != last) lg("buttons %08x", btn);
        last = btn;
        if (btn & 0x4000) { col[0] = .1f; col[1] = .3f; col[2] = .9f; }   // cross: blue
        if (btn & 0x2000) { col[0] = .9f; col[1] = .1f; col[2] = .1f; }   // circle: red
        if (btn & 0x8000) { col[0] = .8f; col[1] = .2f; col[2] = .8f; }   // square: pink
        if (btn & 0x1000) { col[0] = .1f; col[1] = .8f; col[2] = .2f; }   // triangle: green (Yoshi)
        if (btn & 0x0008) break;                                         // options: quit
        uint32_t idx; if (vkAcquireNextImageKHR(dev, sw, 1000000000ull, acq, VK_NULL_HANDLE, &idx) < 0) { lg("acquire failed"); break; }
        VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        vkBeginCommandBuffer(cb, &bi);
        VkImageSubresourceRange rg = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageMemoryBarrier b1 = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img[idx], .subresourceRange = rg};
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b1);
        float pulse = 0.75f + 0.25f * (float)((frames % 120) < 60 ? (frames % 60) / 60.0 : 1 - (frames % 60) / 60.0);
        VkClearColorValue cc = {{col[0] * pulse, col[1] * pulse, col[2] * pulse, 1}};
        vkCmdClearColorImage(cb, img[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &cc, 1, &rg);
        VkImageMemoryBarrier b2 = b1; b2.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b2.dstAccessMask = 0;
        b2.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b2.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, NULL, 0, NULL, 1, &b2);
        vkEndCommandBuffer(cb);
        VkPipelineStageFlags ws = VK_PIPELINE_STAGE_TRANSFER_BIT;
        VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = 1, .pWaitSemaphores = &acq, .pWaitDstStageMask = &ws,
            .commandBufferCount = 1, .pCommandBuffers = &cb, .signalSemaphoreCount = 1, .pSignalSemaphores = &done};
        vkQueueSubmit(q, 1, &si, fe);
        VkPresentInfoKHR pi = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .waitSemaphoreCount = 1, .pWaitSemaphores = &done, .swapchainCount = 1, .pSwapchains = &sw, .pImageIndices = &idx};
        vkQueuePresentKHR(q, &pi);
        vkWaitForFences(dev, 1, &fe, 1, UINT64_MAX); vkResetFences(dev, 1, &fe);
        frames++;
    }
    double dt = now_s() - t0;
    lg("presented %d frames in %.1f s (%.1f fps)", frames, dt, frames / dt);
    vkDeviceWaitIdle(dev);
    lg("yatmb-ps5 smoke: done, all checks passed");
    if (g_log) fclose(g_log);
    return 0;
}
