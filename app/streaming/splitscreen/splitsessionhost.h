#pragma once

#include "splitlayout.h"

#include <SDL.h>

#include <QRect>
#include <QString>
#include <QStringList>

#include <sys/types.h>

namespace SplitScreen {

class Compositor;

struct SideConfig {
    // Anything `pyrolight stream` accepts: UUID, name or address
    QString hostUuid;
    QString hostName;
    // The app by ID, or by name when appId is 0
    int appId = 0;
    QString appName;
    // SDL device paths of the gamepads this side controls
    QStringList gamepadPaths;
    // Independent codec override (empty: the shared profile's codec)
    QString videoCodec;
};

struct SessionConfig {
    Layout layout = Layout::Vertical;
    SideConfig sides[kSideCount];
    // The side keyboard and mouse control, or -1 for neither
    int keyboardMouseSide = -1;
    // Both sides use the same profile, resolution, FPS and combined video budget.
    QString profileId;
    int streamWidth = 0;
    int streamHeight = 0;
    int fps = 0;
    int combinedBitrateKbps = 0;
    // Geometry of the screen to open the window on (the Qt UI's screen)
    QRect screenGeometry;
};

// Runs one split-screen session to completion on the calling (GUI) thread:
// a full-screen window composited by Compositor, one child Pyrolight process
// per side, and keyboard, mouse and window focus forwarded to the children.
// Like Session::exec(), it pumps SDL rather than Qt until it returns.
//
// Keyboard shortcuts in the window:
//   Ctrl+Alt+Shift+Q  end both streams
//   Ctrl+Alt+Shift+Z  release or recapture the mouse
//   Ctrl+Alt+Shift+X  toggle full screen
//   Ctrl+Alt+Shift+D  minimize
// Other shortcuts go to the side with keyboard and mouse, except mouse mode
// (Ctrl+Alt+Shift+M): sides only take relative mouse input.
class SessionHost {
public:
    explicit SessionHost(const SessionConfig& config);

    // Returns user-facing error text, empty if both sides ended normally.
    QString run();

    // True while run() is in progress (SIGINT/SIGTERM handling asks a running
    // session to end with an SDL quit event).
    static bool isActive();

private:
    pid_t spawnChild(Side side, int fd, const QByteArray& deviceUuidHex);
    void setCapture(bool active);

    SessionConfig m_Config;
    SDL_Window* m_Window = nullptr;
    Compositor* m_Compositor = nullptr;
    bool m_Captured = false;
};

}
