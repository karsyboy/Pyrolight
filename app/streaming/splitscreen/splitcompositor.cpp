#include "splitcompositor.h"

#include "path.h"

#include <SDL_ttf.h>
#include <SDL_vulkan.h>

#include <algorithm>
#include <cstring>

#include <fcntl.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>

namespace SplitScreen {

namespace {

void logCallback(void*, pl_log_level level, const char* msg)
{
    switch (level) {
    case PL_LOG_FATAL:
        SDL_LogCritical(SDL_LOG_CATEGORY_APPLICATION, "libplacebo: %s", msg);
        break;
    case PL_LOG_ERR:
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "libplacebo: %s", msg);
        break;
    case PL_LOG_WARN:
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "libplacebo: %s", msg);
        break;
    default:
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "libplacebo: %s", msg);
        break;
    }
}

pl_frame frameFromTexture(pl_tex tex, int width, int height)
{
    pl_frame frame = {};
    frame.num_planes = 1;
    frame.planes[0].texture = tex;
    frame.planes[0].components = 3;
    frame.planes[0].component_mapping[0] = PL_CHANNEL_R;
    frame.planes[0].component_mapping[1] = PL_CHANNEL_G;
    frame.planes[0].component_mapping[2] = PL_CHANNEL_B;
    frame.repr = pl_color_repr_rgb;
    frame.color = pl_color_space_srgb;
    frame.crop = { 0, 0, (float)width, (float)height };
    return frame;
}

pl_tex solidTexture(pl_gpu gpu, uint8_t r, uint8_t g, uint8_t b)
{
    pl_fmt format = pl_find_named_fmt(gpu, "rgba8");
    if (!format) {
        return nullptr;
    }
    const uint8_t pixel[4] = { r, g, b, 255 };
    pl_tex_params params = {};
    params.w = 1;
    params.h = 1;
    params.format = format;
    params.sampleable = true;
    params.initial_data = pixel;
    params.debug_tag = PL_DEBUG_TAG;
    return pl_tex_create(gpu, &params);
}

// How long a stopped side shows why it stopped before going black
constexpr std::chrono::seconds kStoppedMessageDuration(20);

const char* sideName(Side side)
{
    return side == Side::First ? "first" : "second";
}

}

Compositor::Compositor(Layout layout) :
    m_Layout(layout)
{
    pl_log_params logParams = pl_log_default_params;
    logParams.log_cb = logCallback;
    logParams.log_level = PL_LOG_WARN;
    m_Log = pl_log_create(PL_API_VER, &logParams);
}

Compositor::~Compositor()
{
    stop();

    for (SideState& side : m_Sides) {
        if (side.fd >= 0) {
            close(side.fd);
        }
    }

    if (m_Vulkan) {
        for (SideState& side : m_Sides) {
            pl_tex_destroy(m_Vulkan->gpu, &side.overlayTex);
        }
        pl_tex_destroy(m_Vulkan->gpu, &m_Black);
        if (m_Semaphore != VK_NULL_HANDLE) {
            pl_vulkan_sem_destroy(m_Vulkan->gpu, &m_Semaphore);
        }
    }

    pl_renderer_destroy(&m_Renderer);
    pl_swapchain_destroy(&m_Swapchain);
    pl_vulkan_destroy(&m_Vulkan);
    if (m_Surface != VK_NULL_HANDLE && m_Instance) {
        auto destroySurface = (PFN_vkDestroySurfaceKHR)m_Instance->get_proc_addr(m_Instance->instance, "vkDestroySurfaceKHR");
        if (destroySurface) {
            destroySurface(m_Instance->instance, m_Surface, nullptr);
        }
    }
    pl_vk_inst_destroy(&m_Instance);
    pl_log_destroy(&m_Log);

    if (m_WakeFd >= 0) {
        close(m_WakeFd);
    }
}

