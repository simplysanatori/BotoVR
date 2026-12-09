# Boto VR on PC VR

My notes on the PC VR build: Linux x86_64 first, Windows x64 second. SteamVR, Monado or any other
OpenXR runtime on a desktop, with a Quest 3 over Steam Link, Virtual Desktop or ALVR, an XR Elite,
an Index, wired or streamed. The Steam Frame build is the same code and stays as it was.

## Status

- Linux x86_64: builds, all 1958 unit tests pass, runs against a simulated runtime (below). Never
  run with a real headset yet.
- Windows x64: a CMake set-up and a CI job (`.github/workflows/pcvr.yml`). Not compiled yet.
- Packaging: `scripts/pcvr/package-linux.sh` (AppImage and tarball), the Windows zip in CI. Neither
  has run yet.

## The switch

`BOTOVR_PC` (CMake) is on for every build but the Frame's (Linux arm64) and Android. Its define is
only added when it is on, so the Frame's compile lines don't change. The controls are picked at run
time from the interaction profile (`VideoCommon/VR/ControllerScheme.h`).

What it changes on a PC:

- The headset follows the OpenXR session's focus, as upstream, not the app window's. Clicking
  another desktop window doesn't hold the picture.
- Background Input is on by default, so the VR controllers keep working then too. Keyboards still
  need the window focused.
- The fixed controller in the mapping windows is called VR Controllers.
- No flat-mode laser reminder (that's the Frame's desktop laser).
- Windows: `BotoVR.exe` with Boto VR's icon, user data in `%APPDATA%\BotoVR` (or
  `Documents\BotoVR` if it exists), registry key `Software\BotoVR`. Never Dolphin's folder.

## Frame-only things

| What | On a PC |
|---|---|
| Frame controller profile (`XR_VALVE_frame_controller_interaction`) | only asked for when the runtime has it |
| Touch, Index, Vive Focus 3 / XR Elite, simple controller | suggested bindings; Focus 3 only when the runtime has its extension (not in the Frame's build); the scheme adapter turns them into the Frame's layout |
| Game Mode windows, Theater docking (`vrcmd`) | only under gamescope with the arm64 `vrcmd`: off on a PC |
| Flat-mode laser reminder | not shown |
| App window focus gates the headset | session focus instead |
| `scripts/boto-vr` (arm64 runtime JSON, Frame paths) | not used; the loader finds the active runtime |
| Desktop mirror | still forced off, Qt option hidden (as on the Frame) |
| Mapping windows locked to the OpenXR device | still locked; the device falls back to the first SDL gamepad when no VR controller is there, so flat play works with a pad |
| Profiles named `Steam Frame ...` | still those names; they fit every controller once the adapter maps it |
| Audio spatialization quirk | SteamOS only |
| Problem report sending | only builds with a DSN (`compile-cross-sdk.sh`): no Send Report on PC |
| Core pinning, performance hint | off by default, generic |

## Build on Linux

```bash
git submodule update --init --recursive   # Qt and FFmpeg-bin are only for Windows
scripts/pcvr/build-linux.sh               # state/build-pcvr-x86_64, -j4, nice
state/build-pcvr-x86_64/Binaries/botovr
```

It needs CMake, Ninja, a C++23 compiler, Qt 6 (Widgets, Svg) and the X11, Wayland, udev, evdev,
ALSA/Pulse and FFmpeg development files. Everything else comes from Externals
(`USE_SYSTEM_LIBS=OFF`): Arch's fmt 12 doesn't build. `LINUX_LOCAL_DEV=ON` makes it relocatable:
`Sys/` sits beside the program. Unit tests:

```bash
cmake --build state/build-pcvr-x86_64 --target tests -j4
QT_QPA_PLATFORM=offscreen state/build-pcvr-x86_64/Binaries/Tests/tests
```

`scripts/compile.sh native` (the Ubuntu container) is the other way; its image has to be built
first.

## Packages

- Linux: `botovr-<ver>-linux-x86_64.AppImage` and `botovr-<ver>-linux-x86_64.tar.gz` (the same
  AppDir: run `AppRun` or `usr/bin/botovr`). Qt and the libraries are bundled by linuxdeploy; the
  OpenXR loader is linked in and uses the system's active runtime. Built on Ubuntu 24.04 with Qt 6.8,
  so glibc 2.39 or newer.
- Windows: `botovr-<ver>-windows-x64.zip`, `BotoVR.exe` with Qt, `Sys` and the licences. Qt is
  Externals/Qt (6.8.3), as dolphinXR builds it.
- No Steam entry on PC: start it from the desktop, then put the headset on.
- Updates: a versioned CI build is a release build and checks GitHub once a day. The AppImage replaces itself when
  Boto VR closes, if its folder is writable. Windows and the tarball open the release page: the Windows build hasn't
  run yet, so I didn't want a self-replacing exe nobody has tried.

## Simulated runtime

There is no headset on my desktop. I run it against Azahar VR's `tools/xrmock` (a mock OpenXR
runtime, Vulkan), built outside this repository with one local change: it also offers
`XR_KHR_vulkan_enable`, which Boto VR uses (it makes its own Vulkan device). `MOCK_XR_PROFILE`
picks the controllers (`oculus/touch_controller`, `valve/index_controller`,
`htc/vive_focus3_controller`).

What it showed (Metroid Prime, Stereoscopic 3D, 2026-12-08):

- With each of the three, Boto VR suggests the bindings, attaches to that profile and submits two
  quad layers every frame for the whole run. The pictures are the game's. Immersive (Touch): one
  projection layer every frame.
- Touch: the left Menu pressed starts the game (title to Main Menu).
- Index: both stick clicks held a second open the VR menu. Focus 3: the left Menu held does too.
  A short press (Start) on these two isn't tested yet.
- Stop with the session running or after the runtime ended it: closes in a second or two.

Run it under Xvfb with a scratch user folder, and turn Confirm on Stop off, or a stop waits on the
dialog nobody sees.

## Needs a real headset

- SteamVR on Linux with any headset: the picture, the session focus change, the controllers.
- Quest 3 over Steam Link, Virtual Desktop and ALVR: extensions differ, check the log's runtime and
  extension lines.
- XR Elite over VIVE Streaming or SteamVR: the Focus 3 profile, squeeze/value or squeeze/click.
- Index: Menu is both stick clicks (SteamVR keeps the system button). Check it feels right.
- Windows: everything, starting with whether it compiles.
