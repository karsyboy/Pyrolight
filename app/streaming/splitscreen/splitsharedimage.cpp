#include "splitsharedimage.h"

#include <SDL.h>

#include <cstring>

#include <unistd.h>

namespace SplitScreen {

namespace {

constexpr VkExternalMemoryHandleTypeFlagBits kHandleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;

template <typename T>
T instanceProc(pl_vulkan vk, const char* name)
{
    return (T)vk->get_proc_addr(vk->instance, name);
}

template <typename T>
T deviceProc(pl_vulkan vk, const char* name)
{
    auto getDeviceProcAddr = instanceProc<PFN_vkGetDeviceProcAddr>(vk, "vkGetDeviceProcAddr");
    return getDeviceProcAddr ? (T)getDeviceProcAddr(vk->device, name) : nullptr;
}

void addFamily(SharedImageDesc& desc, uint32_t family)
{
    for (uint32_t i = 0; i < desc.queueFamilyCount; i++) {
        if (desc.queueFamilies[i] == family) {
            return;
        }
    }
    if (desc.queueFamilyCount < (uint32_t)kMaxQueueFamilies) {
        desc.queueFamilies[desc.queueFamilyCount++] = family;
    }
}

bool coversFamily(const SharedImageDesc& desc, uint32_t family)
{
    for (uint32_t i = 0; i < desc.queueFamilyCount; i++) {
        if (desc.queueFamilies[i] == family) {
            return true;
        }
    }
    return false;
}

}

SharedImage::~SharedImage()
{
    destroy();
}

bool SharedImage::describe(pl_vulkan vk, uint32_t width, uint32_t height, SharedImageDesc& desc)
{
    desc = SharedImageDesc();
    desc.width = width;
    desc.height = height;
    desc.format = VK_FORMAT_R8G8B8A8_UNORM;

    addFamily(desc, vk->queue_graphics.index);
    addFamily(desc, vk->queue_compute.index);
    addFamily(desc, vk->queue_transfer.index);
    desc.sharingMode = desc.queueFamilyCount > 1 ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE;

    auto getFormatProperties = instanceProc<PFN_vkGetPhysicalDeviceFormatProperties>(vk, "vkGetPhysicalDeviceFormatProperties");
    auto getImageFormatProperties2 = instanceProc<PFN_vkGetPhysicalDeviceImageFormatProperties2>(vk, "vkGetPhysicalDeviceImageFormatProperties2");
    if (!getFormatProperties || !getImageFormatProperties2) {
        return false;
    }

    VkFormatProperties formatProps = {};
    getFormatProperties(vk->phys_device, desc.format, &formatProps);
    const VkFormatFeatureFlags features = formatProps.optimalTilingFeatures;
    if (!(features & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) || !(features & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Split screen: RGBA8 is not renderable and sampleable");
        return false;
    }

    desc.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                 VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (features & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) {
        desc.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
    }

    VkPhysicalDeviceExternalImageFormatInfo externalInfo = {};
    externalInfo.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO;
    externalInfo.handleType = kHandleType;

    VkPhysicalDeviceImageFormatInfo2 formatInfo = {};
    formatInfo.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2;
    formatInfo.pNext = &externalInfo;
    formatInfo.format = desc.format;
    formatInfo.type = VK_IMAGE_TYPE_2D;
    formatInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    formatInfo.usage = desc.usage;

    VkExternalImageFormatProperties externalProps = {};
    externalProps.sType = VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES;
    VkImageFormatProperties2 imageProps = {};
    imageProps.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2;
    imageProps.pNext = &externalProps;

    if (getImageFormatProperties2(vk->phys_device, &formatInfo, &imageProps) != VK_SUCCESS) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Split screen: shared RGBA8 images are not supported");
        return false;
    }

    const VkExternalMemoryFeatureFlags memoryFeatures = externalProps.externalMemoryProperties.externalMemoryFeatures;
    if (!(memoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT) ||
            !(memoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT)) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Split screen: the GPU cannot share images between processes");
        return false;
    }

    if (width > imageProps.imageFormatProperties.maxExtent.width ||
            height > imageProps.imageFormatProperties.maxExtent.height) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Split screen: %ux%u exceeds the shared image limit", width, height);
        return false;
    }

    return true;
}

