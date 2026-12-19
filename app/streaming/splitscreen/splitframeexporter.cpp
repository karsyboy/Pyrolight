#include "splitframeexporter.h"

#include <SDL.h>

#include <unistd.h>

namespace SplitScreen {

namespace {

// Long enough for a frame under heavy GPU load, short enough not to wedge the
// render thread if the device is lost.
constexpr uint64_t kGpuWaitTimeoutNs = 500ull * 1000 * 1000;

}

FrameExporter::FrameExporter(pl_vulkan vulkan, ChildLink* link) :
    m_Vulkan(vulkan),
    m_Link(link)
{
}

FrameExporter::~FrameExporter()
{
    destroyBuffers();
    if (m_Semaphore != VK_NULL_HANDLE) {
        pl_vulkan_sem_destroy(m_Vulkan->gpu, &m_Semaphore);
    }
}

bool FrameExporter::initialize()
{
    pl_vulkan_sem_params semParams = {};
    semParams.type = VK_SEMAPHORE_TYPE_TIMELINE;
    semParams.initial_value = 0;
    semParams.debug_tag = PL_DEBUG_TAG;
    m_Semaphore = pl_vulkan_sem_create(m_Vulkan->gpu, &semParams);
    if (m_Semaphore == VK_NULL_HANDLE) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Split screen: pl_vulkan_sem_create() failed");
        return false;
    }

    auto getDeviceProcAddr = (PFN_vkGetDeviceProcAddr)m_Vulkan->get_proc_addr(m_Vulkan->instance, "vkGetDeviceProcAddr");
    m_WaitSemaphores = getDeviceProcAddr ? (PFN_vkWaitSemaphores)getDeviceProcAddr(m_Vulkan->device, "vkWaitSemaphores") : nullptr;
    if (m_WaitSemaphores == nullptr && getDeviceProcAddr) {
        m_WaitSemaphores = (PFN_vkWaitSemaphores)getDeviceProcAddr(m_Vulkan->device, "vkWaitSemaphoresKHR");
    }
    if (m_WaitSemaphores == nullptr) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Split screen: vkWaitSemaphores is unavailable");
        return false;
    }
    return true;
}

void FrameExporter::destroyBuffers()
{
    if (m_SlotCount == 0) {
        return;
    }

    // The parent keeps its own imports of the memory alive; ours just need
    // the GPU to be done with them.
    pl_gpu_finish(m_Vulkan->gpu);
    for (int i = 0; i < m_SlotCount; i++) {
        m_Slots[i].image.destroy();
        m_Slots[i].everUsed = false;
    }
    m_SlotCount = 0;
}

bool FrameExporter::recreateBuffers(int width, int height)
{
    destroyBuffers();

    SharedImageDesc desc;
    if (!SharedImage::describe(m_Vulkan, (uint32_t)width, (uint32_t)height, desc)) {
        return false;
    }

    BuffersMsg msg = {};
    msg.count = kMaxBuffers;
    msg.width = desc.width;
    msg.height = desc.height;
    msg.format = desc.format;
    msg.usage = desc.usage;
    msg.sharingMode = desc.sharingMode;
    msg.queueFamilyCount = desc.queueFamilyCount;
    for (uint32_t i = 0; i < desc.queueFamilyCount; i++) {
        msg.queueFamilies[i] = desc.queueFamilies[i];
    }

    int fds[kMaxBuffers];
    int created = 0;
    for (; created < kMaxBuffers; created++) {
        if (!m_Slots[created].image.createExportable(m_Vulkan, desc, fds[created],
                                                      msg.allocationSize[created],
                                                      msg.memoryTypeIndex[created])) {
            break;
        }
    }

    bool ok = created == kMaxBuffers;
    if (ok) {
        m_SlotCount = created;
        m_Generation = m_Link->beginGeneration(created);
        msg.generation = m_Generation;
        ok = m_Link->sendBuffers(msg, fds, created);
        if (!ok) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Split screen: sending shared buffers failed");
        }
    }

    // The parent received duplicates of these
    for (int i = 0; i < created; i++) {
        close(fds[i]);
    }

    if (!ok) {
        m_SlotCount = created;
        destroyBuffers();
        return false;
    }

    m_Width = width;
    m_Height = height;
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "Split screen: sharing %d %dx%d frame buffers (generation %u)",
                m_SlotCount, width, height, m_Generation);
    return true;
}

