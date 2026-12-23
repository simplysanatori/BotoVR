//
// RT64
//

#pragma once

#include "rt64_gbi.h"

#define F3DDKR_G_TRIN 0x05
#define F3DDKR_G_DL_COUNT 0x07
#define F3DDKR_G_PERSPNORM 0xB4
#define F3DDKR_G_RDPHALF_1 0xB3
#define F3DDKR_G_RDPHALF_2 0xB2
#define F3DDKR_G_MW_BILLBOARD 0x02
#define F3DDKR_G_MW_MATRIX_SELECT 0x0A

namespace RT64 {
    namespace GBI_F3DDKR {
        void setup(GBI *gbi);
    };
};
