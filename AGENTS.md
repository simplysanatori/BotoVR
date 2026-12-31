# Repository guidance

- This is a CMake-based Dolphin/OpenXR fork. Native Steam Frame (AArch64) builds
  use `scripts/compile-cross-sdk.sh`; the maintained build/deploy workflow and
  local SDK details are in `docs/build-runbook.md`. Flatpak files under
  `legacy/flatpak/` are archived, not the active Frame workflow.
- Recent `openxr-work` changes focus on Steam Frame OpenXR presentation and input.
  `OpenXRPresentationMode` (Vulkan, Immersive, StereoScreen, or legacy settings)
  is resolved in `VideoCommon/VideoConfig.cpp`; keep its config/UI and backend
  paths in sync. StereoScreen reuses the SBS presenter path but submits separate
  OpenXR quad layers; its shared submission/pose logic is in `VideoCommon/Present.*`
  and `VideoCommon/VR/OpenXRManager.*`, with swapchain work in video backends.
  OpenXR reference-space events are polled on the XR pacing thread; flat-screen pose
  invalidation is deferred until `LocateViews` refreshes the video-thread view snapshot.
  Preserve this ordering and the cache synchronization when changing recenter behavior.
- Config defaults are declared in `Source/Core/Core/Config/GraphicsSettings.cpp`;
  the VR mode is `GFX_VR_PRESENTATION_MODE` (`Graphics.VR.PresentationMode`). Keep
  its choices aligned with `DolphinQt/Config/VRConfigWidget.cpp` and
  `DolphinQt/Settings/VRPane.cpp`; runtime mode resolution is in
  `VideoCommon/VideoConfig.cpp`.
- The VR UI (menu, toasts, beams, moving the screen, save-state pages) is
  `VideoCommon/VR/FrameUI/`, from Azahar for Frame. `VrUi` lives and runs on the XR pacing
  thread only; uploads come before `m_video_handoff_mutex`, anything for other threads is a
  host job, and `PadFilter` takes the VR controls out of the controllers before
  `OpenXRInputState::SetControllers`. The screen has one placement (`GetScreenQuad`). The
  settings page (`VRPane`) and the menu use the same names. `Core/Autosave.*` has the
  autosave rules; unit tests are `VRFrameUITest`.
- The VR menu's Games tab: `DolphinQt/VRGames.*` publishes the Qt list as a `GamesSnapshot` (`UICommon/VRGames.*` makes it;
  `Config/VRGames.ini` has favourites, last played and cover choices) through `FrameUI/GamesHost.*`; the menu asks the host to
  play, which stops the running game and boots the next in `MainWindow::PlayFromVR`. Covers are loaded on the draw thread,
  and folders are read there (`FileList.*`).
  Nothing is done for it while the tab is closed. Tests are `VRGamesTest`.
