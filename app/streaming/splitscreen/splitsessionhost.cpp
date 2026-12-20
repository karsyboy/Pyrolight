#include "splitsessionhost.h"

#include "splitcompositor.h"
#include "splitprotocol.h"

#include <QCoreApplication>
#include <QScopeGuard>
#include <QFile>
#include <QProcessEnvironment>

#include <cstring>
#include <atomic>
#include <memory>
#include <vector>

#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

namespace SplitScreen {

namespace {

std::atomic<bool> s_Active{false};

QString tr(const char* text)
{
    return QCoreApplication::translate("SplitScreen", text);
}

QString sideLabel(Layout layout, Side side)
{
    if (layout == Layout::Vertical) {
        return side == Side::First ? tr("Left") : tr("Right");
    }
    return side == Side::First ? tr("Top") : tr("Bottom");
}

bool isShortcut(const SDL_Keysym& keysym)
{
    return (keysym.mod & KMOD_CTRL) && (keysym.mod & KMOD_ALT) && (keysym.mod & KMOD_SHIFT);
}

// Reaps `pid` if it has exited. Returns true once it is gone.
bool reap(pid_t& pid)
{
    if (pid <= 0) {
        return true;
    }
    int status;
    pid_t result = waitpid(pid, &status, WNOHANG);
    if (result == pid || (result < 0 && errno == ECHILD)) {
        pid = -1;
        return true;
    }
    return false;
}

}

SessionHost::SessionHost(const SessionConfig& config) :
    m_Config(config)
{
}

bool SessionHost::isActive()
{
    return s_Active;
}

pid_t SessionHost::spawnChild(Side side, int fd, const QByteArray& deviceUuidHex)
{
    const SideConfig& sideConfig = m_Config.sides[(int)side];

    const QByteArray exe = QFile::encodeName(QCoreApplication::applicationFilePath());
    std::vector<QByteArray> args = { exe, "stream", sideConfig.hostUuid.toUtf8() };
    if (sideConfig.appId != 0) {
        args.push_back("--app-id");
        args.push_back(QByteArray::number(sideConfig.appId));
    }
    else {
        args.push_back(sideConfig.appName.toUtf8());
    }
    args.push_back("--resolution");
    args.push_back(QByteArray::number(m_Config.streamWidth) + "x" + QByteArray::number(m_Config.streamHeight));
    args.push_back("--fps");
    args.push_back(QByteArray::number(m_Config.fps));
    const int bitrate = sideBitrateKbps(m_Config.combinedBitrateKbps, side);
    args.push_back("--bitrate");
    args.push_back(QByteArray::number(bitrate));
    if (!sideConfig.videoCodec.isEmpty()) {
        args.push_back("--video-codec");
        args.push_back(sideConfig.videoCodec.toUtf8());
    }

    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(kEnvSocketFd, QString::number(kChildSocketFd));
    environment.insert(kEnvSide, QString::number((int)side));
    environment.insert(kEnvDeviceUuid, QString::fromLatin1(deviceUuidHex));
    environment.insert(kEnvGamepads, sideConfig.gamepadPaths.join('\n'));
    if (!m_Config.profileId.isEmpty()) {
        environment.insert(kEnvProfile, m_Config.profileId);
    }
    std::vector<QByteArray> env;
    for (const QString& entry : environment.toStringList()) {
        env.push_back(entry.toLocal8Bit());
    }

    std::vector<char*> argv;
    for (QByteArray& arg : args) {
        argv.push_back(arg.data());
    }
    argv.push_back(nullptr);
    std::vector<char*> envp;
    for (QByteArray& entry : env) {
        envp.push_back(entry.data());
    }
    envp.push_back(nullptr);

    // dup2() onto the well-known descriptor clears close-on-exec, except
    // when source and target are the same descriptor
    int source = fd;
    int temporary = -1;
    if (source == kChildSocketFd) {
        temporary = fcntl(fd, F_DUPFD_CLOEXEC, kChildSocketFd + 1);
        if (temporary < 0) {
            return -1;
        }
        source = temporary;
    }

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, source, kChildSocketFd);
#if defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 34))
    // Not everything in this process is close-on-exec (the other side's
    // socket is, but not every library's descriptors)
    posix_spawn_file_actions_addclosefrom_np(&actions, kChildSocketFd + 1);
#endif

