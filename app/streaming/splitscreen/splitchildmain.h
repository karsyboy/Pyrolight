#pragma once

class StreamingPreferences;

namespace CliStartStream {
class Launcher;
}

namespace SplitScreen {

// Settings a split-screen child always streams with, applied over the user's
// profile and the command line: the parent owns presentation, so the child
// renders unpaced SDR frames for a hidden window and sends relative mouse
// input (the parent captures the mouse in its own window).
void applyChildPreferences(StreamingPreferences* preferences);

// Runs `launcher` without a Qt window, reporting progress and errors to the
// parent. The Qt event loop exits when the stream ends or fails.
void startChildStream(CliStartStream::Launcher* launcher);

}
