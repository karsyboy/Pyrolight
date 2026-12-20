#pragma once

#include "splitlayout.h"
#include "splitprotocol.h"
#include "splitsharedimage.h"

#include <libplacebo/log.h>
#include <libplacebo/renderer.h>
#include <libplacebo/swapchain.h>
#include <libplacebo/vulkan.h>

#include <SDL_ttf.h>

#include <QByteArray>
#include <QString>

#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include <sys/types.h>

namespace SplitScreen {

// Owns the split-screen window's Vulkan swapchain and draws both sides into
// it. A worker thread reads each child's socket, imports its shared frame
// images, shows the newest frame of each side (scaled to fit, aspect ratio
// preserved) and returns replaced images to their child once this GPU is
// done with them. A side without video shows its status text.
class Compositor {
public:
    explicit Compositor(Layout layout);
    ~Compositor();

    // Creates the Vulkan device and swapchain for `window`. The children must
    // render on the same physical device (see deviceUuidHex()).
    bool initialize(SDL_Window* window, QString& error);
    QByteArray deviceUuidHex() const;

    // Takes ownership of the parent end of a child's socket. Call before start().
    void addChild(Side side, int fd);

    void start();
    void stop();

    // Thread-safe. Sends to a child; fails once it has disconnected.
    bool sendToChild(Side side, const void* msg, size_t size);

    // Thread-safe. True while the child's socket is open.
    bool isConnected(Side side) const;

    // Asks the worker to redraw (window resized, etc).
    void requestRedraw();

    // Thread-safe. The user ended the session: a side that exits before
    // reporting an outcome was cancelled, not failed.
    void noteQuitRequested() { m_QuitRequested = true; }

    // Thread-safe. A minimized window is not drawn: a FIFO swapchain may
    // block until it is visible again. Children keep streaming meanwhile.
    void setMinimized(bool minimized) { m_Minimized = minimized; requestRedraw(); }

    // After stop(): the error a failed side reported, if any.
    QString failureText(Side side) const;

private:
    struct Returning {
        uint32_t generation;
        int index;
        uint64_t value;
    };

    struct SideState {
        int fd = -1;
        std::atomic<bool> connected{false};
        ChildState state = ChildState::Connecting;
        std::string text;
        bool sawVideo = false;

        // When the side stopped (ended or failed); its message is hidden a
        // while later so a static message never burns into an OLED panel
        bool stopped = false;
        bool messageHidden = false;
        std::chrono::steady_clock::time_point stoppedAt;

        uint32_t generation = 0;
        int bufferCount = 0;
        int width = 0;
        int height = 0;
        SharedImage images[kMaxBuffers];
        int pending = -1;  // Newest frame, not touched by this GPU yet
        int current = -1;  // Frame on screen, owned by libplacebo
        std::vector<Returning> returning;

        // Status text overlay, rendered for `overlayText` at `overlayFontSize`
        std::string overlayText;
        int overlayFontSize = 0;
        pl_tex overlayTex = nullptr;
    };

    void run();
    void drainSocket(Side side);
    void handleMessage(Side side, const AnyMsg& msg, int* fds, int fdCount);
    void importBuffers(Side side, const BuffersMsg& msg, int* fds, int fdCount);
    void releaseImports(Side side);
    void disconnect(Side side, const char* reason);
    void fail(Side side, const std::string& text);
    void promote(Side side);
    void returnBuffer(Side side, int index);
    void processReturning();
    void render();
    bool updateOverlay(SideState& state, const std::string& text, int fontSize, int wrapWidth);
    TTF_Font* font(int size);

    Layout m_Layout;
    SDL_Window* m_Window = nullptr;
    SideState m_Sides[kSideCount];

    pl_log m_Log = nullptr;
    pl_vk_inst m_Instance = nullptr;
    VkSurfaceKHR m_Surface = VK_NULL_HANDLE;
    pl_vulkan m_Vulkan = nullptr;
    pl_swapchain m_Swapchain = nullptr;
    pl_renderer m_Renderer = nullptr;
    pl_tex m_Black = nullptr;
    uint8_t m_DeviceUuid[VK_UUID_SIZE] = {};

    VkSemaphore m_Semaphore = VK_NULL_HANDLE;
    uint64_t m_SemaphoreValue = 0;
    PFN_vkGetSemaphoreCounterValue m_GetSemaphoreCounterValue = nullptr;

    QByteArray m_FontData;
    TTF_Font* m_Font = nullptr;
    int m_FontSize = 0;
    bool m_TtfInitialized = false;

    int m_WakeFd = -1;
    std::atomic<bool> m_QuitRequested{false};
    std::atomic<bool> m_Minimized{false};
    std::atomic<bool> m_Stop{false};
    std::thread m_Thread;
};

}