bool SharedImage::createImage(pl_vulkan vk, const SharedImageDesc& desc)
{
    auto createImage = deviceProc<PFN_vkCreateImage>(vk, "vkCreateImage");
    if (!createImage) {
        return false;
    }

    VkExternalMemoryImageCreateInfo externalInfo = {};
    externalInfo.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO;
    externalInfo.handleTypes = kHandleType;

    VkImageCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    info.pNext = &externalInfo;
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = desc.format;
    info.extent = { desc.width, desc.height, 1 };
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = desc.usage;
    info.sharingMode = desc.sharingMode;
    if (desc.sharingMode == VK_SHARING_MODE_CONCURRENT) {
        info.queueFamilyIndexCount = desc.queueFamilyCount;
        info.pQueueFamilyIndices = desc.queueFamilies;
    }
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    m_Vulkan = vk;
    VkResult err = createImage(vk->device, &info, nullptr, &m_Image);
    if (err != VK_SUCCESS) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Split screen: vkCreateImage() failed: %d", err);
        m_Image = VK_NULL_HANDLE;
        return false;
    }
    return true;
}

bool SharedImage::wrap(const SharedImageDesc& desc)
{
    pl_vulkan_wrap_params params = {};
    params.image = m_Image;
    params.width = (int)desc.width;
    params.height = (int)desc.height;
    params.format = desc.format;
    params.usage = desc.usage;
    params.debug_tag = PL_DEBUG_TAG;
    m_Tex = pl_vulkan_wrap(m_Vulkan->gpu, &params);
    if (!m_Tex) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Split screen: pl_vulkan_wrap() failed");
        return false;
    }
    return true;
}

bool SharedImage::createExportable(pl_vulkan vk, const SharedImageDesc& desc,
                                   int& fd, uint64_t& allocationSize, uint32_t& memoryTypeIndex)
{
    destroy();
    fd = -1;

    auto getRequirements = deviceProc<PFN_vkGetImageMemoryRequirements>(vk, "vkGetImageMemoryRequirements");
    auto allocateMemory = deviceProc<PFN_vkAllocateMemory>(vk, "vkAllocateMemory");
    auto bindImageMemory = deviceProc<PFN_vkBindImageMemory>(vk, "vkBindImageMemory");
    auto getMemoryFd = deviceProc<PFN_vkGetMemoryFdKHR>(vk, "vkGetMemoryFdKHR");
    auto getMemoryProperties = instanceProc<PFN_vkGetPhysicalDeviceMemoryProperties>(vk, "vkGetPhysicalDeviceMemoryProperties");
    if (!getRequirements || !allocateMemory || !bindImageMemory || !getMemoryFd || !getMemoryProperties) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Split screen: missing external memory functions");
        return false;
    }

    if (!createImage(vk, desc)) {
        return false;
    }

    VkMemoryRequirements requirements;
    getRequirements(vk->device, m_Image, &requirements);

    VkPhysicalDeviceMemoryProperties memoryProps;
    getMemoryProperties(vk->phys_device, &memoryProps);
    memoryTypeIndex = UINT32_MAX;
    for (uint32_t i = 0; i < memoryProps.memoryTypeCount; i++) {
        if ((requirements.memoryTypeBits & (1u << i)) &&
                (memoryProps.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
            memoryTypeIndex = i;
            break;
        }
    }
    if (memoryTypeIndex == UINT32_MAX) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Split screen: no device-local memory for shared images");
        destroy();
        return false;
    }

    VkMemoryDedicatedAllocateInfo dedicated = {};
    dedicated.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
    dedicated.image = m_Image;

    VkExportMemoryAllocateInfo exportInfo = {};
    exportInfo.sType = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO;
    exportInfo.pNext = &dedicated;
    exportInfo.handleTypes = kHandleType;

    VkMemoryAllocateInfo allocInfo = {};
    allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocInfo.pNext = &exportInfo;
    allocInfo.allocationSize = requirements.size;
    allocInfo.memoryTypeIndex = memoryTypeIndex;

    VkResult err = allocateMemory(vk->device, &allocInfo, nullptr, &m_Memory);
    if (err != VK_SUCCESS) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Split screen: vkAllocateMemory() failed: %d", err);
        m_Memory = VK_NULL_HANDLE;
        destroy();
        return false;
    }

    err = bindImageMemory(vk->device, m_Image, m_Memory, 0);
    if (err != VK_SUCCESS) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Split screen: vkBindImageMemory() failed: %d", err);
        destroy();
        return false;
    }

    VkMemoryGetFdInfoKHR fdInfo = {};
    fdInfo.sType = VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR;
    fdInfo.memory = m_Memory;
    fdInfo.handleType = kHandleType;
    err = getMemoryFd(vk->device, &fdInfo, &fd);
    if (err != VK_SUCCESS || fd < 0) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Split screen: vkGetMemoryFdKHR() failed: %d", err);
        fd = -1;
        destroy();
        return false;
    }

    if (!wrap(desc)) {
        close(fd);
        fd = -1;
        destroy();
        return false;
    }

    allocationSize = requirements.size;
    return true;
}

