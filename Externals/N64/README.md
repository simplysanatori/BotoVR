# N64

Built as one library, `libboto-n64`, with the interface in `boto/boto_n64.h`.

| Folder | From | Licence |
|---|---|---|
| mupen64plus-core | RMG-RT64 e7aedc5a, Source/3rdParty | GPL-2.0-or-later |
| mupen64plus-rsp-hle | RMG-RT64 e7aedc5a, Source/3rdParty | GPL-2.0-or-later |
| rt64 | RMG-RT64 e7aedc5a's RT64, with banjo-vr 1e6bae69's rt64-vr.patch and plume-vr.patch and my changes | MIT |

Left out of rt64: the prebuilt shader compiler (src/contrib/dxc), SDL2, project64, examples and tests.
The shader compiler's folder is given to CMake.
