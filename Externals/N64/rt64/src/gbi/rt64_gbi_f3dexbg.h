//
// RT64
//

#pragma once

#include "rt64_gbi.h"

#define F3DEXBG_G_TRI4_FIRST 0x10
#define F3DEXBG_G_TRI4_LAST 0x1F
#define F3DEXBG_G_MV_NORMALS 14
#define F3DEXBG_G_MV_MATRIX 16
#define F3DEXBG_G_MW_COORD_MOD 0x10
#define F3DEXBG_G_POINT_NORMALS 0x00000040

namespace RT64 {
    namespace GBI_F3DEXBG {
        void setup(GBI *gbi);
    };
};
