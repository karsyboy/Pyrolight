#pragma once

// Split screen runs each stream in its own Pyrolight process (moonlight-common-c
// holds one connection per process). A child decodes and renders its stream
// into shared Vulkan images; the parent composites both into one window and
// forwards keyboard, mouse and window state. This header defines the private
// parent/child contract carried over one SOCK_SEQPACKET socket per child.
// Both ends are the same binary, so messages are plain structs.

#include <cstddef>
#include <cstdint>

#include <SDL.h>

namespace SplitScreen {

constexpr uint32_t kProtocolVersion = 1;

// Shared frame images per child: one being written, one waiting, one shown
// and one returning from the parent's GPU queue.
constexpr int kMaxBuffers = 4;

// Queue families a shared image may be shared between.
constexpr int kMaxQueueFamilies = 8;

// The child's socket is this descriptor (dup2'd by the parent at spawn).
constexpr int kChildSocketFd = 3;

// Environment of a split-screen child. PYROLIGHT_SPLIT_FD marks the process
// as a child; the others describe its side.
constexpr const char* kEnvSocketFd = "PYROLIGHT_SPLIT_FD";
constexpr const char* kEnvSide = "PYROLIGHT_SPLIT_SIDE";
constexpr const char* kEnvDeviceUuid = "PYROLIGHT_SPLIT_DEVICE_UUID";
constexpr const char* kEnvGamepads = "PYROLIGHT_SPLIT_GAMEPADS";
constexpr const char* kEnvProfile = "PYROLIGHT_SPLIT_PROFILE";

enum class MsgType : uint32_t {
    // Child to parent
    Hello = 1,
    StatusReport = 2,  // (not "Status": Xlib defines that as a macro)
    Buffers = 3,  // Carries one opaque memory fd per buffer (SCM_RIGHTS)
    Frame = 4,

    // Parent to child
    Release = 100,
    Input = 101,
    WindowState = 102,
    Capture = 103,
    Quit = 104,
};

enum class ChildState : uint32_t {
    Connecting = 0,
    Starting = 1,
    Streaming = 2,
    Failed = 3,
    Ended = 4,
};

struct MsgHeader {
    uint32_t type;
    uint32_t size;
};

struct HelloMsg {
    MsgHeader header;
    uint32_t version;
    uint32_t pid;
};

struct StatusMsg {
    MsgHeader header;
    uint32_t state;
    char text[512];  // UTF-8, NUL-terminated
};

// Describes how the child created its shared images, so the parent creates
// compatible images over the same memory. Image parameters must match exactly
// for opaque-fd import; both processes use the same physical device.
struct BuffersMsg {
    MsgHeader header;
    uint32_t generation;
    uint32_t count;
    uint32_t width;
    uint32_t height;
    uint32_t format;       // VkFormat
    uint32_t usage;        // VkImageUsageFlags
    uint32_t sharingMode;  // VkSharingMode
    uint32_t queueFamilyCount;
    uint32_t queueFamilies[kMaxQueueFamilies];
    uint64_t allocationSize[kMaxBuffers];
    uint32_t memoryTypeIndex[kMaxBuffers];
};

struct FrameMsg {
    MsgHeader header;
    uint32_t generation;
    uint32_t index;
    uint64_t sequence;
};

struct ReleaseMsg {
    MsgHeader header;
    uint32_t generation;
    uint32_t index;
};

// A keyboard or mouse event for the child that owns keyboard and mouse.
// Mouse coordinates are already mapped to the child's stream size.
struct InputMsg {
    MsgHeader header;
    SDL_Event event;
};

struct WindowStateMsg {
    MsgHeader header;
    uint8_t focused;
    uint8_t minimized;
};

struct CaptureMsg {
    MsgHeader header;
    uint8_t active;
};

struct QuitMsg {
    MsgHeader header;
};

union AnyMsg {
    MsgHeader header;
    HelloMsg hello;
    StatusMsg status;
    BuffersMsg buffers;
    FrameMsg frame;
    ReleaseMsg release;
    InputMsg input;
    WindowStateMsg windowState;
    CaptureMsg capture;
    QuitMsg quit;
};

template <typename T>
inline T makeMessage(MsgType type)
{
    T msg = {};
    msg.header.type = (uint32_t)type;
    msg.header.size = (uint32_t)sizeof(T);
    return msg;
}

// Expected wire size of a message type, or 0 for an unknown type.
size_t messageSize(MsgType type);

// Sends one message with optional descriptors. Never raises SIGPIPE.
// Returns false if the peer is gone or the send failed.
bool sendMessage(int fd, const void* msg, size_t size, const int* fds = nullptr, int fdCount = 0);

// Receives one message into `msg`. Received descriptors are close-on-exec.
// Returns 1 for a valid message, 0 on orderly shutdown, -2 when a
// non-blocking socket has no message, and -1 on error or a malformed message
// (any received descriptors are closed then).
int receiveMessage(int fd, AnyMsg& msg, int* fds, int maxFds, int& fdCount);

}
