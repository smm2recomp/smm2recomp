// Dear ImGui's Vulkan backend on our device (start screen and in-game menu; both draw inside the window image's
// dynamic rendering begun by vk_frame_begin).
#include <stdlib.h>
#include <string.h>

#include "imgui.h"
#include "imgui_impl_vulkan.h"

extern "C" {
#include "vk.h"
}

// Per ImGui context (the start screen and the in-game menu each have one, and the start screen comes back after an
// in-place reboot while the menu's context lives on): the backend keeps its data in the current context.
extern "C" bool vk_imgui_backend_init(void) {
    if (ImGui::GetIO().BackendRendererUserData) return true;
    ImGui_ImplVulkan_InitInfo ii = {};
    ii.ApiVersion = VK_API_VERSION_1_3;
    ii.Instance = g_vk.inst;
    ii.PhysicalDevice = g_vk.phys;
    ii.Device = g_vk.dev;
    ii.QueueFamily = g_vk.qfam;
    ii.Queue = g_vk.queue;
    ii.DescriptorPoolSize = 64;
    ii.MinImageCount = 2;
    // vertex buffers rotate per draw: cover frames in flight, two draws each with frame generation (menu_redraw)
    ii.ImageCount = 2 * (g_vk.sc_count > 3 ? g_vk.sc_count : 3) + 1;
    ii.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    ii.PipelineCache = g_vk.pcache;
    ii.UseDynamicRendering = true;
    ii.PipelineRenderingCreateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR;
    ii.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
    ii.PipelineRenderingCreateInfo.pColorAttachmentFormats = &g_vk.sc_format;
    bool ok = ImGui_ImplVulkan_Init(&ii);
    if (!ok) LOG("[vk] ImGui Vulkan backend init failed\n");
    return ok;
}

extern "C" void vk_imgui_backend_shutdown(void) {
    if (!ImGui::GetIO().BackendRendererUserData) return;
    vk_present_flush();
    vk_queue_lock();
    vkDeviceWaitIdle(g_vk.dev);
    vk_queue_unlock();
    ImGui_ImplVulkan_Shutdown();
}

static VkImage g_last_image;  // (the image of the last vk_imgui_texture_rgba, for vk_imgui_texture_stream)
// A static RGBA8 image for ImGui (start screen background). Returns the ImTextureID.
extern "C" uint64_t vk_imgui_texture_rgba(const void *rgba, int w, int h) {
    VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = VK_FORMAT_R8G8B8A8_UNORM;
    ci.extent = {(uint32_t)w, (uint32_t)h, 1};
    ci.mipLevels = 1;
    ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VmaAllocationCreateInfo ai = {};
    ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    VkImage img;
    VmaAllocation mem;
    if (vmaCreateImage(g_vk.vma, &ci, &ai, &img, &mem, NULL) != VK_SUCCESS) return 0;
    VkCommandBuffer cb = vk_upload_cmd();
    vk_image_init_layout(cb, img, VK_IMAGE_ASPECT_COLOR_BIT);
    VkSpan s = vk_transient_copy(rgba, (uint64_t)w * h * 4, 16);
    VkBufferImageCopy rg = {};
    rg.bufferOffset = s.off;
    rg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    rg.imageExtent = {(uint32_t)w, (uint32_t)h, 1};
    vkCmdCopyBufferToImage(cb, s.buf, img, VK_IMAGE_LAYOUT_GENERAL, 1, &rg);
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = img;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = VK_FORMAT_R8G8B8A8_UNORM;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageView view;
    if (vkCreateImageView(g_vk.dev, &vi, NULL, &view) != VK_SUCCESS) return 0;
    g_last_image = img;
    return (uint64_t)ImGui_ImplVulkan_AddTexture(vk_default_sampler(true), view, VK_IMAGE_LAYOUT_GENERAL);
}

// A streamed RGBA8 image for ImGui (a game's host-drawn screen, runtime/ui/menu.mm game_overlay_draw): made on the
// first call, its pixels replaced on later ones (on the upload command buffer, which runs before the frame's work
// after a full barrier). One such image, kept at the largest size asked for (SMM2's 100 Mario ending fills a Wide
// view's screen, its other screens are 1280 x 720): a smaller image goes into its top-left corner, *u / *v the share
// of the texture it covers. A larger one makes it again (the old image is left: a few times a session at most, its
// sizes only ever grow). Returns the ImTextureID.
extern "C" uint64_t vk_imgui_texture_stream(const void *rgba, int w, int h, float *u, float *v) {
    static VkImage img;
    static uint64_t id;
    static int iw, ih;
    if (!id || w > iw || h > ih) {
        int nw = w > iw ? w : iw, nh = h > ih ? h : ih;
        uint8_t *px = (uint8_t *)calloc((size_t)nw * nh, 4);
        if (!px) return 0;
        for (int y = 0; y < h; y++) memcpy(px + (size_t)y * nw * 4, (const uint8_t *)rgba + (size_t)y * w * 4, (size_t)w * 4);
        id = vk_imgui_texture_rgba(px, nw, nh);
        free(px);
        img = id ? g_last_image : VK_NULL_HANDLE;
        iw = id ? nw : 0, ih = id ? nh : 0;
    } else {
        VkCommandBuffer cb = vk_upload_cmd();
        VkSpan s = vk_transient_copy(rgba, (uint64_t)w * h * 4, 16);
        VkBufferImageCopy rg = {};
        rg.bufferOffset = s.off;
        rg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        rg.imageExtent = {(uint32_t)w, (uint32_t)h, 1};
        vkCmdCopyBufferToImage(cb, s.buf, img, VK_IMAGE_LAYOUT_GENERAL, 1, &rg);
    }
    // (a smaller image: half a texel in from its edge, so the filter doesn't reach what lies past it)
    *u = !iw ? 1 : w < iw ? (w - 0.5f) / iw : 1;
    *v = !ih ? 1 : h < ih ? (h - 0.5f) / ih : 1;
    return id;
}
