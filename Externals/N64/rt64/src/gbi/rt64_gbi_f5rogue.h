//
// RT64
//

#pragma once

#include "rt64_gbi.h"

#define F5ROGUE_G_COLORS 0x02
#define F5ROGUE_G_TERRAIN 0x05
#define F5ROGUE_G_BRANCH 0x07
#define F5ROGUE_G_SETOTHERMODE_L_MASKED 0xB3
#define F5ROGUE_G_TRI2 0xB4
#define F5ROGUE_G_NEXT 0xB5
#define F5ROGUE_G_SPRITE 0xBD
#define F5ROGUE_G_SETOTHERMODE_H_MASKED 0xBE
#define F5ROGUE_G_MV_TEXTURE_SCALE 0x82

namespace RT64 {
    namespace GBI_F5ROGUE {
        void setup(GBI *gbi);
    };
};
