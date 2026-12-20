# Split screen

Split screen streams two hosts at once in one window, each on its own half,
with each player's controls going only to their side. It is Linux-only and needs
the Vulkan renderer (libplacebo); it works on native Wayland, X11 and Gamescope
(Steam Deck Game Mode).

## Design

`moonlight-common-c` holds one connection per process (global state), and
`Session` assumes it is the only stream (`Session::get()`). Split screen
therefore runs each side as its own Pyrolight process and composites their
video in a third:

| Process | Role |
| --- | --- |
| Parent (the GUI, or `pyrolight splitscreen`) | Full-screen SDL window, Vulkan compositor, keyboard/mouse/focus forwarding, child lifecycle |
| Child, one per side | An ordinary `pyrolight stream` with a hidden window: connects, decodes, plays audio, reads its own gamepads, renders into shared images |

| Path | Responsibility |
| --- | --- |
| `app/streaming/splitscreen/splitprotocol.*` | Parent/child messages over one `SOCK_SEQPACKET` socket per child |
| `app/streaming/splitscreen/splitlayout.h` | Halves, divider, side stream size and aspect fitting (pure; unit-tested) |
| `app/streaming/splitscreen/splitsharedimage.*` | RGBA8 Vulkan images in opaque-fd external memory, wrapped as `pl_tex` |
| `app/streaming/splitscreen/splitchild.*`, `splitchildmain.*` | Child link (socket, buffer ownership, injected SDL events) and headless launch |
| `app/streaming/splitscreen/splitframeexporter.*` | Child render path: render into a free shared image and publish it |
| `app/streaming/splitscreen/splitcompositor.*` | Parent swapchain, imports, composition, status text |
| `app/streaming/splitscreen/splitsessionhost.*` | Parent window, child spawn and shutdown, input forwarding |
| `app/gui/splitscreenmanager.*`, `app/gui/SplitScreen*.qml` | Setup view: layout, PC, app and streaming profile per side, control assignment |
| `app/gui/sdlgamepadkeynavigation.*` | Menu navigation for the setup view; reports which gamepad pressed L1/R1 and rumbles it |

### Children

The parent spawns `pyrolight stream <host> <app> --resolution WxH [options]`
with its socket on descriptor 3 and these variables (other descriptors are
closed):

| Variable | Meaning |
| --- | --- |
| `PYROLIGHT_SPLIT_FD` | `3`; marks the process as a split-screen child |
| `PYROLIGHT_SPLIT_SIDE` | `0` (left/top) or `1` (right/bottom); also tags log lines `[split0]`/`[split1]` |
| `PYROLIGHT_SPLIT_DEVICE_UUID` | The compositor's `VkPhysicalDeviceIDProperties::deviceUUID` (hex) |
| `PYROLIGHT_SPLIT_GAMEPADS` | Newline-separated SDL device paths of this side's gamepads |
| `PYROLIGHT_SPLIT_PROFILE` | The streaming profile ID this side uses (absent: the active profile) |

A side streams with its own streaming profile. The child loads it with
`StreamingPreferences::loadProfileForStream()` before its command-line options
apply: in memory only, without activating it, and with `save()` disabled, so the
stored profiles never change. The parent saves pending preference edits before
starting the children, which read the profiles from storage.

A child shows no Qt window and reports progress and errors to the parent
instead. It always streams windowed, SDR, with V-Sync, frame pacing and VRR off
(the parent presents) and relative mouse input (`applyChildPreferences()`). Its
SDL window is created hidden; the child link reports it shown, which creates the
decoder as usual. It never outlives the parent (`PR_SET_PDEATHSIG`, and socket
EOF ends the stream).

### Frames

Each side's stream resolution is its profile's resolution cut in half along the
divider (width for side by side, height for top and bottom),
rounded down to even dimensions. The child renders at that size and the parent
scales it into its half, preserving the aspect ratio (a mismatch under 1%, from
the divider, is stretched instead of letterboxed).

Each side requests its own video bitrate. With automatic bitrate enabled in
its profile, the client runs the normal codec bitrate calculator using that
side's reduced resolution, requested FPS and chroma setting (SDR). PyroWave's
default scales its bytes per frame with pixel count from 400,000 bytes at 4K
4:2:0 SDR, adds 20% for 4:4:4, and multiplies by FPS. Standard codecs use the
client's existing resolution table and frame-rate scaling. For example, a
1920x1080, 60 FPS, 4:2:0 profile split side by side requests 24 Mbps with PyroWave
or 11 Mbps with H.264. A manual bitrate is used exactly as stored in its profile.
An explicit CLI `--bitrate` overrides both sides.

The setup shows each side's video target and whether it uses automatic or
manual bitrate, plus the sum of both targets. Audio, FEC and transport overhead
are additional. Host capability negotiation can adjust the requested bitrate
when 4:4:4 is unavailable.

- In a child, `PlVkRenderer` has no surface or swapchain. Its device must match
  the parent's UUID and enable `VK_KHR_external_memory_fd`. The FFmpeg path
  accepts only a Vulkan frontend in a child; PyroWave already renders through
  `PlVkRenderer`.
- The child creates four shared images (opaque-fd memory, dedicated
  allocation, optimal tiling) and sends their descriptors and creation
  parameters once (`Buffers`, with a generation number). The parent creates
  images with identical parameters over the same memory. libplacebo's own
  DMA-BUF export carries no DRM modifier, so it is not used.
- Per frame the child takes a buffer it owns, renders into it (overlays
  included), hands it to `VK_QUEUE_FAMILY_EXTERNAL` in `VK_IMAGE_LAYOUT_GENERAL`
  with `pl_vulkan_hold_ex`, waits for the GPU and sends `Frame`. Without a free
  buffer the frame is dropped.