bool Compositor::initialize(SDL_Window* window, QString& error)
{
    m_Window = window;

    unsigned int extensionCount = 0;
    if (!SDL_Vulkan_GetInstanceExtensions(window, &extensionCount, nullptr)) {
        error = QStringLiteral("SDL_Vulkan_GetInstanceExtensions() failed: %1").arg(SDL_GetError());
        return false;
    }
    std::vector<const char*> extensions(extensionCount);
    if (!SDL_Vulkan_GetInstanceExtensions(window, &extensionCount, extensions.data())) {
        error = QStringLiteral("SDL_Vulkan_GetInstanceExtensions() failed: %1").arg(SDL_GetError());
        return false;
    }

    pl_vk_inst_params instParams = pl_vk_inst_default_params;
    instParams.get_proc_addr = (PFN_vkGetInstanceProcAddr)SDL_Vulkan_GetVkGetInstanceProcAddr();
    instParams.extensions = extensions.data();
    instParams.num_extensions = (int)extensions.size();
    instParams.debug = !!qEnvironmentVariableIntValue("PLVK_DEBUG");
    m_Instance = pl_vk_inst_create(m_Log, &instParams);
    if (!m_Instance) {
        error = QStringLiteral("Unable to create a Vulkan instance");
        return false;
    }

    if (!SDL_Vulkan_CreateSurface(window, m_Instance->instance, &m_Surface)) {
        error = QStringLiteral("SDL_Vulkan_CreateSurface() failed: %1").arg(SDL_GetError());
        return false;
    }

    auto enumerateDevices = (PFN_vkEnumeratePhysicalDevices)m_Instance->get_proc_addr(m_Instance->instance, "vkEnumeratePhysicalDevices");
    auto getProperties = (PFN_vkGetPhysicalDeviceProperties)m_Instance->get_proc_addr(m_Instance->instance, "vkGetPhysicalDeviceProperties");
    uint32_t deviceCount = 0;
    enumerateDevices(m_Instance->instance, &deviceCount, nullptr);
    std::vector<VkPhysicalDevice> devices(deviceCount);
    enumerateDevices(m_Instance->instance, &deviceCount, devices.data());

    // Try devices in the loader's order (device selection layers put the
    // preferred GPU first). The swapchain needs presentation support and the
    // children need to import nothing: they export to this device.
    static const char* const k_Extensions[] = { kSharedImageExtension };
    for (VkPhysicalDevice device : devices) {
        VkPhysicalDeviceProperties props;
        getProperties(device, &props);
        if (props.apiVersion < PL_VK_MIN_VERSION ||
                (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU && qgetenv("PLVK_ALLOW_SOFTWARE") != "1")) {
            continue;
        }

        pl_vulkan_params vkParams = pl_vulkan_default_params;
        vkParams.instance = m_Instance->instance;
        vkParams.get_proc_addr = m_Instance->get_proc_addr;
        vkParams.surface = m_Surface;
        vkParams.device = device;
        vkParams.extensions = k_Extensions;
        vkParams.num_extensions = 1;
        // One queue family keeps imported images simple to share
        vkParams.async_transfer = false;
        vkParams.async_compute = false;
        m_Vulkan = pl_vulkan_create(m_Log, &vkParams);
        if (m_Vulkan) {
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Split screen: compositing on '%s'", props.deviceName);
            break;
        }
    }
    if (!m_Vulkan) {
        error = QStringLiteral("No Vulkan device can present to this window and share video between processes");
        return false;
    }

    if (!getDeviceUuid(m_Instance->get_proc_addr, m_Instance->instance, m_Vulkan->phys_device, m_DeviceUuid)) {
        error = QStringLiteral("Unable to identify the Vulkan device");
        return false;
    }

    // Mailbox shows each new frame at the next refresh without blocking
    // this thread; FIFO is always available.
    VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
    auto getPresentModes = (PFN_vkGetPhysicalDeviceSurfacePresentModesKHR)
            m_Instance->get_proc_addr(m_Instance->instance, "vkGetPhysicalDeviceSurfacePresentModesKHR");
    if (getPresentModes) {
        uint32_t modeCount = 0;
        getPresentModes(m_Vulkan->phys_device, m_Surface, &modeCount, nullptr);
        std::vector<VkPresentModeKHR> modes(modeCount);
        getPresentModes(m_Vulkan->phys_device, m_Surface, &modeCount, modes.data());
        if (std::find(modes.begin(), modes.end(), VK_PRESENT_MODE_MAILBOX_KHR) != modes.end()) {
            presentMode = VK_PRESENT_MODE_MAILBOX_KHR;
        }
    }

    pl_vulkan_swapchain_params swapchainParams = {};
    swapchainParams.surface = m_Surface;
    swapchainParams.present_mode = presentMode;
    swapchainParams.swapchain_depth = 1;
#if PL_API_VER >= 338
    swapchainParams.disable_10bit_sdr = true;
#endif
    m_Swapchain = pl_vulkan_create_swapchain(m_Vulkan, &swapchainParams);
    if (!m_Swapchain) {
        error = QStringLiteral("Unable to create the split-screen swapchain");
        return false;
    }
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Split screen: %s presentation",
                presentMode == VK_PRESENT_MODE_MAILBOX_KHR ? "Mailbox" : "FIFO");

    m_Renderer = pl_renderer_create(m_Log, m_Vulkan->gpu);
    m_Black = solidTexture(m_Vulkan->gpu, 0, 0, 0);
    if (!m_Renderer || !m_Black) {
        error = QStringLiteral("Unable to create the split-screen renderer");
        return false;
    }

    pl_vulkan_sem_params semParams = {};
    semParams.type = VK_SEMAPHORE_TYPE_TIMELINE;
    semParams.debug_tag = PL_DEBUG_TAG;
    m_Semaphore = pl_vulkan_sem_create(m_Vulkan->gpu, &semParams);
    auto getDeviceProcAddr = (PFN_vkGetDeviceProcAddr)m_Instance->get_proc_addr(m_Instance->instance, "vkGetDeviceProcAddr");
    if (getDeviceProcAddr) {
        m_GetSemaphoreCounterValue = (PFN_vkGetSemaphoreCounterValue)getDeviceProcAddr(m_Vulkan->device, "vkGetSemaphoreCounterValue");
        if (!m_GetSemaphoreCounterValue) {
            m_GetSemaphoreCounterValue = (PFN_vkGetSemaphoreCounterValue)getDeviceProcAddr(m_Vulkan->device, "vkGetSemaphoreCounterValueKHR");
        }
    }
    if (m_Semaphore == VK_NULL_HANDLE || !m_GetSemaphoreCounterValue) {
        error = QStringLiteral("Vulkan timeline semaphores are unavailable");
        return false;
    }

    m_WakeFd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (m_WakeFd < 0) {
        error = QStringLiteral("eventfd() failed");
        return false;
    }

    m_FontData = Path::readDataFile("ModeSeven.ttf");
    return true;
}

