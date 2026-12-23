//
// RT64
//
// The F3DEX2 2.08 family of Conker's Bad Fur Day: F3DEX, F3DEXBS, F3DEXBG and F3DEXBGBS, each with and without near
// clipping. Worked out from the microcodes' text.
//
// - G_TRI4 draws four triangles, over sixteen command numbers.
// - A light has 48 bytes and there are point lights, with a position in the clip space of the vertices after a scale and an
//   offset of the game's. They light up to a distance without a look at the normal, unless a geometry mode bit says so.
// - The light goes on top of the vertex's colour, which every vertex has. So the normal is somewhere else: x and y in a
//   table in DMEM by the vertex's index, z in the vertex's flag. A flag below 0 turns the light off for the vertex.
// - BG has no normals and no directional light. BS adds the point lights after the vertex's colour instead of before.
//
// The colours are made here, as RT64 has no room for both a colour and a normal.

#include "rt64_gbi_f3dexbg.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "rt64_gbi_dmem.h"
#include "rt64_gbi_f3dex2.h"

namespace RT64 {
    namespace GBI_F3DEXBG {
        constexpr uint32_t DataSize = 0x6C0;
        constexpr uint32_t CoordScaleAddress = 0x1D0;
        constexpr uint32_t CoordScaleFractionAddress = 0x1E0;
        constexpr uint32_t CoordOffsetAddress = 0x1F0;
        constexpr uint32_t LightCountAddress = 0x23E;
        constexpr uint32_t LookAtAddress = 0x260;
        constexpr uint32_t LightsAddress = 0x2C0;
        constexpr uint32_t LightSize = 0x30;
        constexpr uint32_t LightDirectionOffset = 0x08;
        constexpr uint32_t LightReachOffset = 0x0C;
        constexpr uint32_t LightPositionOffset = 0x20;
        constexpr uint32_t LightMax = 11;
        constexpr uint32_t NormalsAddress = 0x510;
        constexpr uint32_t VertexMax = 32;

        // The microcode's 1.0 for colours and dot products.
        constexpr float One = 32768.0f;
        constexpr float ColorScale = 128.0f;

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

        static float clampSigned(float v) {
            return std::clamp(v, -32768.0f, 32767.0f);
        }

        // A direction of DMEM in the model's space, normalized.
        static hlslpp::float3 modelDirection(const hlslpp::float4x4 &modelMatrix, uint32_t address) {
            const float x = int8_t(DMEM.read8(address + 0));
            const float y = int8_t(DMEM.read8(address + 1));
            const float z = int8_t(DMEM.read8(address + 2));
            float d[3];
            for (uint32_t i = 0; i < 3; i++) {
                d[i] = float(modelMatrix[i][0]) * x + float(modelMatrix[i][1]) * y + float(modelMatrix[i][2]) * z;
            }

            const float length = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            const float scale = (length > 0.0f) ? (127.0f / length) : 0.0f;
            return hlslpp::float3(d[0] * scale, d[1] * scale, d[2] * scale);
        }

        static float dotNormal(const float normal[3], const hlslpp::float3 &direction) {
            return clampSigned(2.0f * (normal[0] * float(direction.x) + normal[1] * float(direction.y) + normal[2] * float(direction.z)));
        }

        static int16_t textureGen(float dot, bool linear) {
            float v = dot * 0.5f;
            if (linear) {
                v /= One;
                v = (v * 0.537689f + v * v * v * 1.849182f) * One;
            }

            return int16_t(clampSigned(v + One * 0.5f));
        }

        void moveMem(State *state, DisplayList **dl) {
            const uint32_t offset = (*dl)->p0(8, 8) * 8;
            const uint32_t size = ((*dl)->p0(16, 8) & ~0x7U) + 8;
            switch ((*dl)->p0(0, 8)) {
            case F3DEX2_G_MV_LIGHT:
                DMEM.load(state, (*dl)->w1, LookAtAddress + offset, size);
                break;
            case F3DEXBG_G_MV_NORMALS:
                DMEM.load(state, (*dl)->w1, NormalsAddress + offset, size);
                break;
            case F3DEXBG_G_MV_MATRIX:
                state->rsp->forceMatrix((*dl)->w1);
                break;
            case F3DEX2_G_MV_VIEWPORT:
                GBI_F3DEX2::moveMem(state, dl);
                break;
            default:
                break;
            }
        }

