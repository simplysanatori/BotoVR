// SPDX-FileCopyrightText: Copyright 2026 simplysanatori
// SPDX-License-Identifier: GPL-2.0-or-later

// DXBC to SPIR-V for the 25 LSFG compute shaders. Lossless Scaling's update of 2026-12-20 ships
// them only as DXBC (Direct3D 11 bytecode), older ones also as SPIR-V, which lsfg_dll.c takes as it
// is. The same two files in Azahar VR, Boto VR and PSXR: change them in one place and copy.
//
// Own code, not a port. Only what these shaders use: compute, Texture2D, linear samplers, constant
// buffers, typed 2D UAV writes, groupshared structures, if / else / endif. Anything else is
// refused, not guessed at. The input is untrusted: every read is bounds-checked and a broken
// shader gives NULL.
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// True if `p` starts like a DXBC container.
int lsfg_dxbc_is(const uint8_t* p, size_t n);

// LSFG shader `id` (255, 256, 280..302) as a SPIR-V 1.0 module: `*nwords` words to free(), or NULL
// if it can't be translated or doesn't have the resources lsfg_chain.c binds for that id.
// `fp16`: min16float becomes real 16-bit floats (needs shaderFloat16, as the DLL's own SPIR-V
// does); 0: 32-bit floats. Bindings are numbered as in the DLL's own SPIR-V: set 0, constant buffer
// 0 + n, sampler 16 + n, texture 32 + n, storage image 48 + n.
uint32_t* lsfg_dxbc_translate(uint32_t id, const uint8_t* p, size_t n, int fp16,
                              uint32_t* nwords);

#ifdef __cplusplus
}
#endif