QByteArray Compositor::deviceUuidHex() const
{
    return QByteArray((const char*)m_DeviceUuid, VK_UUID_SIZE).toHex();
}

void Compositor::addChild(Side side, int fd)
{
    SideState& state = m_Sides[(int)side];
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    state.fd = fd;
    state.connected = true;
}

void Compositor::start()
{
    m_Stop = false;
    m_Thread = std::thread([this] { run(); });
}

void Compositor::stop()
{
    if (!m_Thread.joinable()) {
        return;
    }
    m_Stop = true;
    requestRedraw();
    m_Thread.join();

    if (m_Vulkan) {
        pl_gpu_finish(m_Vulkan->gpu);
        for (int i = 0; i < kSideCount; i++) {
            releaseImports((Side)i);
        }
    }
    if (m_Font) {
        TTF_CloseFont(m_Font);
        m_Font = nullptr;
    }
    if (m_TtfInitialized) {
        TTF_Quit();
        m_TtfInitialized = false;
    }
}

bool Compositor::sendToChild(Side side, const void* msg, size_t size)
{
    const SideState& state = m_Sides[(int)side];
    // The descriptor stays open until destruction, so this never races a close
    return state.connected && sendMessage(state.fd, msg, size);
}

bool Compositor::isConnected(Side side) const
{
    return m_Sides[(int)side].connected;
}

void Compositor::requestRedraw()
{
    if (m_WakeFd >= 0) {
        uint64_t one = 1;
        (void)!write(m_WakeFd, &one, sizeof(one));
    }
}

QString Compositor::failureText(Side side) const
{
    const SideState& state = m_Sides[(int)side];
    return state.state == ChildState::Failed ? QString::fromStdString(state.text) : QString();
}

