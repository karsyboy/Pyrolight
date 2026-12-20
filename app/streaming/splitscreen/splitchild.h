#pragma once

#include "splitlayout.h"
#include "splitprotocol.h"

#include <QString>

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace SplitScreen {

// The child side of split screen. Exists only in a Pyrolight process started
// by a split-screen parent (PYROLIGHT_SPLIT_FD set); everywhere else get()
// returns nullptr and streaming behaves as usual.
//
// A child streams without a visible window: its SDL window stays hidden, the
// Vulkan renderer draws into shared images (FrameExporter), and the parent's
// keyboard, mouse and window focus arrive as SDL events for that window.
class ChildLink {
public:
    // Adopts the parent socket and side description from the environment.
    // Returns false with `error` set if the environment is malformed; returns
    // true without creating a link when this is not a child process.
    static bool initializeFromEnvironment(QString& error);
    static ChildLink* get();
    static void shutdown();

    Side side() const { return m_Side; }
    bool hasDeviceUuid() const { return m_HasDeviceUuid; }
    const uint8_t* deviceUuid() const { return m_DeviceUuid; }

    // Gamepads are assigned to sides by SDL device path. Unassigned gamepads
    // are never opened by this child.
    bool isGamepadAllowed(const char* path) const;

    // The streaming profile shared by both sides, or empty for the active one
    QString profileId() const { return m_ProfileId; }

    void sendStatus(ChildState state, const QString& text);

    // The hidden stream window. Attaching it reports it shown (which creates
    // the decoder) and applies the parent's last focus state.
    void attachWindow(SDL_Window* window);
    void detachWindow();

    // Mouse capture follows the parent window.
    bool captureActive() const { return m_CaptureActive.load(); }

    // Shared frame buffers, used by the render thread. A buffer is either
    // owned by this child (free to render) or held by the parent.
    uint32_t beginGeneration(int count);
    bool sendBuffers(BuffersMsg& msg, const int* fds, int count);
    int acquireBuffer(uint32_t generation);
    void returnBuffer(uint32_t generation, int index);
    bool sendFrame(uint32_t generation, int index, uint64_t sequence);

private:
    ChildLink() = default;
    ~ChildLink();

    void start();
    void receiveLoop();
    void handleMessage(const AnyMsg& msg);
    void pushWindowEvent(Uint32 windowId, Uint8 event);
    void requestQuit();

    int m_Fd = -1;
    Side m_Side = Side::First;
    bool m_HasDeviceUuid = false;
    uint8_t m_DeviceUuid[16] = {};
    std::vector<std::string> m_Gamepads;
    QString m_ProfileId;

    std::thread m_Receiver;
    std::atomic<bool> m_CaptureActive{false};

    mutable std::mutex m_Lock;
    Uint32 m_WindowId = 0;
    bool m_Focused = false;
    bool m_Minimized = false;
    uint32_t m_Generation = 0;
    int m_BufferCount = 0;
    bool m_ChildOwns[kMaxBuffers] = {};
};

}