        void moveWord(State *state, DisplayList **dl) {
            const uint32_t offset = (*dl)->p0(0, 16);
            switch ((*dl)->p0(16, 8)) {
            case G_MW_NUMLIGHT:
                DMEM.write32(LightCountAddress - 2, (*dl)->w1);
                break;
            case G_MW_LIGHTCOL:
                DMEM.write32(LightsAddress + offset, (*dl)->w1);
                break;
            case F3DEXBG_G_MW_COORD_MOD:
                DMEM.write32(CoordScaleAddress + offset, (*dl)->w1);
                break;
            default:
                GBI_F3DEX2::moveWord(state, dl);
                break;
            }
        }

        void vertex(State *state, DisplayList **dl) {
            RSP *rsp = state->rsp.get();
            uint32_t &geometryMode = rsp->geometryModeStack[rsp->geometryModeStackSize - 1];
            if (!(geometryMode & G_LIGHTING)) {
                GBI_F3DEX2::vertex(state, dl);
                return;
            }

            const uint32_t vtxCount = (*dl)->p0(12, 8);
            const uint32_t dstIndex = (*dl)->p0(1, 7) - vtxCount;
            if ((vtxCount > VertexMax) || (dstIndex > VertexMax)) {
                return;
            }

            const GBIFlags &flags = state->ext.interpreter->hleGBI->flags;
            const bool usesTextureGen = textureGenMode & G_TEXTURE_GEN;
            const bool usesTextureGenLinear = textureGenMode & G_TEXTURE_GEN_LINEAR;
            const bool usesPointNormals = !flags.background && (geometryMode & F3DEXBG_G_POINT_NORMALS);
            const bool addsPointLights = flags.brightPoints && !usesPointNormals;

            // The last light is the directional one, the ones before are point lights.
            const uint32_t lightCount = std::min(uint32_t(uint16_t(DMEM.read16(LightCountAddress))) / LightSize, LightMax);
            const uint32_t pointCount = (lightCount > 0) ? (lightCount - 1) : 0;
            const hlslpp::float4x4 &modelMatrix = rsp->modelMatrixStack[rsp->modelMatrixStackSize - 1];
            const hlslpp::float4x4 modelViewProj = rsp->modelViewProjChanged ? hlslpp::mul(modelMatrix, rsp->viewProjMatrixStack[rsp->projectionMatrixStackSize - 1]) : rsp->modelViewProjMatrix;
            std::array<hlslpp::float3, LightMax> lightDirections;
            for (uint32_t l = 0; l < lightCount; l++) {
                lightDirections[l] = modelDirection(modelMatrix, LightsAddress + l * LightSize + LightDirectionOffset);
            }

            hlslpp::float3 lookAt[2];
            if (usesTextureGen) {
                lookAt[0] = modelDirection(modelMatrix, LookAtAddress + LightDirectionOffset);
                lookAt[1] = modelDirection(modelMatrix, LookAtAddress + LightSize + LightDirectionOffset);
            }

            const auto lightColor = [](uint32_t light, uint32_t component) {
                return DMEM.read8(LightsAddress + light * LightSize + component) * ColorScale;
            };

            const uint32_t rdramAddress = rsp->fromSegmentedMasked((*dl)->w1);
            const RSP::Vertex *src = reinterpret_cast<const RSP::Vertex *>(state->fromRDRAM(rdramAddress));
            std::array<RSP::Vertex, VertexMax> decoded;
            for (uint32_t i = 0; i < vtxCount; i++) {
                RSP::Vertex &v = decoded[i];
                v = src[i];

                float normal[3] = { float(v.normal.x), float(v.normal.y), float(v.normal.z) };
                if (!flags.background) {
                    const uint32_t normalAddress = NormalsAddress + (dstIndex + i) * 2;
                    normal[0] = int8_t(DMEM.read8(normalAddress + 0));
                    normal[1] = int8_t(DMEM.read8(normalAddress + 1));
                    normal[2] = int8_t(v.flag & 0xFF);
                }

                if (usesTextureGen) {
                    v.s = textureGen(dotNormal(normal, lookAt[0]), usesTextureGenLinear);
                    v.t = textureGen(dotNormal(normal, lookAt[1]), usesTextureGenLinear);
                }

                if (v.flag & 0x8000) {
                    continue;
                }

                const float vertexColor[3] = { v.color.r * ColorScale, v.color.g * ColorScale, v.color.b * ColorScale };
                float light[3];
                for (uint32_t c = 0; c < 3; c++) {
                    light[c] = lightColor(lightCount, c);
                }

                if (!flags.background && (lightCount > 0)) {
                    const float dot = std::max(dotNormal(normal, lightDirections[lightCount - 1]), 0.0f);
                    for (uint32_t c = 0; c < 3; c++) {
                        light[c] = clampSigned(light[c] + lightColor(lightCount - 1, c) * dot / One);
                    }
                }

                if (addsPointLights) {
                    for (uint32_t c = 0; c < 3; c++) {
                        light[c] = light[c] * vertexColor[c] / One;
                    }
                }

                if (pointCount > 0) {
                    // The microcode does two vertices at once, and the game's values are there for each.
                    const uint32_t lane = (i & 1) ? 0 : 8;
                    const hlslpp::float4 clip = hlslpp::mul(hlslpp::float4(v.x, v.y, v.z, 1.0f), modelViewProj);
                    const float clipPosition[4] = { clip.x, clip.y, clip.z, clip.w };
                    float position[4];
                    for (uint32_t j = 0; j < 4; j++) {
                        const uint32_t element = lane + j * 2;
                        const float scale = DMEM.read16(CoordScaleAddress + element) + uint16_t(DMEM.read16(CoordScaleFractionAddress + element)) / 65536.0f;
                        position[j] = std::floor(clampSigned(clampSigned(clipPosition[j] + DMEM.read16(CoordOffsetAddress + element)) * scale));
                    }

                    for (uint32_t l = 0; l < pointCount; l++) {
                        const uint32_t lightAddress = LightsAddress + l * LightSize;
                        float distanceSquared = 0.0f;
                        for (uint32_t j = 0; j < 4; j++) {
                            const float d = clampSigned(position[j] - DMEM.read16(lightAddress + LightPositionOffset + lane + j * 2));
                            distanceSquared += d * d;
                        }

                        float strength = std::min(DMEM.read8(lightAddress + LightReachOffset) * 2048.0f / std::max(distanceSquared, 1.0f), 1.0f);
                        if (usesPointNormals) {
                            strength *= std::max(dotNormal(normal, lightDirections[l]), 0.0f) / One;
                        }

                        for (uint32_t c = 0; c < 3; c++) {
                            light[c] = clampSigned(light[c] + lightColor(l, c) * strength);
                        }
                    }
                }

                if (!addsPointLights) {
                    for (uint32_t c = 0; c < 3; c++) {
                        light[c] = light[c] * vertexColor[c] / One;
                    }
                }

                v.color.r = uint8_t(light[0] / ColorScale);
                v.color.g = uint8_t(light[1] / ColorScale);
                v.color.b = uint8_t(light[2] / ColorScale);
            }

            // RT64 would do its own.
            const uint32_t geometryModeBefore = geometryMode;
            geometryMode &= ~G_LIGHTING;
            rsp->setVertexDecoded(decoded.data(), rdramAddress, vtxCount, dstIndex);
            geometryMode = geometryModeBefore;
        }