    pid_t pid = -1;
    int err = posix_spawn(&pid, exe.constData(), &actions, nullptr, argv.data(), envp.data());
    posix_spawn_file_actions_destroy(&actions);
    if (temporary >= 0) {
        close(temporary);
    }
    if (err != 0) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Split screen: posix_spawn() failed: %d", err);
        return -1;
    }

    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "Split screen: started %s side (pid %d) for %s, app %d at %dx%d, %d kbps (%s)",
                side == Side::First ? "first" : "second", (int)pid,
                qPrintable(sideConfig.hostName), sideConfig.appId,
                m_Config.streamWidth, m_Config.streamHeight, bitrate,
                sideConfig.videoCodec.isEmpty() ? "profile codec" : qPrintable(sideConfig.videoCodec));
    return pid;
}

void SessionHost::setCapture(bool active)
{
    if (m_Config.keyboardMouseSide < 0) {
        active = false;
    }
    if (active == m_Captured) {
        return;
    }

    if (SDL_SetRelativeMouseMode(active ? SDL_TRUE : SDL_FALSE) < 0 && active) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Split screen: relative mouse mode unavailable: %s", SDL_GetError());
        SDL_ShowCursor(SDL_DISABLE);
        SDL_SetWindowGrab(m_Window, SDL_TRUE);
    }
    if (!active) {
        SDL_SetWindowGrab(m_Window, SDL_FALSE);
        SDL_ShowCursor(SDL_ENABLE);
    }
    m_Captured = active;

    if (m_Config.keyboardMouseSide >= 0) {
        auto msg = makeMessage<CaptureMsg>(MsgType::Capture);
        msg.active = active;
        m_Compositor->sendToChild((Side)m_Config.keyboardMouseSide, &msg, sizeof(msg));
    }
}