void Compositor::run()
{
    if (TTF_Init() == 0) {
        m_TtfInitialized = true;
    }
    else {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Split screen: TTF_Init() failed: %s", TTF_GetError());
    }

    bool dirty = true;
    while (!m_Stop) {
        pollfd fds[1 + kSideCount];
        int sideOfFd[1 + kSideCount];
        int count = 0;
        fds[count] = { m_WakeFd, POLLIN, 0 };
        sideOfFd[count++] = -1;
        bool returning = false;
        for (int i = 0; i < kSideCount; i++) {
            if (m_Sides[i].connected) {
                fds[count] = { m_Sides[i].fd, POLLIN, 0 };
                sideOfFd[count++] = i;
            }
            returning = returning || !m_Sides[i].returning.empty();
        }

        const int timeout = dirty ? 0 : (returning ? 2 : 250);
        if (poll(fds, count, timeout) < 0 && errno != EINTR) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Split screen: poll() failed: %d", errno);
            break;
        }

        for (int i = 0; i < count; i++) {
            if (!fds[i].revents) {
                continue;
            }
            if (sideOfFd[i] < 0) {
                uint64_t value;
                while (read(m_WakeFd, &value, sizeof(value)) > 0) {
                }
                dirty = true;
            }
            else {
                drainSocket((Side)sideOfFd[i]);
                dirty = true;
            }
        }

        processReturning();

        // A stopped side goes fully black after a while (OLED burn-in)
        const auto now = std::chrono::steady_clock::now();
        for (SideState& side : m_Sides) {
            const bool stopped = side.state == ChildState::Ended || side.state == ChildState::Failed;
            if (stopped && !side.stopped) {
                side.stopped = true;
                side.stoppedAt = now;
            }
            if (side.stopped && !side.messageHidden && now - side.stoppedAt >= kStoppedMessageDuration) {
                side.messageHidden = true;
                dirty = true;
            }
        }

        if (dirty && !m_Stop) {
            render();
            dirty = false;
        }
    }
}

void Compositor::drainSocket(Side side)
{
    SideState& state = m_Sides[(int)side];
    while (state.connected) {
        AnyMsg msg;
        int fds[kMaxBuffers];
        int fdCount = 0;
        int result = receiveMessage(state.fd, msg, fds, kMaxBuffers, fdCount);
        if (result == -2) {
            return;
        }
        if (result <= 0) {
            disconnect(side, result == 0 ? "exited" : "sent an invalid message");
            return;
        }
        handleMessage(side, msg, fds, fdCount);
    }
}

void Compositor::handleMessage(Side side, const AnyMsg& msg, int* fds, int fdCount)
{
    SideState& state = m_Sides[(int)side];

    switch ((MsgType)msg.header.type) {
    case MsgType::Hello:
        if (msg.hello.version != kProtocolVersion) {
            fail(side, "This Pyrolight build is inconsistent (split-screen protocol mismatch)");
            auto quit = makeMessage<QuitMsg>(MsgType::Quit);
            sendMessage(state.fd, &quit, sizeof(quit));
        }
        break;

    case MsgType::StatusReport:
        // A failure stays on screen until the side disconnects
        if (state.state != ChildState::Failed) {
            state.state = (ChildState)msg.status.state;
            state.text.assign(msg.status.text, strnlen(msg.status.text, sizeof(msg.status.text)));
            SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Split screen: %s side status %u: %s",
                        sideName(side), msg.status.state, state.text.c_str());
        }
        break;

    case MsgType::Buffers:
        importBuffers(side, msg.buffers, fds, fdCount);
        break;

    case MsgType::Frame: {
        const uint32_t index = msg.frame.index;
        if (msg.frame.generation != state.generation || index >= (uint32_t)state.bufferCount ||
                (int)index == state.current || (int)index == state.pending) {
            // A frame from replaced buffers: give it straight back
            auto release = makeMessage<ReleaseMsg>(MsgType::Release);
            release.generation = msg.frame.generation;
            release.index = index;
            sendMessage(state.fd, &release, sizeof(release));
            break;
        }
        if (state.pending >= 0) {
            // Never shown and never touched by this GPU
            auto release = makeMessage<ReleaseMsg>(MsgType::Release);
            release.generation = state.generation;
            release.index = (uint32_t)state.pending;
            sendMessage(state.fd, &release, sizeof(release));
        }
        state.pending = (int)index;
        break;
    }

    default:
        for (int i = 0; i < fdCount; i++) {
            close(fds[i]);
        }
        break;
    }
}

