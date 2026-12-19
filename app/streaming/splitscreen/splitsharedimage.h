#pragma once

#include "splitprotocol.h"

#include <libplacebo/vulkan.h>

namespace SplitScreen {

// Device extension both processes enable to share frame images.
constexpr const char* kSharedImageExtension = VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME;

// The creation parameters of a shared frame image. The importer creates its
// image with exactly these parameters over the exporter's memory.
struct SharedImageDesc {
    uint32_t width = 0;
    uint32_t height = 0;
    VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
    VkImageUsageFlags usage = 0;
    VkSharingMode sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    uint32_t queueFamilyCount = 0;
    uint32_t queueFamilies[kMaxQueueFamilies] = {};
};

// An RGBA8 image in opaque-fd external memory with a dedicated allocation,
// wrapped as a libplacebo texture. Opaque fds are valid only between devices
// with the same device and driver UUID, which split screen guarantees by
// running both processes on the parent's physical device.
//
// A wrapped image starts out held by the user (see pl_vulkan_wrap): callers
// pass it between processes with pl_vulkan_release_ex/pl_vulkan_hold_ex using
// VK_QUEUE_FAMILY_EXTERNAL and VK_IMAGE_LAYOUT_GENERAL.
class SharedImage {
public:
    SharedImage() = default;
    ~SharedImage();
    SharedImage(const SharedImage&) = delete;
    SharedImage& operator=(const SharedImage&) = delete;

    // Parameters for a renderable image every queue family of `vk` can use,
    // or false if the device cannot export such an image.
    static bool describe(pl_vulkan vk, uint32_t width, uint32_t height, SharedImageDesc& desc);

    // Creates an exportable image. On success `fd` is a new descriptor owned
    // by the caller.
    bool createExportable(pl_vulkan vk, const SharedImageDesc& desc,
                          int& fd, uint64_t& allocationSize, uint32_t& memoryTypeIndex);

    // Creates an image over exported memory. `fdConsumed` says whether the
    // Vulkan implementation took ownership of `fd` (always on success); the
    // caller closes it otherwise.
    bool import(pl_vulkan vk, const SharedImageDesc& desc,
                int fd, uint64_t allocationSize, uint32_t memoryTypeIndex,
                bool& fdConsumed);

    // The GPU must have finished all work using this image.
    void destroy();

    pl_tex tex() const { return m_Tex; }

private:
    bool createImage(pl_vulkan vk, const SharedImageDesc& desc);
    bool wrap(const SharedImageDesc& desc);

    pl_vulkan m_Vulkan = nullptr;
    VkImage m_Image = VK_NULL_HANDLE;
    VkDeviceMemory m_Memory = VK_NULL_HANDLE;
    pl_tex m_Tex = nullptr;
};

// The 16-byte VkPhysicalDeviceIDProperties::deviceUUID of a physical device.
bool getDeviceUuid(PFN_vkGetInstanceProcAddr getProcAddr, VkInstance instance,
                   VkPhysicalDevice device, uint8_t uuid[VK_UUID_SIZE]);

}
