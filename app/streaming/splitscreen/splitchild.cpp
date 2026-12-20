#include "splitchild.h"

#include <Limelight.h>

#include <QCoreApplication>
#include <QMetaObject>

#include <cstring>

#include <fcntl.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <csignal>

namespace SplitScreen {

namespace {

ChildLink* s_Link = nullptr;

bool parseUuid(const QByteArray& hex, uint8_t uuid[16])
{
    QByteArray bytes = QByteArray::fromHex(hex);
    if (bytes.size() != 16 || hex.size() != 32) {
        return false;
    }
    memcpy(uuid, bytes.constData(), 16);
    return true;
}

}

bool ChildLink::initializeFromEnvironment(QString& error)
{
    if (!qEnvironmentVariableIsSet(kEnvSocketFd)) {
        return true;
    }

    bool ok = false;
    const int fd = qEnvironmentVariableIntValue(kEnvSocketFd, &ok);
    if (!ok || fd < 0 || fcntl(fd, F_GETFD) < 0) {
        error = QStringLiteral("Invalid %1").arg(kEnvSocketFd);
        return false;
    }

    auto link = new ChildLink();
    link->m_Fd = fd;
    fcntl(fd, F_SETFD, FD_CLOEXEC);

    const int side = qEnvironmentVariableIntValue(kEnvSide, &ok);
    link->m_Side = (ok && side == 1) ? Side::Second : Side::First;

    const QByteArray uuid = qgetenv(kEnvDeviceUuid);
    link->m_HasDeviceUuid = !uuid.isEmpty() && parseUuid(uuid, link->m_DeviceUuid);
    if (!uuid.isEmpty() && !link->m_HasDeviceUuid) {
        error = QStringLiteral("Invalid %1").arg(kEnvDeviceUuid);
        delete link;
        return false;
    }

    for (const QByteArray& path : qgetenv(kEnvGamepads).split('\n')) {
        if (!path.isEmpty()) {
            link->m_Gamepads.emplace_back(path.toStdString());
        }
    }

    link->m_ProfileId = QString::fromUtf8(qgetenv(kEnvProfile));

    // None of this describes anything to a process this child might start
    qunsetenv(kEnvProfile);
    qunsetenv(kEnvSocketFd);
    qunsetenv(kEnvSide);
    qunsetenv(kEnvDeviceUuid);
    qunsetenv(kEnvGamepads);

    // Never outlive the split-screen parent, even if it crashes
    prctl(PR_SET_PDEATHSIG, SIGTERM);
    if (getppid() == 1) {
        error = QStringLiteral("Split-screen parent exited");
        delete link;
        return false;
    }

    s_Link = link;
    link->start();
    return true;
}

ChildLink* ChildLink::get()
{
    return s_Link;
}

void ChildLink::shutdown()
{
    delete s_Link;
    s_Link = nullptr;
}

ChildLink::~ChildLink()
{
    if (m_Fd >= 0) {
        ::shutdown(m_Fd, SHUT_RDWR);
    }
    if (m_Receiver.joinable()) {
        m_Receiver.join();
    }
    if (m_Fd >= 0) {
        close(m_Fd);
    }
}

void ChildLink::start()
{
    auto hello = makeMessage<HelloMsg>(MsgType::Hello);
    hello.version = kProtocolVersion;
    hello.pid = (uint32_t)getpid();
    sendMessage(m_Fd, &hello, sizeof(hello));

    m_Receiver = std::thread([this] { receiveLoop(); });
}

bool ChildLink::isGamepadAllowed(const char* path) const
{
    if (path == nullptr) {
        return false;
    }
    for (const std::string& allowed : m_Gamepads) {
        if (allowed == path) {
            return true;
        }
    }
    return false;
}

void ChildLink::sendStatus(ChildState state, const QString& text)
{
    auto msg = makeMessage<StatusMsg>(MsgType::StatusReport);
    msg.state = (uint32_t)state;
    const QByteArray utf8 = text.toUtf8();
    const size_t length = qMin((size_t)utf8.size(), sizeof(msg.text) - 1);
    memcpy(msg.text, utf8.constData(), length);
    msg.text[length] = 0;
    sendMessage(m_Fd, &msg, sizeof(msg));
}

void ChildLink::attachWindow(SDL_Window* window)
{
    Uint32 windowId = SDL_GetWindowID(window);
    bool focused, minimized;
    {
        std::lock_guard<std::mutex> lock(m_Lock);
        m_WindowId = windowId;
        focused = m_Focused;
        minimized = m_Minimized;
    }

    // Session creates its decoder when the window is first shown
    pushWindowEvent(windowId, SDL_WINDOWEVENT_SHOWN);
    pushWindowEvent(windowId, focused ? SDL_WINDOWEVENT_FOCUS_GAINED : SDL_WINDOWEVENT_FOCUS_LOST);
    if (minimized) {
        pushWindowEvent(windowId, SDL_WINDOWEVENT_MINIMIZED);
    }
}

void ChildLink::detachWindow()
{
    std::lock_guard<std::mutex> lock(m_Lock);
    m_WindowId = 0;
}

uint32_t ChildLink::beginGeneration(int count)
{
    std::lock_guard<std::mutex> lock(m_Lock);
    m_Generation++;
    m_BufferCount = qBound(0, count, kMaxBuffers);
    for (int i = 0; i < kMaxBuffers; i++) {
        m_ChildOwns[i] = i < m_BufferCount;
    }
    return m_Generation;
}

bool ChildLink::sendBuffers(BuffersMsg& msg, const int* fds, int count)
{
    msg.header.type = (uint32_t)MsgType::Buffers;
    msg.header.size = sizeof(msg);
    return sendMessage(m_Fd, &msg, sizeof(msg), fds, count);
}

int ChildLink::acquireBuffer(uint32_t generation)
{
    std::lock_guard<std::mutex> lock(m_Lock);
    if (generation != m_Generation) {
        return -1;
    }
    for (int i = 0; i < m_BufferCount; i++) {
        if (m_ChildOwns[i]) {
            m_ChildOwns[i] = false;
            return i;
        }
    }
    return -1;
}

void ChildLink::returnBuffer(uint32_t generation, int index)
{
    std::lock_guard<std::mutex> lock(m_Lock);
    if (generation == m_Generation && index >= 0 && index < m_BufferCount) {
        m_ChildOwns[index] = true;
    }
}

bool ChildLink::sendFrame(uint32_t generation, int index, uint64_t sequence)
{
    auto msg = makeMessage<FrameMsg>(MsgType::Frame);
    msg.generation = generation;
    msg.index = (uint32_t)index;
    msg.sequence = sequence;
    return sendMessage(m_Fd, &msg, sizeof(msg));
}

void ChildLink::pushWindowEvent(Uint32 windowId, Uint8 event)
{
    if (windowId == 0) {
        return;
    }

    SDL_Event ev = {};
    ev.type = SDL_WINDOWEVENT;
    ev.window.timestamp = SDL_GetTicks();
    ev.window.windowID = windowId;
    ev.window.event = event;
    SDL_PushEvent(&ev);
}

void ChildLink::requestQuit()
{
    // Stop a connection in progress, end a running stream's SDL loop, and
    // leave the Qt event loop once it runs again (launch phase or cleanup).
    LiInterruptConnection();

    SDL_Event ev = {};
    ev.type = SDL_QUIT;
    ev.quit.timestamp = SDL_GetTicks();
    SDL_PushEvent(&ev);

    if (QCoreApplication* app = QCoreApplication::instance()) {
        QMetaObject::invokeMethod(app, [] { QCoreApplication::exit(0); }, Qt::QueuedConnection);
    }
}

void ChildLink::receiveLoop()
{
    for (;;) {
        AnyMsg msg;
        int fds[kMaxBuffers];
        int fdCount = 0;
        int result = receiveMessage(m_Fd, msg, fds, 0, fdCount);
        if (result <= 0) {
            // The parent is gone or sent garbage: end this side
            requestQuit();
            return;
        }
        handleMessage(msg);
    }
}

void ChildLink::handleMessage(const AnyMsg& msg)
{
    switch ((MsgType)msg.header.type) {
    case MsgType::Release: {
        std::lock_guard<std::mutex> lock(m_Lock);
        if (msg.release.generation == m_Generation && msg.release.index < (uint32_t)m_BufferCount) {
            m_ChildOwns[msg.release.index] = true;
        }
        break;
    }

    case MsgType::Input: {
        Uint32 windowId;
        {
            std::lock_guard<std::mutex> lock(m_Lock);
            windowId = m_WindowId;
        }
        if (windowId == 0) {
            break;
        }

        // Retarget the event at our window and our SDL tick base, which input
        // ownership compares timestamps against.
        SDL_Event ev = msg.input.event;
        const Uint32 now = SDL_GetTicks();
        switch (ev.type) {
        case SDL_KEYDOWN:
        case SDL_KEYUP:
            ev.key.windowID = windowId;
            ev.key.timestamp = now;
            break;
        case SDL_MOUSEMOTION:
            ev.motion.windowID = windowId;
            ev.motion.timestamp = now;
            break;
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP:
            ev.button.windowID = windowId;
            ev.button.timestamp = now;
            break;
        case SDL_MOUSEWHEEL:
            ev.wheel.windowID = windowId;
            ev.wheel.timestamp = now;
            break;
        default:
            return;
        }
        SDL_PushEvent(&ev);
        break;
    }

    case MsgType::WindowState: {
        Uint32 windowId;
        bool focusChanged, minimizeChanged;
        {
            std::lock_guard<std::mutex> lock(m_Lock);
            focusChanged = m_Focused != !!msg.windowState.focused;
            minimizeChanged = m_Minimized != !!msg.windowState.minimized;
            m_Focused = !!msg.windowState.focused;
            m_Minimized = !!msg.windowState.minimized;
            windowId = m_WindowId;
        }
        if (minimizeChanged) {
            pushWindowEvent(windowId, msg.windowState.minimized ? SDL_WINDOWEVENT_MINIMIZED : SDL_WINDOWEVENT_RESTORED);
        }
        if (focusChanged) {
            pushWindowEvent(windowId, msg.windowState.focused ? SDL_WINDOWEVENT_FOCUS_GAINED : SDL_WINDOWEVENT_FOCUS_LOST);
        }
        break;
    }

    case MsgType::Capture:
        m_CaptureActive = !!msg.capture.active;
        break;

    case MsgType::Quit:
        requestQuit();
        break;

    default:
        // Child-to-parent messages are not valid here
        break;
    }
}

}