- The parent keeps the newest frame per side. Replacing an unshown frame
  returns it at once; replacing a shown one holds it on the parent's queue and
  returns it (`Release`) once a timeline semaphore says the GPU is done.
- The compositor prefers Mailbox presentation (FIFO otherwise). It clears the
  window to black and draws each side with `pl_render_image` into its half,
  leaving the divider as an unlit gap, and status text (SDL_ttf) on sides
  without video. It does not draw while minimized.
- Nothing static stays lit, for OLED panels: the divider and letterboxing are
  pure black (0,0,0), and a side that ended or failed shows why for 20 seconds,
  then goes black.

### Input

- **Gamepads** are assigned in the setup view by SDL device path:
  `SdlGamepadKeyNavigation` keeps navigating the menu and reports L1/R1 with
  the pressing gamepad's path. Each child
  opens only its own (`SdlInputHandler`'s device filter and attached-gamepad
  mask), so the other side never touches their lights, rumble or HIDAPI state,
  and each host sees its players from slot 0. Assign gamepads before starting:
  one connected later is ignored by both sides.
- **Keyboard and mouse** can be assigned to one side. The parent captures the
  mouse in its window and forwards keyboard, mouse button, wheel and relative
  motion events; the child injects them as SDL events for its hidden window,
  and treats the parent's capture state as its own.
- **Window state:** the parent forwards focus and minimize, which the child
  injects as SDL window events, so focus-dependent behavior (mute on focus
  loss, Gaming Mode input ownership) follows the visible window.
- **Shortcuts** in the window: Ctrl+Alt+Shift+Q ends both streams, +Z releases
  or recaptures the mouse, +X toggles full screen, +D minimizes; +M is ignored
  (relative mouse only). Others, such as the statistics overlay (+S), go to
  the keyboard side. Each player ends their own stream with
  Start+Select+L1+R1.

### Lifecycle

The session ends when both sides have ended, after showing the final status for
a few seconds, or on Ctrl+Alt+Shift+Q, SIGINT or SIGTERM (sides get `Quit` and
stop their streams; stragglers get SIGTERM after 10 s, then SIGKILL). A side that
exits without reporting how it ended crashed, unless the user quit, and is shown
and reported as failed. Failures return to the setup view as an error dialog
(GUI) or stderr and exit status 1 (`splitscreen`).

Children are spawned with `posix_spawn` from `QCoreApplication::applicationFilePath()`
and inherit the environment, so in the AppImage they use the mounted payload and
the libraries AppRun selected.

### Setup view

One screen, built for a controller and usable with keyboard and mouse:

| Input | Action |
| --- | --- |
| D-pad, left stick, arrow keys | Move the highlight through a fixed grid: layout, PC, app and profile rows (one column per side), each side's controls, unassigned controls, Back and Start |
| A, Enter | Choose: open a list (PC, app, profile), cycle a control's side, press a button |
| B, Escape | Close a list, or leave the view |
| Start, Y | Start split screen |
| L1 / R1 on a gamepad | Move that gamepad to the first / second side (it rumbles) |

Both side cards always sit side by side; with **Top and bottom** they are
labelled Top and Bottom. The highlight follows a control that changes side. The
choices of PC, app and profile per side, the layout and the keyboard and mouse
side are remembered.

## Command line

```sh
pyrolight splitscreen <host1> <app1> <host2> <app2> [--layout side-by-side|top-bottom] \
  [--keyboard-mouse first|second|none] [--first-profile NAME] [--second-profile NAME] \
  [--resolution WxH] [--fps N] [--bitrate KBPS] [--video-codec CODEC]
```

Hosts and apps are given as for `stream`, profiles by name or ID (default: the
active profile). `--resolution` replaces both profiles' resolution before it is
cut in half; `--fps`, `--bitrate` and `--video-codec` apply to both sides.
Gamepads are assigned in connection order: first to the first side, second to
the second, and so on.

## Limits

- Linux only, and both halves share one GPU (the compositor's).
- SDR only: HDR streams are not requested and HDR input would be tone-mapped.
- No VRR; the parent presents at the display's refresh rate.
- Relative mouse only (no absolute/remote-desktop mouse mode); keyboard and
  mouse control one side.
- Both sides' audio plays at once.
- Each host must be a different PC (a host streams one session at a time).
- Switching apps on a host needs a confirmation the split window cannot ask
  for: quit the running app first.

## Validation

- `split-screen` in `tests/` covers the geometry and the socket protocol,
  including descriptor passing and rejection of malformed messages.
- The streaming-preferences Qt test covers split-screen profile isolation and
  automatic, manual and explicit CLI bitrate selection.
- The QML handoff test runs the real setup view with simulated navigation and
  session services. It checks that controller assignments survive navigation
  shutdown and that devices are refreshed after the stream. Run with Qt Quick
  Test and the Qt Quick Controls modules installed:

  ```sh
  QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software \
    "$(qtpaths6 --query QT_INSTALL_BINS)/qmltestrunner" \
    -input tests/fixtures/split-screen-ui/tst_handoff.qml \
    -import tests/fixtures/split-screen-ui/imports
  ```

- The end-to-end harness (`Pyrowave/e2e/split.sh`) runs two Pyroshine hosts in
  separate network namespaces and a headless KWin client; see its README.
- Not covered by automation: real gamepads (assignment and per-side routing),
  Gamescope/Steam Deck Game Mode input ownership, multi-GPU systems, NVIDIA
  and Intel drivers.