bool FrameExporter::exportFrame(int width, int height, const std::function<bool(pl_frame& target)>& draw)
{
    if (m_Failed || width <= 0 || height <= 0) {
        return false;
    }

    if (m_SlotCount == 0 || width != m_Width || height != m_Height) {
        if (!recreateBuffers(width, height)) {
            // Don't retry every frame; the parent shows this side as failed
            m_Failed = true;
            m_Link->sendStatus(ChildState::Failed,
                               QStringLiteral("Unable to share video with the split-screen window"));
            return false;
        }
    }

    const int index = m_Link->acquireBuffer(m_Generation);
    if (index < 0) {
        if ((++m_DroppedFrames % 120) == 1) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "Split screen: no free frame buffer; dropped %llu frames",
                        (unsigned long long)m_DroppedFrames);
        }
        return false;
    }

    Slot& slot = m_Slots[index];
    pl_gpu gpu = m_Vulkan->gpu;

    // Take the image back from the parent. Its old contents are not needed.
    pl_vulkan_release_params releaseParams = {};
    releaseParams.tex = slot.image.tex();
    releaseParams.layout = slot.everUsed ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED;
    releaseParams.qf = slot.everUsed ? VK_QUEUE_FAMILY_EXTERNAL : VK_QUEUE_FAMILY_IGNORED;
    pl_vulkan_release_ex(gpu, &releaseParams);

    pl_frame target = {};
    target.num_planes = 1;
    target.planes[0].texture = slot.image.tex();
    target.planes[0].components = 3;
    target.planes[0].component_mapping[0] = PL_CHANNEL_R;
    target.planes[0].component_mapping[1] = PL_CHANNEL_G;
    target.planes[0].component_mapping[2] = PL_CHANNEL_B;
    target.repr = pl_color_repr_rgb;
    target.color = pl_color_space_srgb;
    target.crop = { 0, 0, (float)width, (float)height };

    const bool rendered = draw(target);

    pl_vulkan_hold_params holdParams = {};
    holdParams.tex = slot.image.tex();
    holdParams.layout = VK_IMAGE_LAYOUT_GENERAL;
    holdParams.qf = VK_QUEUE_FAMILY_EXTERNAL;
    holdParams.semaphore = { m_Semaphore, ++m_SemaphoreValue };
    if (!pl_vulkan_hold_ex(gpu, &holdParams)) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Split screen: pl_vulkan_hold_ex() failed");
        m_SemaphoreValue--;
        // The image's state is unknown; start over with new buffers next frame
        destroyBuffers();
        return false;
    }
    slot.everUsed = true;
    pl_gpu_flush(gpu);

    VkSemaphoreWaitInfo waitInfo = {};
    waitInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;
    waitInfo.semaphoreCount = 1;
    waitInfo.pSemaphores = &m_Semaphore;
    waitInfo.pValues = &m_SemaphoreValue;
    VkResult err = m_WaitSemaphores(m_Vulkan->device, &waitInfo, kGpuWaitTimeoutNs);
    if (err != VK_SUCCESS || !rendered) {
        if (err != VK_SUCCESS) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Split screen: waiting for the frame failed: %d", err);
        }
        m_Link->returnBuffer(m_Generation, index);
        return false;
    }

    if (!m_Link->sendFrame(m_Generation, index, ++m_Sequence)) {
        m_Link->returnBuffer(m_Generation, index);
        return false;
    }
    return true;
}

}
