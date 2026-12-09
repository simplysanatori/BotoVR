# Boto VR native Steam Frame build

## Repository layout

The Git repository is the project root. Build inputs live in
the repository; ignored local state and outputs are kept in `state/` and `dist/`.
The old Flatpak application build and deployment scripts are archived in
`legacy/flatpak/` and are not used for Steam Frame builds.

- `scripts/compile-cross-sdk.sh` — cross-build, native install staging, and bundled
  dependency collection for AArch64.
- `scripts/deploy-frame.sh` — transfer only the Boto VR executable, library, and data
  paths to a Frame (`frame` by default); it never deletes or replaces old binaries.
- `state/flatpak-home/.../org.kde.Sdk/aarch64/6.10/active/files` — AArch64 KDE SDK
  sysroot used for compilation and Qt plugin/library collection; `compile-cross-sdk.sh`
  installs it via Flatpak if it is missing.
- `state/sdk-overlay/` — generated read-only sysroot view combining SDK paths expected
  under `/usr` without changing the installed SDK.
- `state/build-botovr/`, `state/ccache-cross-sdk/`, and `state/stage-frame/` — local
  ignored build, cache, and staged install.
- `Data/` and `Source/` — project sources, artwork, desktop entry, and man pages.

## Build and deploy

From the project root:

```bash
INSTALL_PREFIX=/home/steamos/botovr ./scripts/compile-cross-sdk.sh
./scripts/deploy-frame.sh frame
```

Steam Frame StereoScreen submits both eye blits together. The submit worker waits for the pair's
GPU fence, then releases both swapchain images and publishes the quad layers; while the pair is
pending, the video thread can advance and the XR pacing thread reprojects the last completed pair.

The build installs locally under `state/stage-frame/home/steamos/botovr` before
deployment. App executables are `botovr`, `botovr-nogui` and `botovr-tool`, with the
launcher `boto-vr` and the uninstaller `boto-vr-uninstall`. Private dynamic libraries are
installed below `~/botovr/lib/botovr`; application data is in `~/botovr/share/botovr`.
Localized catalogs, when available, are kept under `~/botovr/share/botovr/locale` so the
app never reads the existing install's shared locale directory.
No Dolphin-named executable, last-good binary, or legacy user-data directory is used
or modified. User data is in `~/.config/botovr`, `~/.local/share/botovr` and `~/.cache/botovr`; the installer
and the launcher move version 0.9's `~/.config/baiji`, `~/.local/share/baiji` and `~/.cache/baiji` there once,
never over a folder that is already there.
The Frame's glibc is 2.39, so the dependency collector leaves glibc, `libmvec`, and
`libgpg-error` to the Frame's compatible system copies instead of bundling newer SDK
builds.

## Build a release

Build the normal Frame targets into a fresh staging directory, then package it with
`scripts/release/make-release.sh`. A separate stage prevents files left by an older staged install from
leaking into the release, while the normal CMake build and ccache remain incremental:

```bash
VERSION=0.1.0
STAGE_DIR="$(mktemp -d "$PWD/state/stage-release-$VERSION.XXXXXX")"
BOTOVR_RELEASE_BUILD=ON INSTALL_PREFIX=/home/steamos/botovr STAGE_DIR="$STAGE_DIR" \
  ./scripts/compile-cross-sdk.sh
scripts/release/make-release.sh "$VERSION" "$STAGE_DIR/home/steamos/botovr" \
  "$HOME/Documents/Projects/BotoVR/builds/release-out"
scripts/release/test-release.sh "$STAGE_DIR/home/steamos/botovr"
```

It writes `botovr-<version>-linux-arm64.tar.gz`, `botovr-<version>-framedrop-linux-arm64.zip`,
`botovr.framedrop.json` and `SHA256SUMS`. `test-release.sh` installs the release in a scratch home
and checks fresh installs, updates, the upgrade from version 0.9's `~/baiji` (no known-good carried, user data and its INI
names and paths moved to the new folders and never over existing ones, the Steam entry renamed in place), FrameDrop's `run.sh` and the uninstaller. Check the archive
contents and checksum before attaching it to a GitHub release; release upload/publication is a
separate explicit step.

`VERSION` has to be `BOTOVR_VERSION` in `CMakeLists.txt` (the update check compares the two). Before
the upload, put the other platforms' files in the same folder (the signed APK as
`botovr-<version>-quest.apk`, the Windows zip, the Linux AppImage and tarball from CI) and run
`scripts/release/make-sums.sh <version> <folder>` again: the update check takes only what is in that one
`SHA256SUMS`.

Smoke-test the CLI on the Frame:

```bash
ssh frame 'LD_LIBRARY_PATH="$HOME/botovr/lib/botovr" "$HOME/botovr/bin/botovr-tool" --help'
ssh frame 'LD_LIBRARY_PATH="$HOME/botovr/lib/botovr" "$HOME/botovr/bin/botovr-nogui" --help'
```

To launch the Boto VR GUI in the nested X11 desktop with the SteamVR runtime:

```bash
ssh frame 'BOTOVR_DISPLAY=:0 "$HOME/botovr/bin/boto-vr"'
```

The launcher preserves the Steam-provided `DISPLAY` (defaulting to `:2` for a direct
nested-desktop launch), uses Qt's XCB platform plugin from Boto VR's private library
directory, selects `/opt/steamvr/steamxr_linuxarm64.json`, and writes launcher logs
under `~/.local/share/botovr/Logs/`.

## Steam Frame development access

Enable Developer Mode on the headset, then connect with `ssh steamos@frame`. Steam
Frame's Steamworks debugging guide documents Remote Desktop, Steam Link viewing,
performance overlays, and core-dump debugging:
<https://partner.steamgames.com/doc/steamhardware/steamframe/debugging>.

## Local build notes

- The cross-SDK build uses Podman.
- Before building, `compile-cross-sdk.sh` checks for Podman, its host utilities, and the
  container definition. If the SDK sysroot is missing, it installs `org.kde.Sdk//6.10`
  for AArch64 into ignored `state/` using Flatpak; this does not create a Flatpak app.
- The cross-build image includes `qemu-user`; no host QEMU executable is required or
  bind-mounted. The build helper tracks the `Containerfile.cross` hash and rebuilds the
  image when its configuration changes.
- The SDK does not include libevdev development files, so the build script downloads the
  checksum-pinned libevdev 1.13.4 source, cross-builds a static AArch64 library against
  the SDK sysroot, and keeps the evdev controller backend enabled. Its license is
  included in the staged application data.
- The SDK overlay is mounted as one sysroot view; avoid adding nested binds beneath the
  read-only SDK mount, which Podman/runc cannot create on some systems.
- Debug symbols are off by default. Prefix the build command with `DEBUG_SYMBOLS=1` to
  include them in both Boto VR and the bundled libevdev build.
- `scripts/fix-submodules.sh` is for a fresh checkout only. Review its actions before
  running it, especially when any submodule worktree is modified.
- Preserve local changes in OpenXR, Qt, and fmt submodules; do not reset them.
- Do not push or publish from this working tree unless separately requested.