void Compositor::importBuffers(Side side, const BuffersMsg& msg, int* fds, int fdCount)
{
    SideState& state = m_Sides[(int)side];

    // Images of the previous generation may still be in flight on our queue
    pl_gpu_finish(m_Vulkan->gpu);
    releaseImports(side);

    if (msg.count == 0 || msg.count > (uint32_t)kMaxBuffers || fdCount != (int)msg.count ||
            msg.queueFamilyCount > (uint32_t)kMaxQueueFamilies || msg.width == 0 || msg.height == 0) {
        for (int i = 0; i < fdCount; i++) {
            close(fds[i]);
        }
        fail(side, "Unable to share video with the split-screen window");
        return;
    }

    SharedImageDesc desc;
    desc.width = msg.width;
    desc.height = msg.height;
    desc.format = (VkFormat)msg.format;
    desc.usage = msg.usage;
    desc.sharingMode = (VkSharingMode)msg.sharingMode;
    desc.queueFamilyCount = msg.queueFamilyCount;
    for (uint32_t i = 0; i < msg.queueFamilyCount; i++) {
        desc.queueFamilies[i] = msg.queueFamilies[i];
    }

    bool ok = true;
    for (int i = 0; i < fdCount; i++) {
        bool consumed = false;
        if (!ok || !state.images[i].import(m_Vulkan, desc, fds[i], msg.allocationSize[i], msg.memoryTypeIndex[i], consumed)) {
            ok = false;
        }
        if (!consumed) {
            close(fds[i]);
        }
    }

    if (!ok) {
        releaseImports(side);
        fail(side, "Unable to share video with the split-screen window");
        auto quit = makeMessage<QuitMsg>(MsgType::Quit);
        sendMessage(state.fd, &quit, sizeof(quit));
        return;
    }

    state.generation = msg.generation;
    state.bufferCount = (int)msg.count;
    state.width = (int)msg.width;
    state.height = (int)msg.height;
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Split screen: %s side shares %u %ux%u buffers",
                sideName(side), msg.count, msg.width, msg.height);
}

void Compositor::releaseImports(Side side)
{
    SideState& state = m_Sides[(int)side];
    for (SharedImage& image : state.images) {
        image.destroy();
    }
    state.bufferCount = 0;
    state.pending = -1;
    state.current = -1;
    state.returning.clear();
}

void Compositor::fail(Side side, const std::string& text)
{
    SideState& state = m_Sides[(int)side];
    if (state.state != ChildState::Failed) {
        state.state = ChildState::Failed;
        state.text = text;
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Split screen: %s side failed: %s", sideName(side), text.c_str());
    }
}

void Compositor::disconnect(Side side, const char* reason)
{
    SideState& state = m_Sides[(int)side];
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Split screen: %s side %s", sideName(side), reason);
    state.connected = false;

    pl_gpu_finish(m_Vulkan->gpu);
    releaseImports(side);

    // A child reports how its stream ended before exiting. Without that, it
    // was either cancelled by the user or it crashed.
    if (state.state != ChildState::Ended && state.state != ChildState::Failed) {
        if (m_QuitRequested) {
            state.state = ChildState::Ended;
            state.text = "Stream ended";
        }
        else {
            fail(side, "The stream stopped unexpectedly");
        }
    }
}

void Compositor::promote(Side side)
{
    SideState& state = m_Sides[(int)side];
    if (state.pending < 0) {
        return;
    }

    if (state.current >= 0) {
        returnBuffer(side, state.current);
    }

    pl_vulkan_release_params params = {};
    params.tex = state.images[state.pending].tex();
    params.layout = VK_IMAGE_LAYOUT_GENERAL;
    params.qf = VK_QUEUE_FAMILY_EXTERNAL;
    pl_vulkan_release_ex(m_Vulkan->gpu, &params);

    state.current = state.pending;
    state.pending = -1;
    state.sawVideo = true;
}