QString SessionHost::run()
{
    s_Active = true;
    auto inactive = qScopeGuard([] { s_Active = false; });

    if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) {
        return tr("Unable to initialize video: %1").arg(SDL_GetError());
    }

    // Open on the screen the Qt UI was on
    int display = 0;
    for (int i = 0; i < SDL_GetNumVideoDisplays(); i++) {
        SDL_Rect bounds;
        if (SDL_GetDisplayBounds(i, &bounds) == 0 &&
                bounds.x == m_Config.screenGeometry.x() && bounds.y == m_Config.screenGeometry.y()) {
            display = i;
            break;
        }
    }
    SDL_Rect bounds = { 0, 0, 1280, 720 };
    SDL_GetDisplayBounds(display, &bounds);

    m_Window = SDL_CreateWindow("Pyrolight",
                                SDL_WINDOWPOS_CENTERED_DISPLAY(display),
                                SDL_WINDOWPOS_CENTERED_DISPLAY(display),
                                bounds.w * 3 / 4, bounds.h * 3 / 4,
                                SDL_WINDOW_VULKAN | SDL_WINDOW_ALLOW_HIGHDPI |
                                SDL_WINDOW_RESIZABLE | SDL_WINDOW_FULLSCREEN_DESKTOP);
    if (!m_Window) {
        QString error = tr("Unable to create the split-screen window: %1").arg(SDL_GetError());
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        return error;
    }

    auto compositor = std::make_unique<Compositor>(m_Config.layout);
    m_Compositor = compositor.get();
    QString error;
    pid_t pids[kSideCount] = { -1, -1 };

    if (!compositor->initialize(m_Window, error)) {
        error = tr("Unable to start split screen: %1").arg(error);
    }
    else {
        const QByteArray uuid = compositor->deviceUuidHex();
        for (int i = 0; i < kSideCount && error.isEmpty(); i++) {
            int sv[2];
            if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) < 0) {
                error = tr("Unable to start split screen: %1").arg(QString::fromLocal8Bit(strerror(errno)));
                break;
            }
            pids[i] = spawnChild((Side)i, sv[1], uuid);
            close(sv[1]);
            if (pids[i] < 0) {
                close(sv[0]);
                error = tr("Unable to start the stream for the %1 side").arg(sideLabel(m_Config.layout, (Side)i));
                break;
            }
            compositor->addChild((Side)i, sv[0]);
        }
    }

    if (error.isEmpty()) {
        compositor->start();

        auto sendWindowState = [&] {
            const Uint32 flags = SDL_GetWindowFlags(m_Window);
            auto msg = makeMessage<WindowStateMsg>(MsgType::WindowState);
            msg.focused = (flags & SDL_WINDOW_INPUT_FOCUS) != 0;
            msg.minimized = (flags & SDL_WINDOW_MINIMIZED) != 0;
            for (int i = 0; i < kSideCount; i++) {
                compositor->sendToChild((Side)i, &msg, sizeof(msg));
            }
        };
        sendWindowState();

        SDL_DisableScreenSaver();
        if (m_Config.keyboardMouseSide < 0) {
            // Nothing to point at
            SDL_ShowCursor(SDL_DISABLE);
        }

        bool quitRequested = false;
        Uint32 quitTime = 0;
        Uint32 allEndedTime = 0;
        auto requestQuit = [&] {
            if (!quitRequested) {
                quitRequested = true;
                quitTime = SDL_GetTicks();
                compositor->noteQuitRequested();
                auto msg = makeMessage<QuitMsg>(MsgType::Quit);
                for (int i = 0; i < kSideCount; i++) {
                    compositor->sendToChild((Side)i, &msg, sizeof(msg));
                }
            }
        };
        auto forward = [&](const SDL_Event& event) {
            if (m_Config.keyboardMouseSide >= 0 && m_Captured) {
                auto msg = makeMessage<InputMsg>(MsgType::Input);
                msg.event = event;
                compositor->sendToChild((Side)m_Config.keyboardMouseSide, &msg, sizeof(msg));
            }
        };

        for (;;) {
            for (pid_t& pid : pids) {
                reap(pid);
            }

            if (!compositor->isConnected(Side::First) && !compositor->isConnected(Side::Second)) {
                // Leave the final status (errors especially) on screen briefly
                if (allEndedTime == 0) {
                    allEndedTime = SDL_GetTicks();
                }
                if (quitRequested || SDL_GetTicks() - allEndedTime >= 4000) {
                    break;
                }
            }
            else if (quitRequested && SDL_GetTicks() - quitTime >= 15000) {
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Split screen: streams did not stop in time");
                break;
            }

            SDL_Event event;
            if (!SDL_WaitEventTimeout(&event, 100)) {
                continue;
            }

            switch (event.type) {
            case SDL_QUIT:
                requestQuit();
                break;

            case SDL_WINDOWEVENT:
                if (event.window.windowID != SDL_GetWindowID(m_Window)) {
                    break;
                }
                switch (event.window.event) {
                case SDL_WINDOWEVENT_FOCUS_GAINED:
                    sendWindowState();
                    if (SDL_GetWindowFlags(m_Window) & SDL_WINDOW_FULLSCREEN) {
                        setCapture(true);
                    }
                    break;
                case SDL_WINDOWEVENT_FOCUS_LOST:
                    setCapture(false);
                    sendWindowState();
                    break;
                case SDL_WINDOWEVENT_MINIMIZED:
                case SDL_WINDOWEVENT_RESTORED:
                    compositor->setMinimized(event.window.event == SDL_WINDOWEVENT_MINIMIZED);
                    sendWindowState();
                    break;
                case SDL_WINDOWEVENT_SHOWN:
                case SDL_WINDOWEVENT_EXPOSED:
                case SDL_WINDOWEVENT_SIZE_CHANGED:
                    compositor->requestRedraw();
                    break;
                }
                break;

            case SDL_KEYDOWN:
            case SDL_KEYUP:
                // Window shortcuts act on this window. The mouse mode shortcut
                // is swallowed: sides receive relative mouse input only.
                // Other shortcuts (statistics overlay, ...) go to the side.
                if (isShortcut(event.key.keysym)) {
                    const SDL_Scancode code = event.key.keysym.scancode;
                    if (code == SDL_SCANCODE_Q || code == SDL_SCANCODE_Z || code == SDL_SCANCODE_X ||
                            code == SDL_SCANCODE_D || code == SDL_SCANCODE_M) {
                        if (event.type == SDL_KEYDOWN && !event.key.repeat) {
                            if (code == SDL_SCANCODE_Q) {
                                requestQuit();
                            }
                            else if (code == SDL_SCANCODE_Z) {
                                setCapture(!m_Captured);
                            }
                            else if (code == SDL_SCANCODE_X) {
                                const bool fullScreen = SDL_GetWindowFlags(m_Window) & SDL_WINDOW_FULLSCREEN;
                                SDL_SetWindowFullscreen(m_Window, fullScreen ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
                            }
                            else if (code == SDL_SCANCODE_D) {
                                setCapture(false);
                                SDL_MinimizeWindow(m_Window);
                            }
                        }
                        break;
                    }
                }
                forward(event);
                break;

            case SDL_MOUSEBUTTONDOWN:
            case SDL_MOUSEBUTTONUP:
                if (event.button.which == SDL_TOUCH_MOUSEID) {
                    break;
                }
                if (!m_Captured) {
                    // A click into the window captures the mouse (on release,
                    // so the host never sees half a click)
                    if (event.type == SDL_MOUSEBUTTONUP && event.button.button == SDL_BUTTON_LEFT) {
                        setCapture(true);
                    }
                    break;
                }
                forward(event);
                break;

            case SDL_MOUSEMOTION:
                if (event.motion.which != SDL_TOUCH_MOUSEID) {
                    forward(event);
                }
                break;

            case SDL_MOUSEWHEEL:
                if (event.wheel.which != SDL_TOUCH_MOUSEID) {
                    forward(event);
                }
                break;
            }
        }

        setCapture(false);
        SDL_ShowCursor(SDL_ENABLE);
        SDL_EnableScreenSaver();

        // Normally the children have exited by now; make sure of it
        auto quit = makeMessage<QuitMsg>(MsgType::Quit);
        for (int i = 0; i < kSideCount; i++) {
            compositor->sendToChild((Side)i, &quit, sizeof(quit));
        }
    }

    // Give streams time to stop cleanly, then insist
    for (int signal : { 0, SIGTERM, SIGKILL }) {
        if (signal != 0) {
            for (pid_t pid : pids) {
                if (pid > 0) {
                    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Split screen: sending signal %d to %d", signal, (int)pid);
                    kill(pid, signal);
                }
            }
        }
        const Uint32 deadline = SDL_GetTicks() + (signal == 0 ? 10000 : 3000);
        while ((pids[0] > 0 || pids[1] > 0) && !SDL_TICKS_PASSED(SDL_GetTicks(), deadline)) {
            reap(pids[0]);
            reap(pids[1]);
            SDL_Delay(20);
        }
        if (pids[0] <= 0 && pids[1] <= 0) {
            break;
        }
    }

    compositor->stop();
    if (error.isEmpty()) {
        QStringList failures;
        for (int i = 0; i < kSideCount; i++) {
            const QString failure = compositor->failureText((Side)i);
            if (!failure.isEmpty()) {
                failures.append(QString("%1 (%2): %3").arg(sideLabel(m_Config.layout, (Side)i),
                                                          m_Config.sides[i].hostName, failure));
            }
        }
        error = failures.join("\n\n");
    }

    compositor.reset();
    m_Compositor = nullptr;
    SDL_DestroyWindow(m_Window);
    m_Window = nullptr;
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    return error;
}

}
