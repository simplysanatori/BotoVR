# Wii U

Built as one library, `libboto-wiiu`, with the interface in `boto/boto_wiiu.h`.

| Folder | From | Licence |
|---|---|---|
| cemu | [WatermelonU](https://github.com/SapphireRhodonite/Cemu) 443dc69, a fork of [Cemu](https://github.com/cemu-project/Cemu) | MPL-2.0 |
| cemu/dependencies/ih264d | the same | Apache-2.0 |
| cemu/dependencies/imgui | the same | MIT |
| cemu/dependencies/xbyak_aarch64 | the same | Apache-2.0 |
| cemu/dependencies/ZArchive | the same | MIT-0 |
| cemu/src/resource/fontawesome-webfont.ttf | the same | OFL-1.1 |
| ../../Data/Sys/WiiU/resources/sharedFonts | the same | OFL-1.1 |
| ports/openssl | [vcpkg](https://github.com/microsoft/vcpkg) 9849e070ad; my change is at "Boto VR" in `portfile.cmake` | MIT |

Left out: the windows (wxWidgets, Android), OpenGL, Metal, the Vulkan headers (N64's are used), the empty
library packages for vcpkg, icons and tests.

## Build

The other libraries it needs are in `vcpkg.json`, linked statically. With vcpkg at 9849e070ad:

```
vcpkg install --x-manifest-root=Externals/WiiU --x-install-root=LIBS --triplet=x64-linux \
      --overlay-ports=Externals/WiiU/ports
cmake -S Externals/WiiU -B build-wiiu -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
      -DCMAKE_LINKER_TYPE=LLD -DCMAKE_BUILD_TYPE=Release -DBOTO_WIIU_LIBS=LIBS/x64-linux
ninja -C build-wiiu
```

For the Steam Frame, add `-DCMAKE_TOOLCHAIN_FILE=Externals/WiiU/toolchain-aarch64.cmake` and
`-DBOTO_WIIU_SYSROOT=` with an arm64 Linux in it. The libraries have to be arm64 too.

For Windows it is built on Linux too, with [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) 20261215
(ucrt, x86_64). `boto-wiiu.dll` has a C interface and its C++ runtime inside, so it goes with a Boto VR
from any compiler:

```
export BOTO_LLVM_MINGW=FOLDER
vcpkg install --x-manifest-root=Externals/WiiU --x-install-root=LIBS --triplet=x64-llvm-mingw \
      --host-triplet=x64-linux --overlay-triplets=Externals/WiiU/triplets --overlay-ports=Externals/WiiU/ports
cmake -S Externals/WiiU -B build-wiiu-win -G Ninja -DCMAKE_TOOLCHAIN_FILE=$PWD/CMake/toolchain-llvm-mingw.cmake \
      -DCMAKE_BUILD_TYPE=Release -DBOTO_WIIU_LIBS=$PWD/LIBS/x64-llvm-mingw
ninja -C build-wiiu-win
```


For Android, with the NDK (r28c is what I use) in `BOTO_WIIU_NDK`:

```
VCPKG_ROOT=VCPKG scripts/build-wiiu-android.sh libs LIBS
scripts/build-wiiu-android.sh lib LIBS OUT
```

Then `WIIU_LIB=OUT/libboto-wiiu.so Source/Android/build-botovr.sh` puts it in the APK. It is made for
Android 10 (API 29): the first with thread-local variables of its own, and what the VIVE XR Elite has.

The OpenSSL in `ports` leaves out the paths of the computer that builds it. A package refuses a library
with such paths: `BOTO_WIIU_LIB=build-wiiu/libboto-wiiu.so scripts/release/make-release.sh ...`.

It needs `Data/Sys/WiiU` (upstream's `bin/gameProfiles` and `bin/resources`) as its data folder.

- It has no picture speed of its own to set: the game runs by itself at its own speed.
- It uses Boto VR's Vulkan device. `boto/vulkan_host.cpp` fills in Cemu's table of Vulkan functions; a
  swapchain there is three plain images.
- The renderer goes with each game, the rest of Cemu stays for as long as the program runs. So its folders
  can't change after the first game.
- `boto-wiiu-test` runs games with no Boto VR: options at the top of `boto/test_driver.cpp`.

## What I changed in cemu

All of it is under `BOTO_HOST`:

- No X11, no windows, and the device and the surfaces come from `boto/`.
- Places that called `exit()` end the game instead, or go on (the microphone).
- The thread that starts a game is waited for before the game is stopped.
- A game that starts another one, or ends, goes through `boto/boto_wiiu.cpp`, which may be stopping it.
- A game's memory is given back when it ends.
- The workaround for Breath of the Wild that starts the program a second time is off.
- On Android it is the Linux version, not Cemu's app: `Common/platform.h` makes `BOOST_PLAT_ANDROID` 0. Only what
  Android's C library lacks is taken from the app or left out: `ucontext` (Boost's `fcontext` in its place),
  `backtrace` and `memfd_create`'s name.
- An output shader of a graphic pack gets Vulkan's vertex shader, not OpenGL's; one that doesn't compile is left out.

What llvm-mingw needs is not all under `BOTO_HOST`: mostly `_MSC_VER` where it said Windows. DirectSound, XAudio,
XInput and DirectInput are left out, because Boto VR has the sound and the controllers.

Fixes from Cemu's own main that WatermelonU doesn't have yet, not under `BOTO_HOST`: 6a77a87e, 2a7f632d,
fa7a265e, f1e764ea, and 25525e42 without its new `cemu_assert`s. Those stop the program, and here that
is all of Boto VR.

## 3D

The two views of a scene come from [Crementif's Cemu](https://github.com/Crementif/Cemu), branch `bettervr`
at 86168a8, made for [BetterVR](https://github.com/Crementif/BotW-BetterVR): `LatteView`, `VulkanRendererView`
and the lines that call them. Not under `BOTO_HOST`. There a game's cameras move for each view. Here the
vertex shaders do it (`viewShift` in the decompiler), so it works without knowing the game, and I left out
what was only for Breath of the Wild, head tracking and its foveation.

- The shaders are made for it when the game starts (`LatteView_SetRequested`). Without that nothing changes.
- With multiview both views are drawn at once, otherwise each pass is drawn again for the right one.
- `BOTO_WIIU_3D_GEOMETRY` draws everything in perspective for each eye. `BOTO_WIIU_3D_DEPTH` draws the scene
  once and makes the right picture from it and its depth buffer (`VulkanRendererViewWarp`), before the first
  draw of the HUD. The search in that shader is [Azahar VR](https://github.com/simplysanatori/AzaharVR)'s.
- Each game has its own scale, so the distance of the screen counts in distances to the nearest thing in the
  picture, which comes from the scene's depth buffer (`VulkanRendererViewDepth`).
- A picture of the GamePad's size has no part in it: its camera is another one, and the headset shows the
  GamePad flat. A game can still draw it larger, and then it is in 3D with the screens swapped.
- Environment variables, for looking at it: `BOTO_WIIU_DEPTH=1` logs that distance.

## Foveation

`VulkanRendererFoveation` is my own. The TV's passes get a shading rate image (`VK_KHR_fragment_shading_rate`)
with two rings around the point of the picture that the player looks at, one image for each size of pass. Both
eyes look at the same point of a screen, so it has one layer. The passes and pipelines have to be made for it,
so a game has it from its start (`shading_rate_texel`) or not at all; the rings and the point change with
`boto_wiiu_set_foveation`. `boto-wiiu-test --gaze` tries it, with `SHADING_RATE=1` in the environment.