- Display modes are called Stereoscopic 3D and Immersive. There is no Display row (Azahar VR's layout):
  the Immersive section's first row, Immersive Mode (a switch), is `GFX_VR_PRESENTATION_MODE`, On
  Immersive and Off StereoScreen; in Qt it is Off/On in the Immersive group, and Flat (`Vulkan`) is a
  check box at the top of the VR page. L3 held 1 s toggles it (`L3SwitchesDisplay`, "L3 Switches
  Immersive Mode"). "Flat" only ever means the desktop window. 3D Depth (`GFX_VR_SCREEN_DEPTH`) is a
  percentage of natural 3D: the shift at infinity is eye distance / screen width
  (`ScreenPlacement.h` `NaturalShift`), so it follows the headset's IPD and the screen's size. At 0
  (`Config::IsVRScreenDepthOff`) it is Off, plain 2D: `ScreenEyeShifts`/`HudEyeShifts` move neither
  eye, `VideoConfig` turns HUD Depth and Window Parallax off for the video, and the menu greys out
  Convergence, HUD Depth and Window Parallax. Both eyes are still drawn (the EFB keeps two layers).
- Mods, patches, cheats and texture packs are `Core/GameMods/` (the catalogue is
  github.com/simplysanatori/gc-wii-game-fixes, shipped in `Data/Sys/GameMods/`). The VR menu's Mods
  tab and the Qt Mods page are its only users. `SetEnabled`/`Remove` read and write files: never call
  them on the XR pacing thread. Tests: `GameModsTest` (two need the Sys folder).
- Packs (`GameMods/Packs.*`, ported from KartFrame's kartframe-mods) are the catalogue's
  `native.botovr` block: a row with editions over riivolution entries (Deluxe X), Add from File, and
  Retro Rewind's own feed (update.rwfc.net) for its install and updates. What was chosen and
  installed is `<User>/GameMods/Packs/<id>.json`. The bundled block stays when the fetched catalogue
  has none. `CheckUpdatesAsync` asks the feed only when Retro Rewind is installed, at most every
  10 minutes; `GetSerial` tells the lists to reload. Tests: `GameModsPacksTest`; its `FeedEndToEnd`
  runs against a local web server with `BOTOVR_MODS_TEST_URL` and `BOTOVR_MODS_E2E_DIR` (test builds only).
- The controller diagrams (`FrameUI/PadArt.*`) are line drawings in the look of Azahar for Frame's help; the
  Wii Remote's and Nunchuk's places are measured from photos.
- Immersive draws at the Internal Resolution setting plus two steps, up to the scale that covers the eye image; Dynamic
  Resolution may lower it to the setting. Its GPU time is a fence-only submit after the last eye, waited on by a thread
  with no lock held.
- The VR menu's settings are one table, `FrameUI/MenuSettings.*`; per-game values are written by
  `Core/GameSettingScope.*` as host jobs, and a Wii game's controller by `Core/VRWiiController.*`.
- Screen Curve: the video thread publishes quads; they become cylinder layers as they are submitted.
- Performance switches are `VideoCommon/VR/Perf/` and `GFX_VR_*` keys, all off by default: off must stay exactly
  as it was. `VR::Perf` counts on the pacing and video threads; `Consume` runs once a second as a host job
  (`Logs/perf.csv`). Dynamic Resolution keeps the Internal Resolution setting as its floor,
  up to two steps more; `DynamicResolutionController.h` holds its rules (from Azahar for Frame, GPLv3) and
  `UpdateActiveConfig` applies it. `docs/perf-test.example.txt` is the A/B test a running game goes through. Core pinning
  and the performance hint are read at a game start. The GPU-wait switches only matter in games that copy the
  EFB to RAM or read perf queries (not Double Dash, Kirby RTDL or Path of Radiance).
- A dual-core FIFO reset must not run beside the GPU thread: `CommandProcessor` flushes it after reads are turned
  off and before CTRL turns them off, and `ProcessorInterface` waits for the buffer reset. Path of Radiance's own
  GPU watchdog, which halts the game, is patched off in `GFEE01.ini`.
- `UICommon::COVERS_ARE_SHOWN` (`GameCovers.h`) set to false takes away the cover question, the automatic download and
  the "Download Game Covers" check box.
- Box art is `UICommon/GameCovers.*`, cached per game ID in `Cache/GameCovers/`, for the VR UI, from
  libretro-thumbnails only. `MAIN_USE_GAME_COVERS` (off) is the automatic download; covers on disk are used either way.
  A directory the player adds (`Settings::AddPath`, `PathAddedByPlayer`) and games a rescan finds that the game
  cache did not know are counted on the tracker's thread (`GameTracker`); "Download Thumbnails?" is asked once for the
  games lacking a cover (never in a game or batch mode), and `DownloadCovers` fetches them there. The Qt list and Grid View use the games' banners.
- In Game Mode every Qt window is fitted to the main window by `DolphinQt/GameModeWindows.*`
  (`Common/WindowFit.h`). The default style is the dark gray Fusion one.
- Game Mode's window: `DolphinQt/GamepadNavigation.*` is the controller in it (`Common/ListNav.h` has the rules), and
  `DolphinQt/TheaterDock.*` keeps it in SteamVR's theater with `vrcmd`, which is a request to the running SteamVR
  (`[Interface] TheaterDock`, 0 is off). A VR game starts once the window is out of it.
- XR heartbeat (Frame Pacing in the UI) is `GFX_VR_EAGER_HEARTBEAT` (`Graphics.VR.EagerHeartbeat`), declared
  in `GraphicsSettings.cpp` and loaded in `VideoConfig.cpp`. `true` is Eager (submit
  each HMD refresh, reusing the last frame); `false` is Lazy (pace submissions to game
  frames so PC runtime motion smoothing can engage).
- Steam Frame presentation fixes (SMG2, 2026-10-04): the XR pacing loop does not
  wait for new game content after `xrWaitFrame`; that removed a significant source
  of hitching. StereoScreen also batches both Vulkan eye blits, waits once for GPU
  completion, releases both images, then publishes the quad layers. Submitted but
  unfinished eye writes produced conspicuous doubling/stale-image hiccups on Frame;
  the completed-pair handoff resolved them in headset testing at 2x/120 Hz. Keep
  this completion wait even when timeline semaphores are enabled. It trades some
  CPU/GPU overlap for correct image delivery. `PresentBackbuffer` already advances
  frame resources; the stereo submit must not advance them again.
- `m_video_handoff_mutex` excludes `xrEndFrame` from the video's blit/completion/
  release/publish transaction. The previous atomic flag had a check-to-submit race.
  Keep the handoff -> publish/graphics-queue lock order; never take the handoff
  lock while holding either of those other locks. Do not hold the graphics-queue
  lock during the GPU-completion wait.
- Investigation evidence: 16699 XFB copies showed no detected gameplay source,
  GPU-submit, XR display-time reversal, or eye-ID mismatch, while CPU-side handoff
  locking alone did not cure doubling. SteamVR motion smoothing was already
  ForceOff (`motionSmoothingOverride=2`); reprojection counts did not establish
  temporal blending. GPU readbacks accounted for long waits and 1x improved the
  remaining isolated drops. Keep 120 Hz for comparison; refresh-rate mismatch was
  already investigated. Temporary timing/order captures and analyzers were removed
  after the fix. Desktop mirroring is forced off and its Qt options are hidden.
- Frame controller changes span `Common/VR/OpenXRInputState.h`,
  `InputCommon/ControllerInterface/OpenXR/OpenXR.cpp`, Vulkan/OpenXR session setup,
  the Qt mapping UI, and `Data/Sys/Profiles/`. For Frame controllers, Flat Vulkan
  uses SDL/Steam Input; StereoScreen and Immersive VR use OpenXR controller actions.
  Preserve this mode-dependent split. Keep profile defaults and UI/controller
  loading order aligned.
- Open issue (tabled while focusing on StereoScreen): Flat-mode orientation pointing
  through SDL is unresolved. The Frame's `SDL/0/Steam Frame Controllers` provides
  button/axis inputs, but the diagnostic trace found no SDL Accel/Gyro inputs and
  sensor values stayed zero while the user rotated the controller. The captured trace
  did show d-pad, trigger, and stick events, so it did not reproduce total SDL input
  loss. Keep the thumbstick IR fallback; do not assume SDL sensor support.
- Frame audio quirk (2026-10-11): AudioCommon sends stereo through Cubeb/PipeWire;
  SteamOS WirePlumber creates a `spatialize_filter_chain` for output streams when the
  built-in speaker sink is default. `node.stream.enable-spatial-audio` is a global
  setting, and the current policy has no per-application opt-out. Do not change this
  global setting for Boto VR; leave the UI-position spatialization documented as a quirk
  unless Frame exposes a supported per-stream opt-out.
- Boto VR is a Steam Frame-only Dolphin cut; changes may be intentionally more
  aggressive than upstream Dolphin. It is a standalone project. Inspect its data only under
  `~/.config/botovr`, `~/.local/share/botovr` and `~/.cache/botovr`; ignore
  the separate Dolphin installation/config. Legacy INI filenames may remain, but Dolphin
  installation or user-data paths inside its config are suspicious and must not be followed.
- Never modify Frame/SteamOS/SteamVR system or runtime settings as part of Boto VR
  development, testing, or deployment, even for temporary experiments. Treat
  `~/.config/openvr/config/steamvr.vrsettings` and other non-Boto VR settings as
  read-only; keep testing changes within Boto VR's own code, binaries, and config.
- Frame build: from the repository root run
  `INSTALL_PREFIX=/home/steamos/botovr ./scripts/compile-cross-sdk.sh`, then
  `./scripts/deploy-frame.sh frame`. The build uses Podman, installs the AArch64 KDE SDK
  into ignored `state/` via Flatpak when missing, rebuilds the image when
  `Containerfile.cross` changes, and stages to
  `state/stage-frame/`. Its persistent build/cache are
  `state/build-botovr/` and `state/ccache-cross-sdk/`. It configures
  `ENABLE_TESTS=OFF`; this is not a test build.
- Release files use a fresh `STAGE_DIR` with the same Frame cross-SDK build, packaged by
  `scripts/release/make-release.sh` (`botovr-<version>-linux-arm64.tar.gz`, the FrameDrop zip and
  `botovr.framedrop.json`) and checked by `scripts/release/test-release.sh`. The recipe is in
  `docs/build-runbook.md`; do not upload or publish without an explicit request.
- `scripts/compile.sh [native|aarch64] [target...]` is the general container build
  helper; it defaults to `native` and `dolphin-emu`. It uses cached local Podman
  images `botovr-build:amd64` and `botovr-build:arm64` and does not rebuild
  the container environment for each code build. Run `scripts/build-env.sh` for a
  missing image or after changing `Containerfile.build`; normal `compile.sh` builds
  reuse the tagged images and ignored `state/build-*` CMake build directories.
  `state/ccache/` also persists between builds and is wired through CMake compiler
  launchers. Do not clear either cache for normal edits; a changed compiler/image may
  cause one full rebuild, but later builds should be incremental. Use
  `compile-cross-sdk.sh` for the maintained Steam Frame SDK/staging workflow above.
- `scripts/compile.sh aarch64 dolphin-emu` builds an arm64 executable at
  `state/build-aarch64/Binaries/botovr`, but this uses the Ubuntu 26.04 build image
  (glibc 2.43). The Frame has glibc 2.39, so do not copy that raw executable there;
  use `compile-cross-sdk.sh` and its Frame-compatible SDK/staging output instead.
- For binary-only Frame builds, atomically replace
  `~/botovr/bin/botovr` with `state/stage-frame/home/steamos/botovr/bin/botovr`; this is
  the emulator executable launched by `~/botovr/bin/boto-vr` from the Big Picture /
  Gamescope shortcut. Leave `boto-vr` in place. Use `deploy-frame.sh` when staged
  libraries/assets also changed.
  The user promoted the current Frame build to known-good on 2026-10-04 despite
  uncertainty about intermittent controller input and reported performance improvement.
  Preserve `~/botovr/bin/botovr-known-good`; only replace it on explicit user promotion. A
  known-good is only ever made from a Boto VR build: the upgrade from 0.9 drops its
  `~/baiji/bin/baiji-known-good` (it would recreate the old folders) and says so. To restore the Big Picture shortcut to that build, copy it back to `~/botovr/bin/botovr`.
  We cannot test headset controls directly from the development host: collaborate with
  the user on debug runs and retrieve logs over SSH.
- On the Frame, creating `~/.config/botovr/debug-logging` makes the existing
  `boto-vr` shortcut enable verbose Video/OpenXR/Controller Interface (`CI`) logging.
  Retrieve `~/.local/share/botovr/Logs/dolphin.log` and
  `~/.local/share/botovr/Logs/boto-vr-launcher.log` over SSH; remove the marker to
  return to normal logging. Collaborate with the user for headset input tests, then
  inspect the resulting logs.
- The configured SSH alias is `frame`. If it is absent on a development machine,
  ask the user to create it; it makes build transfer and device debugging much easier.
- Steam Frame debugging guidance, especially core-dump access and processing, is at
  <https://partner.steamgames.com/doc/steamhardware/steamframe/debugging>; consult it
  before retrieving or processing Frame crash dumps.
- The deploy script copies Boto VR's files under `~/botovr` on the target. CLI
  smoke tests are documented in `docs/build-runbook.md`; the GUI launcher is
  `boto-vr`.
- For a host Linux VR build, configure with
  `cmake -S . -B Build -DENABLE_VR=ON -DENABLE_VULKAN=ON`, then build with
  `cmake --build Build --target dolphin-emu -j "$(nproc)"`.
- Unit tests are enabled by default in the root CMake configuration, but the
  Frame cross-build disables them. In a test-enabled build, use
  `cmake --build <build-dir> --target unittests`; to run a focused GoogleTest,
  build `tests` and invoke `<build-dir>/Binaries/Tests/tests --gtest_filter=<filter>`.
- `Tools/lint.sh` checks changed/staged source files and requires clang-format
  19.1.
- Before changing submodules, inspect their worktrees and preserve local edits.
  `scripts/fix-submodules.sh` force-checks out the OpenXR revision; the
  runbook marks it for reviewed use on a fresh checkout only.
- Keep build/cache/staging outputs in ignored `state/` and `dist/`. Do not deploy
  or alter unrelated existing Frame binaries, user data, or Steam shortcuts;
  follow the runbook's Boto VR-only paths. Do not publish from this checkout unless
  explicitly requested.
- This project is not particularly worried about linting. Don't worry
  about trying to run clang-format. Nor is there any practical way to
  unit test most of the work this project is doing as it is all UI work.

## External technical references

- [Steam Frame developer setup](https://partner.steamgames.com/doc/steamhardware/steamframe/setup)
  covers Developer Mode, SSH/ADB access, and recommended beta channels; consult it
  when setting up or troubleshooting access to a Frame development headset.
- [Steam Frame OpenXR engine integrations](https://partner.steamgames.com/doc/steamhardware/steamframe/engines)
  collects platform-specific OpenXR integration guidance for supported engines.
  Start here when adapting general OpenXR behavior to the Frame runtime.
- [Steam Frame custom engine integration](https://partner.steamgames.com/doc/steamhardware/steamframe/engines/custom)
  is the more direct reference for applications integrating OpenXR without one of
  the documented game engines; check its runtime and extension guidance for
  Frame-specific requirements.
- [Steam Frame Input](https://partner.steamgames.com/doc/steamhardware/steamframe/input)
  documents the headset's controller/input behavior and is useful when investigating
  controller profiles, bindings, or input expectations on-device.
- [Khronos OpenXR Tutorial](https://openxr-tutorial.com/)
  provides practical, API-level examples of initialization, graphics/swapchains,
  actions, and extensions across platforms; use it for implementation patterns, then
  verify runtime-specific support separately.
- [Khronos OpenXR 1.1 Specification](https://registry.khronos.org/OpenXR/specs/1.1/html/xrspec.html)
  is the normative reference for API semantics, synchronization, and extension behavior;
  consult it when tutorial examples leave behavior ambiguous.
- [Khronos OpenXR SDK Source](https://github.com/KhronosGroup/OpenXR-SDK-Source)
  contains the OpenXR loader and SDK source; use it to investigate loader behavior or
  SDK integration details, not as a substitute for checking extensions exposed by the
  Frame runtime.

## Boto VR

Technical detail moved out of the README. The README is for players and stays short, in Azahar for Frame's layout; the
rest is in `docs/USER_GUIDE.md`, `docs/CONTROLS.md`, `docs/SETTINGS.md` and `docs/CHANGELOG.md`.

- Boto VR is based on thejerf's Baiji (github.com/thejerf/baijiSteamVR), with its history; it is now its own project, kept
  maintained, with features shared with Azahar VR.
- Boto VR (2026-12-08): renamed; program in ~/botovr (binaries `botovr`, `botovr-nogui`, `botovr-tool`, launcher
  `boto-vr`, uninstaller `boto-vr-uninstall`), user data in ~/.config/botovr, ~/.local/share/botovr and
  ~/.cache/botovr. Version 0.9's ~/baiji, ~/.config/baiji, ~/.local/share/baiji and ~/.cache/baiji are moved once by
  `scripts/boto-vr-move-data`, which `scripts/release/install.sh` and `scripts/boto-vr` both run, never over a
  folder that is there (then the old one stays and it is logged). After a move it renames the old main-settings
  sections of the INI files to `[BotoVR.*]` (merging, never over a value) and rewrites path values with an exact
  old-folder prefix; `test-release.sh` covers it. The program itself (Source/ and the built binaries) never names
  the old project; only the migration scripts know the old names. Build and environment variables are `BOTOVR_*`, Podman images
  `botovr-build`/`botovr-cross` (the scripts tag an image under its old name), the Sentry release `botovr@<version>`,
  the developer's DSN `~/.config/botovr-dev/sentry-dsn`.
- Path of Radiance had three causes: a dual-core FIFO reset beside the GPU thread (`ProcessorInterface` waits for
  it), the game's own GPU-hang watchdog (patched off for `GFEE01` only, in `Data/Sys/GameSettings/GFEE01.ini`), and
  CTRL turning the reads off while the GPU thread was mid-command (`FlushGpu` in `CommandProcessor`). Stopping the
  race costs a wait at those two places; it was timed in Path of Radiance only.
- VR / Flat chord (both bumpers, View, Menu; Azahar VR's): `PadFilter` in VR (`vr_flat`, the menu's Switch to Flat),
  `VRModeSwitch::Poll` in Flat (Game Mode), both through `Common/VR/ChordLatch.h` (once per press; after a switch the
  four stay away until all are up, a second into the new mode). Frame controllers only: `PadFilter::SetVrFlatChord(false)`
  for controllers made into the Frame's. Immersive Mode is L3 held 1 s and the menu. The VR menu does not vibrate on
  hover (as Azahar VR); grabbing the screen or stats and Edit Controls still pulse.
- The two screen options of Immersive are defaults, not locks, and bundled game profiles do not replace them.
- Report a Problem is `UICommon/ProblemReport*` (no Qt; the report, the scrubbing, the zip, the sending),
  `Common/CrashRecord` (run marker and fatal signals, in `CrashReports/` of the user folder; installed at program
  start so `MemTools` stays over it) and `DolphinQt/ProblemReportDialog`. The address for **Send Report** is never
  committed: `Tools/report-dsn.sh`, used only by `scripts/compile-cross-sdk.sh`; a build without one has no **Send
  Report**. A release is built with `BOTOVR_RELEASE_BUILD=ON`, and its version is `BOTOVR_VERSION` in `CMakeLists.txt`.
  `BOTOVR_TEST_CRASH=segv|abort|trap|throw` crashes a build with the unit tests (and no release), after `BOTOVR_TEST_CRASH_SECONDS`.
- Update check (`Core/SelfUpdate/`, after Azahar VR's `update_version`, `desktop_update`, `quest_update`, `update_prompt`
  and Android `UpdateInstaller`): only a `BOTOVR_RELEASE_BUILD=ON` build checks (CI's pcvr.yml with a version, the
  Android release build type, the Frame runbook). At most once a day (`check.txt` in `~/.cache/botovr/Update/`), off
  with `Main/General/CheckForUpdates`; one GET of `api.github.com/repos/simplysanatori/BotoVR/releases/latest` with
  `User-Agent: BotoVR`, nothing else sent. The worker thread does the network and the files; VrUi reads
  `SelfUpdate::GetView()` every 250 ms on the menu and queues `Press()` as a Games-tab job. Every package is checked
  against the release's one `SHA256SUMS` (`scripts/release/make-sums.sh`; the file names are the README's). Frame:
  the tarball is unpacked to `Update/stage/release`, and as Boto VR closes `Update/apply.sh` (spawned through
  `systemd-run --user --scope`, else directly) waits for it to exit and runs that `install.sh` with
  `BOTOVR_VR_SKIP_STEAM=1`; no relaunch, and `scripts/boto-vr` waits while `Update/installing` names a live pid. Linux
  AppImage: downloaded beside `$APPIMAGE` and renamed over it at exit. Quest: `VrHome.takeUpdate()` hands the APK to
  `vr/UpdateInstaller.kt` (PackageInstaller, same package, higher versionCode; Android checks the signature). XR
  Elite, Windows, the Linux tarball and a Frame copy outside `~/botovr` get a toast or the release page. A test build
  (`ENABLE_TESTS`, no release) reads `BOTOVR_UPDATE_TEST_URL` and `BOTOVR_UPDATE_TEST_PLATFORM`
  (`frame|linuxpc|windows`); `SelfUpdateTest`'s `EndToEnd` runs against such a server with `BOTOVR_UPDATE_E2E`.
- Wii U games run in `libboto-wiiu` (`Externals/WiiU`, its README has the build): Cemu's fork WatermelonU behind the C
  interface `boto/boto_wiiu.h`, which draws on Boto VR's Vulkan device. Vulkan only. No Immersive: 3D Conversion makes the TV's picture for each eye.
  - `Core/WiiU/`: `WiiULibrary` loads it, `WiiUGame` runs a game in the CPU thread's place, `WiiUGameInfo` reads a
    `.wua`, `WiiUPacks` lists and sets graphic packs, `WiiUSound` makes one sound of the TV's and the GamePad's.
    `Core/HW/WiiUPad` has the GamePad and four Pro Controllers, and who touches its screen: a beam, the mouse or a
    gamepad's touchpad (`WiiUTouchpad`; the last one to begin has it).
  - `VideoCommon/WiiUVideo.cpp` takes both pictures. The main one goes the way of an N64 picture
    (`Presenter::ShowLibraryPicture`), the second one is a layer of its own in the headset (`FrameUI/SecondScreen`,
    placed by `screen_rig` and `wrist_screen`, ported from Azahar VR) and a second rectangle in the window.
  - The library stays loaded and its folders are fixed by the first call, so a test that uses other folders runs alone.
  - No save states and no RetroAchievements. So Flat and VR change by a restart (`VRModeSwitch::StartsOver`).
  - The speed on the Stats page is counted from the TV's sound, 48000 a second.
  - Graphic packs are Cemu's (`cemu-project/cemu_graphic_packs`, CC0-1.0). None ship: Mods downloads the release that
    `GameMods::GetGraphicPacksEntry` names, with its size and SHA-256.
  - New Super Mario Bros. U leaves its Miis out without the console's `FFLResMiddle.dat` (`cemu/src/Cafe/GamePatch.cpp`).
- Licences: Dolphin's files are GPL-2.0-or-later. Files that follow Azahar for Frame's say GPL-3.0-or-later in their
  first lines (`DynamicResolutionController.h`, `WindowFit.h`, `GameModeWindows.*`, `GameMods/Install.cpp`, `VrMenu.*`, `VrUi.cpp`,
  `games_snapshot.*`, `games_tab.*`, `grid_focus.h`, `cover_art.*`, `PadEdit.*`, `GrabHint.h`, `list_scroll.*`, `ipd_smoother.h`, `cylinder_layer.h`, `window_parallax.h`, `ListNav.h`, `GamepadNavigation.*`,
  `TheaterOverlay.h`, `TheaterDock.*`, `Common/OpenPage.*`, `Common/VR/ChordLatch.h`, `grab_rules.h`, `Perf/Thermal.h`, `ui_sound.*`, `VRMenuSoundTest.cpp`, `motion_clarity.h`, `VRMotionClarityTest.cpp`, `Perf/Optimize.*`, `VROptimizeTest.cpp`, `Data/Sys/Shaders/SuperResolution/*`, `VR/FrameGen.*`, `VKFrameGen.*`, `VRFrameGenTest.cpp`, `SelfUpdate/SelfUpdate.*`, `DolphinQt/UpdatePrompt.*`, `vr/UpdateInstaller.kt`, `FrameUI/screen_rig.*`, `FrameUI/SecondScreen.*`, `FrameUI/wrist_screen.*`, `FrameUI/gaze_dimmer.h`, `FrameUI/mouse*`, `VRMouseTest.cpp`, `Core/HW/WiiUTouchpad.*`, `VRSecondScreenTest.cpp`, `GameMods/Packs.*` and `GameModsPacksTest.cpp` (ported from KartFrame); `LSFG/lsfg*` keep Eden's and lsfg-vk's GPL-3.0-or-later lines), so a build as a whole is GPL-3.0-or-later. Keep those notices when the files change.
- Testing: unit tests (`VRFrameUITest`, `GameModsTest`, `DynamicResolutionTest`), and games on a desktop with a
  simulated headset. Headset results are the owner's to confirm.

How it was made: I started this project and used AI (Claude) to speed up development. I write, review and fix code
by hand all the way through, keep the AI's work checked and reined in, and aim to keep the port as lightweight as
possible. I test it on my own Steam Frame.

### README notes (technical detail moved out of README.md)

- Install: the README names the 0.1.0 tarball `botovr-<version>-linux-arm64.tar.gz` and `scripts/release/install.sh` (args `[--dry-run] [botovr-*-linux-arm64.tar.gz]`; run from the unpacked folder it installs that folder). FrameDrop's manifest is `botovr.framedrop.json`, written by `scripts/release/make-release.sh`. Frametanium Plus adds the app from `simplysanatori/BotoVR`. None of these exist until the first release.
- Uninstall: `~/botovr/bin/boto-vr-uninstall` (`--migrate`, `--purge`, `--dry-run`, `--yes`); `scripts/release/uninstall.sh` runs it with `--yes`.
- Art: the cover (`docs/images/cover.jpg`), the app icon (`Data/botovr.png`, `Data/Sys/Resources/botovr_logo*.png`) and the Steam art (`scripts/release/art/`) are all written by `scripts/release/art/source/build.py`; see `scripts/release/art/CREDITS.md`.
- Credits kept out of the README's short list (full list in `Externals/licenses.md`): Azahar VR (VR menu, Dynamic Resolution, the window in Game Mode, downloads, Super Resolution and Frame Generation); AMD FidelityFX CAS (MIT) and Qualcomm Snapdragon Game Super Resolution 1 (BSD-3-Clause) by way of Azahar VR; lsfg-vk (https://lsfg-vk.dev) and Eden (https://git.eden-emu.dev/eden-emu/eden) (GPL-3.0) for Frame Generation, which reads Lossless Scaling's shaders from the player's own Lossless.dll (none of Lossless Scaling ships); KartFrame (https://github.com/simplysanatori/KartFrame) (GPL-3.0) for mod packs and Retro Rewind's updates; GameTDB (https://www.gametdb.com/) for game names; libretro-thumbnails for covers and banners.
- dolphinXR gives the VR modes, VR Patches, Wii Remote motion and some performance switches. Not affiliated with Nintendo, Valve or the Dolphin project.
- Meta Quest (2, 3, 3S, Pro) and XR Elite (one APK) and PC VR (Linux x86_64, Windows x64) are untested on a headset; see `docs/QUEST.md` and `docs/PCVR.md`.
