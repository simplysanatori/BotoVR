# Boto VR on standalone headsets

Meta Quest (2, 3, 3S, Pro) first, then the VIVE XR Elite. One APK for both: the `quest` flavour of
`Source/Android`, arm64-v8a, OpenXR through the Khronos loader, Vulkan.

## Where it is

- The APK builds on my desktop and in CI (`.github/workflows/android.yml`, unsigned).
- Everything below "needs a headset" is untested by me.
- Package `io.github.simplysanatori.botovr` (`.debug` on a debug build), name Boto VR, the boto
  tile as its icon. Azahar VR uses `org.azaharvr.quest` for both headsets; I kept mine apart.

## Build

```
Source/Android/build-botovr.sh            # debug, signed with the debug key
Source/Android/build-botovr.sh release    # unsigned; I sign it myself
```

It wants `~/Android/Sdk` with `platforms;android-37.0`, `build-tools;36.0.0` and NDK r28c
(`ndk;28.2.13676358`) and a JDK 17 or 21 (`~/Android/jdk-21` if JAVA_HOME is not set). Dolphin uses
NDK r30, which I haven't tried here yet. It runs at nice 19 with four compiles at once
(`NATIVE_JOBS`). The APK lands in `Source/Android/app/build/outputs/apk/quest/`.

No release key anywhere in the repo or on GitHub.

The release build type checks GitHub for updates (`BOTOVR_RELEASE_BUILD=ON`); debug builds don't. Android only installs an
update signed with the same key, so every release APK has to be signed with mine, then renamed
`botovr-<ver>-quest.apk` and summed with `scripts/release/make-sums.sh`. On the XR Elite it only says where to copy the APK.

## What it does

- The app opens in VR on the VR menu's Games tab (`VrHomeActivity`, `VideoCommon/VR/VRHome.cpp`,
  `Source/Android/jni/VRHome.cpp`). No 2D game list: it is not a launcher in this flavour.
- The rail has only Games there. Choosing a game starts it with no question; when it stops, the
  home comes back.
- In a game the Games tab starts another one, as on the Frame.
- Add Folder uses the menu's folder browser. Its places on Android are the shared storage
  (`/storage/emulated/0`) and any card or drive under `/storage`.
- With no folder yet, the app's own `Android/data/<package>/files/Games` is added, so a PC can
  copy games there over USB.
- On Meta's headsets it asks once for All Files Access (the browser reads by path). HTC's
  settings have no page for it, so on the XR Elite it doesn't ask and the Games folder above is
  the way in.
- Covers: the downloads (Box, Title, Snap, Download Thumbnails) work as on the PC. My own cover
  can be a PNG or a JPEG.
- 7z and rar mods unpack with libarchive, built in (`Externals/libarchive`), as on Windows; Linux has bsdtar.
- Eye tracking (`XR_EXT_eye_gaze_interaction`) as on the Frame: Gaze-Dim Secondary Screen, and
  Foveated Rendering where the GPU takes a shading rate image (the log says so at a game's start);
  fixed foveation otherwise. Only on a Quest Pro, where the home asks for it once.
- No Frame Generation, so its rows and Import Lossless.dll are not in the menu.
- After a crash the home asks once whether to save a report, from the record the app wrote as it
  ended (`Common/CrashRecord.cpp`).
- Load/ and Cache/ get a `.nomedia`, so Android's media scanner leaves texture packs alone.
- Meta's runtime says 32 composition layers and drops frames above 16, so Android caps it at 16.
- Controllers start with the Frame's profiles (`Data/Sys/Profiles/*/Steam Frame*.ini`): every
  headset's controllers reach the game as the Frame's (the table below).

## Controllers

`VideoCommon/VR/ControllerScheme.h` turns Touch (Quest 3/3S, Touch Plus, Quest 2), Focus 3 (XR
Elite) and Index into the Frame's controller right after the OpenXR actions are read. The pad
device, the profiles and the Frame's combinations stay as they are. The Frame's own controller
goes through untouched. PC VR uses the same code.

| On the headset's controllers | Frame button it becomes | In a game (Frame profiles) |
| --- | --- | --- |
| Right A | A | GameCube B |
| Right B | B | GameCube A |
| Left X (Index: left A) | X | GameCube Y |
| Left Y (Index: left B) | Y | GameCube X |
| Left Menu (and right Menu where there is one) | Menu | Start; held 1 s the VR menu |
| Both stick clicks held 1 s | Menu held | The VR menu |
| Right grip | Right bumper | GameCube Z |
| Left grip | Left bumper | |
| Triggers | Triggers | L and R |
| R3 pressed briefly | View, briefly | The game's View button. Never stops the game |
| R3 held 1 s | R3 held | Reset the screen or view |
| L3 pressed briefly | | The left stick is the D-Pad until the next L3 press |
| L3 held 1 s | L3 held | Immersive Mode on or off |
| Menu, then right grip | View, then right bumper | Quick Save, when I let go of the grip |
| Menu, then left grip held 0.5 s | View, then left bumper | Quick Load |
| Menu, then right trigger | View, then right trigger | Fast Forward on or off |

With the VR menu open the grips stay grips, as on the Frame (moving the screen, the menu).

Index has no Menu binding: SteamVR keeps the system button. On Index the VR menu is only both
stick clicks held 1 s.

Touch gets the Frame's layout by position, so GameCube A is the upper right button (B).

Stop the Game is in the VR menu; View held 1.5 s can't happen on these controllers.

## XR Elite

- `XR_HTC_vive_focus3_controller_interaction` is asked for when the runtime has it (not in the
  Frame's build): X, Y and Menu on the left, A and B on the right, grips, triggers, sticks.
- The manifest has `com.htc.intent.category.VRAPP` and the `com.htc.vr.content.*` 6DoF meta-data
  next to Meta's `com.oculus.intent.category.VR` and the Khronos `IMMERSIVE_HMD` category.
- No All Files Access question (Azahar VR issue 6): games go in the app's Games folder.
- One APK for both, where Azahar VR makes an XR Elite one of its own: that one has headtracking
  `required="false"` and no `com.oculus` entries. Sideloading doesn't check either; HTC's store
  might. If it refuses, a second flavour is the way.

## Needs a headset

- The home starts, shows the Games tab and the beams follow both controllers.
- Taking the headset off and putting it back on: the home starts again once if the runtime
  stopped its session; a second stop closes the app.
- Add Folder, the All Files Access question, the Games folder on both headsets.
- Starting a game from the home, and the home coming back after Stop the Game.
- Starting another game from a game, also from GameCube to N64 or Wii U and back.
- The whole controller table on Touch and on the XR Elite, haptics, the grip/bumper split.
- 16 layers on Meta: no dropped frames with toasts and the menu up.
- Cover downloads over Wi-Fi.
- A crash's record on a device; I only ran it in an emulated arm64 process.
- Eye tracking on a Quest Pro, and whether its GPU takes the shading rate image. HTC's eye tracker
  for the XR Elite is not used.