bool SharedImage::import(pl_vulkan vk, const SharedImageDesc& desc,
                         int fd, uint64_t allocationSize, uint32_t memoryTypeIndex,
                         bool& fdConsumed)
{
    destroy();
    fdConsumed = false;

    // The image must be usable by every queue family this device renders with
    if (!coversFamily(desc, vk->queue_graphics.index) ||
            !coversFamily(desc, vk->queue_compute.index) ||
            !coversFamily(desc, vk->queue_transfer.index) ||
            (desc.sharingMode == VK_SHARING_MODE_EXCLUSIVE && desc.queueFamilyCount != 1)) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Split screen: shared image queue families do not match");
        return false;
    }

    auto getRequirements = deviceProc<PFN_vkGetImageMemoryRequirements>(vk, "vkGetImageMemoryRequirements");
    auto allocateMemory = deviceProc<PFN_vkAllocateMemory>(vk, "vkAllocateMemory");
    auto bindImageMemory = deviceProc<PFN_vkBindImageMemory>(vk, "vkBindImageMemory");
    if (!getRequirements || !allocateMemory || !bindImageMemory) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Split screen: missing external memory functions");
        return false;
    }

    if (!createImage(vk, desc)) {
        return false;
    }

    VkMemoryRequirements requirements;
    getRequirements(vk->device, m_Image, &requirements);
    if (!(requirements.memoryTypeBits & (1u << memoryTypeIndex)) || requirements.size > allocationSize) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "Split screen: shared image memory is incompatible (type %u, %llu > %llu bytes)",
                     memoryTypeIndex, (unsigned long long)requirements.size, (unsigned long long)allocationSize);
        destroy();
        return false;
    }

    VkMemoryDedicatedAllocateInfo dedicated = {};
    dedicated.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
    dedicated.image = m_Image;

    VkImportMemoryFdInfoKHR importInfo = {};
    importInfo.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR;
    importInfo.pNext = &dedicated;
    importInfo.handleType = kHandleType;
    importInfo.fd = fd;

    VkMemoryAllocateInfo allocInfo = {};
    allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocInfo.pNext = &importInfo;
    allocInfo.allocationSize = allocationSize;
    allocInfo.memoryTypeIndex = memoryTypeIndex;

    VkResult err = allocateMemory(vk->device, &allocInfo, nullptr, &m_Memory);
    if (err != VK_SUCCESS) {
        // The descriptor stays with the caller on failure
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Split screen: importing shared memory failed: %d", err);
        m_Memory = VK_NULL_HANDLE;
        destroy();
        return false;
    }
    // The implementation owns `fd` from here on
    fdConsumed = true;

    err = bindImageMemory(vk->device, m_Image, m_Memory, 0);
    if (err != VK_SUCCESS) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Split screen: vkBindImageMemory() failed: %d", err);
        destroy();
        return false;
    }

    if (!wrap(desc)) {
        destroy();
        return false;
    }
    return true;
}

void SharedImage::destroy()
{
    if (!m_Vulkan) {
        return;
    }

    if (m_Tex) {
        pl_tex_destroy(m_Vulkan->gpu, &m_Tex);
    }

    auto destroyImage = deviceProc<PFN_vkDestroyImage>(m_Vulkan, "vkDestroyImage");
    auto freeMemory = deviceProc<PFN_vkFreeMemory>(m_Vulkan, "vkFreeMemory");
    if (m_Image != VK_NULL_HANDLE && destroyImage) {
        destroyImage(m_Vulkan->device, m_Image, nullptr);
    }
    if (m_Memory != VK_NULL_HANDLE && freeMemory) {
        freeMemory(m_Vulkan->device, m_Memory, nullptr);
    }
    m_Image = VK_NULL_HANDLE;
    m_Memory = VK_NULL_HANDLE;
    m_Vulkan = nullptr;
}

bool getDeviceUuid(PFN_vkGetInstanceProcAddr getProcAddr, VkInstance instance,
                   VkPhysicalDevice device, uint8_t uuid[VK_UUID_SIZE])
{
    auto getProperties2 = (PFN_vkGetPhysicalDeviceProperties2)getProcAddr(instance, "vkGetPhysicalDeviceProperties2");
    if (!getProperties2) {
        return false;
    }

    VkPhysicalDeviceIDProperties idProps = {};
    idProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES;
    VkPhysicalDeviceProperties2 props = {};
    props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    props.pNext = &idProps;
    getProperties2(device, &props);
    memcpy(uuid, idProps.deviceUUID, VK_UUID_SIZE);
    return true;
}

}