        void tri4(State *state, DisplayList **dl) {
            const DisplayList *cmd = *dl;
            state->rsp->drawIndexedTri(cmd->p1(25, 5), cmd->p1(20, 5), cmd->p1(15, 5));
            state->rsp->drawIndexedTri(cmd->p1(10, 5), cmd->p1(5, 5), cmd->p1(0, 5));
            state->rsp->drawIndexedTri(cmd->p0(10, 5), cmd->p0(5, 5), cmd->p0(0, 5));
            state->rsp->drawIndexedTri(cmd->p0(23, 5), cmd->p0(18, 5), (cmd->p0(15, 3) << 2) | cmd->p1(30, 2));
        }

        void reset(State *state) {
            state->rsp->setClipRatioAll(2);
            DMEM.loadData(state, DataSize);
            textureGenMode = 0;
            takeTextureGenMode(state);
        }

        void setup(GBI *gbi) {
            GBI_F3DEX2::setup(gbi);

            gbi->map[F3DEX2_G_GEOMETRYMODE] = &geometryMode;
            gbi->map[F3DEX2_G_MOVEMEM] = &moveMem;
            gbi->map[F3DEX2_G_MOVEWORD] = &moveWord;
            gbi->map[F3DEX2_G_VTX] = &vertex;
            for (uint32_t op = F3DEXBG_G_TRI4_FIRST; op <= F3DEXBG_G_TRI4_LAST; op++) {
                gbi->map[op] = &tri4;
            }

            gbi->resetFromTask = &reset;
            gbi->resetFromLoad = &reset;
        }
    }
};