void Compositor::returnBuffer(Side side, int index)
{
    SideState& state = m_Sides[(int)side];

    pl_vulkan_hold_params params = {};
    params.tex = state.images[index].tex();
    params.layout = VK_IMAGE_LAYOUT_GENERAL;
    params.qf = VK_QUEUE_FAMILY_EXTERNAL;
    params.semaphore = { m_Semaphore, ++m_SemaphoreValue };
    if (!pl_vulkan_hold_ex(m_Vulkan->gpu, &params)) {
        // Shouldn't happen; returning it anyway keeps the child going
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Split screen: pl_vulkan_hold_ex() failed");
        m_SemaphoreValue--;
        auto release = makeMessage<ReleaseMsg>(MsgType::Release);
        release.generation = state.generation;
        release.index = (uint32_t)index;
        sendMessage(state.fd, &release, sizeof(release));
        return;
    }
    state.returning.push_back({ state.generation, index, m_SemaphoreValue });
}

void Compositor::processReturning()
{
    uint64_t completed = 0;
    if (m_GetSemaphoreCounterValue(m_Vulkan->device, m_Semaphore, &completed) != VK_SUCCESS) {
        return;
    }

    for (SideState& state : m_Sides) {
        auto it = state.returning.begin();
        while (it != state.returning.end()) {
            if (it->value > completed) {
                ++it;
                continue;
            }
            auto release = makeMessage<ReleaseMsg>(MsgType::Release);
            release.generation = it->generation;
            release.index = (uint32_t)it->index;
            if (state.connected) {
                sendMessage(state.fd, &release, sizeof(release));
            }
            it = state.returning.erase(it);
        }
    }
}

TTF_Font* Compositor::font(int size)
{
    if (!m_TtfInitialized || m_FontData.isEmpty()) {
        return nullptr;
    }
    if (m_Font && m_FontSize == size) {
        return m_Font;
    }
    if (m_Font) {
        TTF_CloseFont(m_Font);
    }
    m_Font = TTF_OpenFontRW(SDL_RWFromConstMem(m_FontData.constData(), m_FontData.size()), 1, size);
    m_FontSize = m_Font ? size : 0;
    return m_Font;
}

bool Compositor::updateOverlay(SideState& state, const std::string& text, int fontSize, int wrapWidth)
{
    if (state.overlayTex && state.overlayText == text && state.overlayFontSize == fontSize) {
        return true;
    }
    pl_tex_destroy(m_Vulkan->gpu, &state.overlayTex);
    state.overlayText = text;
    state.overlayFontSize = fontSize;

    TTF_Font* ttf = font(fontSize);
    if (!ttf || text.empty()) {
        return false;
    }

    SDL_Surface* textSurface = TTF_RenderUTF8_Blended_Wrapped(ttf, text.c_str(), SDL_Color{ 255, 255, 255, 255 }, (Uint32)std::max(wrapWidth, 1));
    if (!textSurface) {
        return false;
    }

    // Draw the text on a translucent box so it stays readable over video
    const int padding = std::max(fontSize / 2, 4);
    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, textSurface->w + 2 * padding, textSurface->h + 2 * padding,
                                                          32, SDL_PIXELFORMAT_ARGB8888);
    if (!surface) {
        SDL_FreeSurface(textSurface);
        return false;
    }
    SDL_FillRect(surface, nullptr, SDL_MapRGBA(surface->format, 0, 0, 0, 192));
    SDL_Rect dst = { padding, padding, textSurface->w, textSurface->h };
    SDL_SetSurfaceBlendMode(textSurface, SDL_BLENDMODE_BLEND);
    SDL_BlitSurface(textSurface, nullptr, surface, &dst);
    SDL_FreeSurface(textSurface);

    // SDL's ARGB8888 is BGRA in memory on little-endian machines
    pl_fmt format = pl_find_named_fmt(m_Vulkan->gpu, "bgra8");
    if (format && surface->pitch == surface->w * 4) {
        pl_tex_params params = {};
        params.w = surface->w;
        params.h = surface->h;
        params.format = format;
        params.sampleable = true;
        params.initial_data = surface->pixels;
        params.debug_tag = PL_DEBUG_TAG;
        state.overlayTex = pl_tex_create(m_Vulkan->gpu, &params);
    }
    SDL_FreeSurface(surface);
    return state.overlayTex != nullptr;
}

