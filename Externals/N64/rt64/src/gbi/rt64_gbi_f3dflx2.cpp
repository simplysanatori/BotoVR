//
// RT64
//
// F3DFLX.Rej, F-Zero X: F3DLX2.Rej with other lighting. Worked out from the microcode's text.
//
// - There's always one light and an ambient one, whatever G_MW_NUMLIGHT says.
// - G_TEXTURE_GEN makes no texture coordinates. It replaces the vertex's alpha with an entry of a table the game puts
//   in DMEM, looked up with the dot product of the normal and the vector in the place of the second look-at, which
//   has 16 bits per component here.

#include "rt64_gbi_f3dflx2.h"

#include <array>
#include <cmath>

#include "rt64_gbi_dmem.h"
#include "rt64_gbi_f3dex2.h"

namespace RT64 {
    namespace GBI_F3DFLX2 {
        constexpr uint32_t LightsAddress = 0x1F0;
        constexpr uint32_t LookAtYDirectionAddress = 0x210;
        constexpr uint32_t PointsAddress = 0x3B0;
        constexpr uint32_t AlphaTableCenterAddress = 0x930;
        constexpr uint32_t VertexMax = 64;

        static GBIDMEM DMEM;

        // Kept from RT64, which would look for the look-ats of every draw with it.
        static uint32_t textureGenMode;

        static void takeTextureGenMode(State *state) {
            constexpr uint32_t Mask = G_TEXTURE_GEN | G_TEXTURE_GEN_LINEAR;
            const uint32_t mode = state->rsp->geometryModeStack[state->rsp->geometryModeStackSize - 1];
            textureGenMode |= mode & Mask;
            if (mode & Mask) {
                state->rsp->modifyGeometryMode(~Mask, 0);
            }
        }

        void geometryMode(State *state, DisplayList **dl) {
            textureGenMode &= (*dl)->p0(0, 24);
            GBI_F3DEX2::geometryMode(state, dl);
            takeTextureGenMode(state);
        }

        void moveMem(State *state, DisplayList **dl) {
            const uint32_t index = (*dl)->p0(0, 8);
            const uint32_t offset = (*dl)->p0(8, 8) * 8;
            const uint32_t size = ((*dl)->p0(16, 8) & ~0x7U) + 8;
            switch (index) {
            case F3DEX2_G_MV_LIGHT:
                DMEM.load(state, (*dl)->w1, LightsAddress + offset, size);

                // Only the two look-ats, the light and the ambient light have a meaning.
                if (offset <= F3DEX2_G_MVO_L1) {
                    GBI_F3DEX2::moveMem(state, dl);
                }

                break;
            case F3DEX2_G_MV_POINT:
                DMEM.load(state, (*dl)->w1, PointsAddress + offset, size);
                break;
            default:
                GBI_F3DEX2::moveMem(state, dl);
                break;
            }
        }

        void moveWord(State *state, DisplayList **dl) {
            if ((*dl)->p0(16, 8) != G_MW_NUMLIGHT) {
                GBI_F3DEX2::moveWord(state, dl);
            }
        }

        void dmaIO(State *state, DisplayList **dl) {
            const bool toRDRAM = (*dl)->p0(23, 1);
            if (!toRDRAM) {
                DMEM.load(state, (*dl)->w1, (*dl)->p0(13, 10) * 8, ((*dl)->p0(0, 12) & ~0x7U) + 8);
            }
        }

        void vertex(State *state, DisplayList **dl) {
            RSP *rsp = state->rsp.get();
            const bool usesLighting = rsp->geometryModeStack[rsp->geometryModeStackSize - 1] & G_LIGHTING;
            if (usesLighting && (rsp->lightCount != 1)) {
                rsp->setLightCount(1);
            }

            if (!usesLighting || !(textureGenMode & G_TEXTURE_GEN)) {
                GBI_F3DEX2::vertex(state, dl);
                return;
            }

            const uint32_t vtxCount = (*dl)->p0(12, 8);
            const uint32_t dstIndex = (*dl)->p0(1, 7) - vtxCount;
            if ((vtxCount > VertexMax) || (dstIndex > VertexMax)) {
                return;
            }

            // The vector in the model's space, like the microcode has it for the light.
            const hlslpp::float4x4 &modelMatrix = rsp->modelMatrixStack[rsp->modelMatrixStackSize - 1];
            float direction[3];
            float length = 0.0f;
            for (uint32_t i = 0; i < 3; i++) {
                direction[i] = 0.0f;
                for (uint32_t j = 0; j < 3; j++) {
                    direction[i] += float(modelMatrix[i][j]) * DMEM.read16(LookAtYDirectionAddress + j * 2);
                }

                length += direction[i] * direction[i];
            }

            length = std::sqrt(length);

            const uint32_t rdramAddress = rsp->fromSegmentedMasked((*dl)->w1);
            const RSP::Vertex *src = reinterpret_cast<const RSP::Vertex *>(state->fromRDRAM(rdramAddress));
            std::array<RSP::Vertex, VertexMax> decoded;
            for (uint32_t i = 0; i < vtxCount; i++) {
                RSP::Vertex &v = decoded[i];
                v = src[i];

                float dot = 0.0f;
                if (length > 0.0f) {
                    dot = (v.normal.x * direction[0] + v.normal.y * direction[1] + v.normal.z * direction[2]) / length;
                }

                const int32_t entry = std::clamp(int32_t(std::floor(dot)), -128, 127);
                v.color.a = DMEM.read8(AlphaTableCenterAddress + entry);
            }

            rsp->setVertexDecoded(decoded.data(), rdramAddress, vtxCount, dstIndex);
        }

        void reset(State *state) {
            state->rsp->setClipRatioAll(2);
            textureGenMode = 0;
            takeTextureGenMode(state);
        }

        void setup(GBI *gbi) {
            GBI_F3DEX2::setup(gbi);

            gbi->map[F3DEX2_G_GEOMETRYMODE] = &geometryMode;
            gbi->map[F3DEX2_G_MOVEMEM] = &moveMem;
            gbi->map[F3DEX2_G_MOVEWORD] = &moveWord;
            gbi->map[F3DEX2_G_DMA_IO] = &dmaIO;
            gbi->map[F3DEX2_G_VTX] = &vertex;

            gbi->resetFromTask = &reset;
            gbi->resetFromLoad = &reset;
        }
    }
};
