#pragma once

#include "splitchild.h"
#include "splitsharedimage.h"

#include <libplacebo/renderer.h>

#include <functional>

namespace SplitScreen {

// Renders a split-screen child's frames into shared images for the parent.
// Used by the Vulkan renderer in place of its swapchain; runs on the render
// thread only.
//
// Each frame takes a buffer the parent has returned, renders into it, hands
// it to VK_QUEUE_FAMILY_EXTERNAL in VK_IMAGE_LAYOUT_GENERAL and waits for the
// GPU before publishing it, so the parent never needs this device's
// semaphores. When the parent holds every buffer the frame is dropped: the
// parent shows only the newest frame anyway.
class FrameExporter {
public:
    explicit FrameExporter(pl_vulkan vulkan, ChildLink* link);
    ~FrameExporter();

    bool initialize();

    // Renders one frame of `width` x `height` with `draw`, which receives the
    // target frame (SDR sRGB RGB). Returns false if nothing was published.
    bool exportFrame(int width, int height, const std::function<bool(pl_frame& target)>& draw);

private:
    bool recreateBuffers(int width, int height);
    void destroyBuffers();

    struct Slot {
        SharedImage image;
        bool everUsed = false;
    };

    pl_vulkan m_Vulkan;
    ChildLink* m_Link;
    VkSemaphore m_Semaphore = VK_NULL_HANDLE;
    uint64_t m_SemaphoreValue = 0;
    PFN_vkWaitSemaphores m_WaitSemaphores = nullptr;

    Slot m_Slots[kMaxBuffers];
    int m_SlotCount = 0;
    int m_Width = 0;
    int m_Height = 0;
    uint32_t m_Generation = 0;
    uint64_t m_Sequence = 0;
    uint64_t m_DroppedFrames = 0;
    bool m_Failed = false;
};

}
