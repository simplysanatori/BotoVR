# N64

Built as one library, `libboto-n64`, with the interface in `boto/boto_n64.h`.

| Folder | From | Licence |
|---|---|---|
| mupen64plus-core | RMG-RT64 e7aedc5a, Source/3rdParty | GPL-2.0-or-later |
| mupen64plus-rsp-hle | RMG-RT64 e7aedc5a, Source/3rdParty | GPL-2.0-or-later |
| rt64 | RMG-RT64 e7aedc5a's RT64, with banjo-vr 1e6bae69's rt64-vr.patch and plume-vr.patch and my changes | MIT |

Left out: the shader compiler, SDL2, and everything the library isn't built from (tests, other
platforms, other dynarecs, the Vulkan registry), and RT64's bicubic scaling, which has no licence. Every
licence file is still there.

## Build

```
cmake -S Externals/N64 -B build-n64 -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
      -DCMAKE_BUILD_TYPE=Release -DBOTO_N64_DXC=FOLDER
ninja -C build-n64
```

FOLDER is `src/contrib/dxc` of RT64's repository, with `bin/` and `lib/`. It runs on the machine that
builds. For arm64 on another machine, add `-DCMAKE_TOOLCHAIN_FILE=Externals/N64/toolchain-aarch64.cmake`
and `-DBOTO_N64_SYSROOT=` with an arm64 Linux in it.

For Android, with the NDK (r28c is what I use):

```
cmake -S Externals/N64 -B build-n64-android -G Ninja -DCMAKE_BUILD_TYPE=Release -DBOTO_N64_DXC=FOLDER \
      -DCMAKE_TOOLCHAIN_FILE=NDK/build/cmake/android.toolchain.cmake -DANDROID_ABI=arm64-v8a \
      -DANDROID_PLATFORM=android-24 -DANDROID_STL=c++_static -DANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=ON
```

Then `N64_LIB=.../libboto-n64.so Source/Android/build-botovr.sh` puts it in the APK.

For packages, `BOTO_N64_DXC=FOLDER scripts/build-n64.sh x86_64 OUT` builds it (`aarch64` with
`BOTO_N64_SYSROOT`). The packaging scripts take the result in `BOTO_N64_LIB`.

For Windows, `scripts/build-n64.sh windows OUT` builds `boto-n64.dll` with clang-cl and Ninja, as RT64's own
build does. It wants Git Bash from Visual Studio's x64 prompt, Microsoft's `dxc` for Windows in
`BOTO_N64_DXC` and the submodule `Externals/zlib-ng/zlib-ng`. Vulkan only: RT64's Direct3D 12 sources and its
Dear ImGui Win32 backend aren't in this copy.

Out comes `libboto-n64.so`. Boto VR looks for it beside its program, in `../lib/botovr` and in `../lib`.
It has no data files: the shaders and mupen64plus' table of games are inside. It writes saves, and
only into the folder it's given.

- arm64 runs new_dynarec. x86-64 runs the cached interpreter, since its recompiler needs nasm.
- `BOTO_N64_WAVE_OPS` is off for Android: Adreno's driver has subgroup operations in compute shaders
  only. Boto VR's check of the GPU (VulkanContext.cpp, `use_n64`) has to say the same.
- `boto/stubs` stands in for SDL2 and the file dialogs, so no second SDL is in Boto VR's process.
- `boto-n64-test` runs a game with no Boto VR: options at the top of `boto/test_driver.cpp`.

## What I changed

- mupen64plus-core: no speed limiter, pause loop or key checks of its own; the table of games is
  built in; the places that called `exit()` end the game instead; the assembly offsets are made in the
  build; its save states also go to and from memory, and a frame ends after the whole interrupt. Cheats
  can't write past the memory, and the old values are put back in the right order, not after a state or a
  reset. On Windows `EXPORT` can be empty, for `boto/exports.def`.
- rsp-hle: nothing. Its plugin functions are renamed by CMake.
- rt64: the VR patches, a Vulkan device from outside, and in CMake the shader compiler's folder, two
  parts that can come from outside and `RT64_VULKAN_ONLY`.