void Compositor::render()
{
    if (m_Minimized) {
        return;
    }

    int width = 0, height = 0;
    SDL_Vulkan_GetDrawableSize(m_Window, &width, &height);
    if (width <= 0 || height <= 0 || !pl_swapchain_resize(m_Swapchain, &width, &height)) {
        return;
    }

    for (int i = 0; i < kSideCount; i++) {
        promote((Side)i);
    }
    pl_gpu_flush(m_Vulkan->gpu);

    pl_swapchain_frame swapFrame;
    if (!pl_swapchain_start_frame(m_Swapchain, &swapFrame)) {
        // Occluded or minimized
        return;
    }

    width = swapFrame.fbo->params.w;
    height = swapFrame.fbo->params.h;
    const int gap = std::max(2, std::min(width, height) / 270);

    pl_render_params params = pl_render_default_params;
#if PL_API_VER >= 346
    params.border = PL_CLEAR_SKIP;
#else
    params.skip_target_clearing = true;
#endif

    pl_render_params fillParams = pl_render_fast_params;
#if PL_API_VER >= 346
    fillParams.border = PL_CLEAR_SKIP;
#else
    fillParams.skip_target_clearing = true;
#endif

    // Clear the whole window (letterboxing included)
    {
        pl_frame target;
        pl_frame_from_swapchain(&target, &swapFrame);
        pl_frame source = frameFromTexture(m_Black, 1, 1);
        pl_render_image(m_Renderer, &source, &target, &fillParams);
    }

    for (int i = 0; i < kSideCount; i++) {
        SideState& state = m_Sides[i];
        const Rect rect = sideRect(m_Layout, (Side)i, width, height, gap);
        if (rect.w <= 0 || rect.h <= 0) {
            continue;
        }

        pl_frame target;
        pl_frame_from_swapchain(&target, &swapFrame);

        pl_frame source;
        Rect fitted = rect;
        if (state.current >= 0) {
            source = frameFromTexture(state.images[state.current].tex(), state.width, state.height);
            fitted = fitRect(state.width, state.height, rect);
            // The divider makes a half-resolution stream a hair off the side's
            // aspect ratio; stretching under 1% beats slivers of letterbox
            if (rect.w - fitted.w <= rect.w / 100 && rect.h - fitted.h <= rect.h / 100) {
                fitted = rect;
            }
        }
        else {
            source = frameFromTexture(m_Black, 1, 1);
        }
        target.crop = { (float)fitted.x, (float)fitted.y, (float)(fitted.x + fitted.w), (float)(fitted.y + fitted.h) };

        // Status text over a side without live video
        std::string text;
        if (state.state == ChildState::Streaming) {
            if (state.current < 0) {
                text = "Waiting for video...";
            }
        }
        else if (!state.messageHidden) {
            text = state.text;
        }

        pl_overlay_part part = {};
        pl_overlay overlay = {};
        const int fontSize = std::max(14, std::min(64, std::min(rect.w, rect.h) / 18));
        if (!text.empty() && updateOverlay(state, text, fontSize, rect.w * 4 / 5)) {
            const int w = state.overlayTex->params.w;
            const int h = state.overlayTex->params.h;
            const int x = rect.x + std::max(0, (rect.w - w) / 2);
            const int y = rect.y + std::max(0, (rect.h - h) / 2);
            part.src = { 0, 0, (float)w, (float)h };
            part.dst = { (float)x, (float)y, (float)(x + w), (float)(y + h) };
            overlay.tex = state.overlayTex;
            overlay.mode = PL_OVERLAY_NORMAL;
            overlay.coords = PL_OVERLAY_COORDS_DST_FRAME;
            overlay.repr = pl_color_repr_rgb;
            overlay.color = pl_color_space_srgb;
            overlay.parts = &part;
            overlay.num_parts = 1;
            target.overlays = &overlay;
            target.num_overlays = 1;
        }

        if (!pl_render_image(m_Renderer, &source, &target, &params)) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Split screen: pl_render_image() failed");
        }
    }

    // The divider between the sides is the gap left in the black clear:
    // unlit on OLED panels, so a static bar never burns in.

    if (!pl_swapchain_submit_frame(m_Swapchain)) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Split screen: pl_swapchain_submit_frame() failed");
        return;
    }
    pl_swapchain_swap_buffers(m_Swapchain);
}

}
