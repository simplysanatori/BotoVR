//
// RT64
//
// Factor 5's microcode for Star Wars: Rogue Squadron. Worked out from the microcode's text.
//
// The command numbers are Fast3D's, but not much else is:
// - Lists are chunks of 256 bytes after a header with the address of the next chunk. Addresses are physical.
// - Many commands have data after them in the list.
// - Vertices are a position. Colours come from a table and texture coordinates from the triangles.
// - There's a command for a patch of terrain and one for a sprite at a vertex.
//
// Commands can't be told from data without going through the list from its start, so this has its own loop.

#include "rt64_gbi_f5rogue.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

#include "../include/rt64_extended_gbi.h"
#include "hle/rt64_interpreter.h"

#include "rt64_f3d.h"
#include "rt64_gbi_f3d.h"
#include "rt64_gbi_rdp.h"

namespace RT64 {
    namespace GBI_F5ROGUE {
        constexpr uint32_t AddressMask = 0x7FFFFF;
        constexpr uint32_t MemorySize = 0x800000;
        constexpr uint32_t ChunkSize = 0x108;
        constexpr uint32_t ChunkHeaderSize = 8;
        constexpr uint32_t VertexMax = 64;
        constexpr uint32_t VertexStride = 5;
        constexpr uint32_t ColorMax = 64;
        constexpr uint32_t StackMax = 16;
        constexpr uint32_t TerrainSizeMax = 5;
        constexpr uint32_t TerrainDataSize = 0x20;
        constexpr uint32_t GeometryModeZBuffer = 0x1;
        constexpr uint32_t GeometryModeSmooth = 0x200;
        constexpr uint32_t GeometryModeCullBack = 0x2000;
        constexpr uint32_t GeometryModeMask = GeometryModeZBuffer | G_SHADE | GeometryModeSmooth | GeometryModeCullBack;
        constexpr int32_t HalfTexel = 16;
        constexpr uint32_t PerspectiveBit = 0x00080000;

        struct Return {
            uint32_t chunk;
            uint32_t address;
        };

        static struct {
            std::array<uint32_t, ColorMax> colors;
            std::array<uint8_t, VertexMax> fogAlphas;
            std::array<Return, StackMax> stack;
            uint32_t stackSize;
            uint32_t chunk;
            uint32_t address;
            float textureScale[2];
            float depthScale;
            float depthTranslate;
            float fogScale;
            float fogOffset;
            bool usesFog;
            bool looksForward;
        } f5;

        static uint32_t read32(State *state, uint32_t address) {
            return *reinterpret_cast<const uint32_t *>(state->fromRDRAM(address & (AddressMask & ~3U)));
        }

        static uint16_t read16(State *state, uint32_t address) {
            return *reinterpret_cast<const uint16_t *>(state->fromRDRAM((address & (AddressMask & ~1U)) ^ 2));
        }

        static uint8_t read8(State *state, uint32_t address) {
            return *state->fromRDRAM((address & AddressMask) ^ 3);
        }

        static float readFixed(State *state, uint32_t address) {
            return int32_t(read32(state, address)) / 65536.0f;
        }

        static void scaleColumn(hlslpp::float4x4 &matrix, uint32_t column, float scale) {
            for (uint32_t row = 0; row < 4; row++) {
                matrix[row][column] = float(matrix[row][column]) * scale;
            }
        }

        // The game's camera looks along positive Z with Y down, as the microcode doesn't turn Y around for the screen. The
        // eyes expect the usual: along negative Z with Y up. The camera's space is turned between the two matrices.
        static void runMatrix(State *state, const DisplayList &command) {
            const uint32_t rdramAddress = command.w1 & AddressMask;
            const bool projection = command.p0(16, 1);
            hlslpp::float4x4 matrix = reinterpret_cast<const FixedMatrix *>(state->fromRDRAM(rdramAddress))->toMatrix4x4();
            if (projection) {
                f5.looksForward = float(matrix[2][3]) > 0.0f;
                scaleColumn(matrix, 1, -1.0f);
                if (f5.looksForward) {
                    matrix[1] = -matrix[1];
                    matrix[2] = -matrix[2];
                }
            }
            else if (f5.looksForward) {
                scaleColumn(matrix, 1, -1.0f);
                scaleColumn(matrix, 2, -1.0f);
            }

            state->rsp->matrixCommon(matrix, rdramAddress, uint8_t(projection ? 0x03 : 0x02));
        }

        static RSP::Vertex position(int32_t x, int32_t y, int32_t z) {
            RSP::Vertex v = {};
            v.x = int16_t(x);
            v.y = int16_t(y);
            v.z = int16_t(z);
            return v;
        }

        static const hlslpp::float4 &transformed(State *state, uint32_t index) {
            const int workloadCursor = state->ext.workloadQueue->writeCursor;
            return state->ext.workloadQueue->workloads[workloadCursor].drawData.posTransformed[state->rsp->indices[index]];
        }

        static void loadVertices(State *state, const RSP::Vertex *src, uint32_t rdramAddress, uint32_t count) {
            state->rsp->setVertexDecoded(src, rdramAddress, count, 0);

            // The fog goes in the alpha of the colours, that come later.
            for (uint32_t i = 0; f5.usesFog && (i < count); i++) {
                const hlslpp::float4 &clip = transformed(state, i);
                const float w = clip.w;
                const float fog = (w > 0.0f) ? (float(clip.z) / w * f5.fogScale + f5.fogOffset) : 0.0f;
                f5.fogAlphas[i] = uint8_t(std::clamp(fog, 0.0f, 1.0f) * 255.0f);
            }
        }

        static void setColor(State *state, uint32_t index, uint32_t color) {
            if (f5.usesFog) {
                color = (color & ~0xFFU) | f5.fogAlphas[index];
            }

            state->rsp->modifyVertex(index, G_MWO_POINT_RGBA, color);
        }

        static void setTexcoord(State *state, uint32_t index, int32_t s, int32_t t) {
            state->rsp->modifyVertex(index, G_MWO_POINT_ST, (uint32_t(s) << 16) | (uint32_t(t) & 0xFFFF));
        }

        static void runVertices(State *state, const DisplayList &command) {
            const uint32_t rdramAddress = command.w1 & AddressMask;
            const uint32_t count = std::min(command.p0(10, 6), VertexMax);
            std::array<RSP::Vertex, VertexMax> decoded;
            for (uint32_t i = 0; i < count; i++) {
                const uint32_t address = rdramAddress + i * 8;
                decoded[i] = position(int16_t(read16(state, address)), int16_t(read16(state, address + 2)), int16_t(read16(state, address + 4)));
            }

            loadVertices(state, decoded.data(), rdramAddress, count);
        }

        static void runColors(State *state, const DisplayList &command) {
            const uint32_t count = std::min((command.p0(0, 16) + 1) / 4, ColorMax);
            for (uint32_t i = 0; i < count; i++) {
                f5.colors[i] = read32(state, command.w1 + i * 4);
            }
        }

        static void runTriangles(State *state, const DisplayList &command, bool quad) {
            const uint32_t count = quad ? 4 : 3;
            const uint32_t data = f5.address;
            const bool hasTexcoords = command.p0(1, 1);
            f5.address += hasTexcoords ? 24 : 8;

            // The fourth corner is first in both words.
            uint32_t indices[4] = {};
            for (uint32_t i = 0; i < count; i++) {
                const uint32_t shift = (i < 3) ? (16 - i * 8) : 24;
                indices[i] = command.p1(shift, 8) / VertexStride;
                if (indices[i] >= VertexMax) {
                    return;
                }
            }

            for (uint32_t i = 0; i < count; i++) {
                const uint32_t color = read8(state, data + ((i + 1) & 3)) / 4;
                setColor(state, indices[i], f5.colors[color % ColorMax]);
                if (hasTexcoords) {
                    const float s = int16_t(read16(state, data + 8 + i * 4)) * f5.textureScale[0];
                    const float t = int16_t(read16(state, data + 8 + i * 4 + 2)) * f5.textureScale[1];
                    setTexcoord(state, indices[i], int32_t(std::floor(s)), int32_t(std::floor(t)));
                }
            }

            state->rsp->drawIndexedTri(indices[0], indices[1], indices[2]);
            if (quad) {
                state->rsp->drawIndexedTri(indices[0], indices[2], indices[3]);
            }
        }

        // A point of the terrain while it's made.
        struct TerrainPoint {
            int32_t height;
            int32_t color[4];

            static int32_t mix(int32_t a, int32_t b, int32_t weight) {
                return a + (((b - a) * weight) >> 16);
            }

            static TerrainPoint mix(const TerrainPoint &a, const TerrainPoint &b, int32_t weight) {
                TerrainPoint p;
                p.height = mix(a.height, b.height, weight);
                for (uint32_t i = 0; i < 4; i++) {
                    p.color[i] = mix(a.color[i], b.color[i], weight);
                }

                return p;
            }

            uint32_t packed() const {
                return (uint32_t(color[0] & 0xFF) << 24) | (uint32_t(color[1] & 0xFF) << 16) | (uint32_t(color[2] & 0xFF) << 8) | uint32_t(color[3] & 0xFF);
            }
        };

        static TerrainPoint colorPoint(uint32_t color) {
            return { 0, { int32_t(color >> 24), int32_t((color >> 16) & 0xFF), int32_t((color >> 8) & 0xFF), int32_t(color & 0xFF) } };
        }

        // An edge of a patch next to one with less detail, or on its way to less detail.
        static void morphEdge(TerrainPoint *points, uint32_t stride, uint32_t size, bool coarser, uint16_t weight) {
            const auto at = [&](uint32_t i) -> TerrainPoint & { return points[i * stride]; };
            constexpr int32_t Half = 0x8000;
            if (coarser) {
                for (uint32_t i = 1; i < size; i += 2) {
                    at(i) = TerrainPoint::mix(at(i - 1), at(i + 1), Half);
                }

                for (uint32_t i = 1; (weight != 0) && ((i | 3) < size); i++) {
                    if ((i & 3) != 0) {
                        const uint32_t first = i & ~3U;
                        at(i) = TerrainPoint::mix(at(i), TerrainPoint::mix(at(first), at(first + 4), int32_t(i & 3) << 14), weight);
                    }
                }
            }
            else if (weight != 0) {
                for (uint32_t i = 1; i < size; i += 2) {
                    at(i) = TerrainPoint::mix(at(i), TerrainPoint::mix(at(i - 1), at(i + 1), Half), weight);
                }
            }
        }

        // The four corners only, with their heights and colours in the command.
        static void runTerrainQuad(State *state, const DisplayList &command, uint32_t data, int32_t x, int32_t y, int32_t z, int32_t step) {
            const std::array<RSP::Vertex, 4> decoded = {
                position(x, y + int16_t(command.p1(16, 16)), z),
                position(x + step, y + int16_t(command.p1(0, 16)), z),
                position(x, y + int16_t(read16(state, data + 0x0)), z + step),
                position(x + step, y + int16_t(read16(state, data + 0x2)), z + step)
            };

            loadVertices(state, decoded.data(), data & AddressMask, 4);

            const int32_t textureStep = read16(state, data + 0x16);
            for (uint32_t i = 0; i < 4; i++) {
                setColor(state, i, read32(state, data + 0x4 + i * 4));
                setTexcoord(state, i, (i & 1) ? textureStep : 0, (i & 2) ? 0 : textureStep);
            }

            const auto depth = [&](uint32_t i) {
                const hlslpp::float4 &clip = transformed(state, i);
                return float(clip.z) / std::max(float(clip.w), 1e-3f);
            };

            const bool lastFirst = (depth(1) < depth(2)) != (command.p0(8, 1) != 0);
            state->rsp->drawIndexedTri(0, lastFirst ? 1 : 3, lastFirst ? 3 : 2);
            state->rsp->drawIndexedTri(0, lastFirst ? 3 : 1, lastFirst ? 2 : 3);
        }

        static void runTerrain(State *state, const DisplayList &command) {
            const uint32_t data = f5.address;
            f5.address += TerrainDataSize;

            const int32_t x = int16_t(read16(state, data + 0x18));
            const int32_t y = int16_t(read16(state, data + 0x1A)) * 16;
            const int32_t z = int16_t(read16(state, data + 0x1C));
            const int32_t step = read16(state, data + 0x1E);
            if (command.p0(9, 1)) {
                runTerrainQuad(state, command, data, x, y, z, step);
                return;
            }

            const uint32_t sourceSize = command.p0(16, 8);
            const uint32_t detail = command.p0(0, 8) & 0x7;
            const uint32_t colorShift = command.p0(12, 4);
            const uint32_t size = ((sourceSize - 1) >> detail) + 1;
            if ((sourceSize < 2) || (size < 2) || (size > TerrainSizeMax)) {
                return;
            }

            // There can be less colours than heights. The ones between are the average of two.
            const uint32_t heights = read32(state, data + 0x0);
            const uint32_t colors = read32(state, data + 0x4);
            const uint32_t colorSize = ((sourceSize - 1) >> colorShift) + 1;
            const uint32_t betweenMask = (colorShift > detail) ? ((1U << (colorShift - detail)) - 1) : 0;
            std::array<TerrainPoint, TerrainSizeMax * TerrainSizeMax> points;
            for (uint32_t row = 0; row < size; row++) {
                for (uint32_t column = 0; column < size; column++) {
                    const uint32_t colorAddress = colors + ((((row << detail) >> colorShift) * colorSize) + ((column << detail) >> colorShift)) * 4;
                    const bool betweenColumns = column & betweenMask;
                    const bool betweenRows = row & betweenMask;
                    TerrainPoint &point = points[row * size + column];
                    point = colorPoint(read32(state, colorAddress));
                    if (betweenColumns || betweenRows) {
                        const uint32_t otherAddress = colorAddress + (betweenColumns ? 4 : 0) + (betweenRows ? (colorSize * 4) : 0);
                        point = TerrainPoint::mix(point, colorPoint(read32(state, otherAddress)), 0x8000);
                    }

                    point.height = int8_t(read8(state, heights + (row * sourceSize + column) * (1U << detail))) * 16;
                }
            }

            // Less detail: the edges first, by the patches next to it, then the middle.
            const uint32_t last = size - 1;
            const uint32_t edgeDetails[4] = { command.p1(24, 8), command.p1(16, 8), command.p1(8, 8), command.p1(0, 8) };
            morphEdge(&points[0], 1, size, edgeDetails[2] != detail, read16(state, data + 0x12));
            morphEdge(&points[last * size], 1, size, edgeDetails[3] != detail, read16(state, data + 0x14));
            morphEdge(&points[0], size, size, edgeDetails[0] != detail, read16(state, data + 0x0E));
            morphEdge(&points[last], size, size, edgeDetails[1] != detail, read16(state, data + 0x10));

            const uint16_t weight = read16(state, data + 0x0C);
            for (uint32_t row = 1; (weight != 0) && (row < last); row++) {
                for (uint32_t column = 1; column < last; column++) {
                    const uint32_t offset = ((row & 1) ? size : 0) + (column & 1);
                    if (offset != 0) {
                        TerrainPoint &point = points[row * size + column];
                        point = TerrainPoint::mix(point, TerrainPoint::mix(*(&point - offset), *(&point + offset), 0x8000), weight);
                    }
                }
            }

            // From here on it goes by columns.
            std::array<RSP::Vertex, TerrainSizeMax * TerrainSizeMax> decoded;
            for (uint32_t column = 0; column < size; column++) {
                for (uint32_t row = 0; row < size; row++) {
                    decoded[column * size + row] = position(x + column * step, y + points[row * size + column].height, z + row * step);
                }
            }

            loadVertices(state, decoded.data(), data & AddressMask, size * size);

            const int32_t textureStep = read16(state, data + 0x16);
            for (uint32_t column = 0; column < size; column++) {
                for (uint32_t row = 0; row < size; row++) {
                    const uint32_t index = column * size + row;
                    setColor(state, index, points[row * size + column].packed());
                    setTexcoord(state, index, column * textureStep, (last - row) * textureStep);
                }
            }

            // Back to front, as the microcode does.
            struct Triangle {
                uint32_t v[3];
                float depth;
            };

            std::array<float, TerrainSizeMax * TerrainSizeMax> depths;
            for (uint32_t i = 0; i < size * size; i++) {
                const hlslpp::float4 &clip = transformed(state, i);
                depths[i] = float(clip.z) / std::max(float(clip.w), 1e-3f);
            }

            std::vector<Triangle> triangles;
            const auto add = [&](uint32_t a, uint32_t b, uint32_t c) {
                triangles.push_back({ { a, b, c }, depths[a] + depths[b] + depths[c] });
            };

            for (uint32_t column = 0; column < last; column++) {
                for (uint32_t row = 0; row < last; row++) {
                    const uint32_t i = column * size + row;
                    add(i, i + size, i + size + 1);
                    add(i, i + size + 1, i + 1);
                }
            }

            // Slivers over the gaps to a patch with other detail.
            for (uint32_t i = 0; i + 2 < size; i += 2) {
                if (edgeDetails[2] != detail) {
                    add(i * size, (i + 2) * size, (i + 1) * size);
                }

                if (edgeDetails[3] != detail) {
                    add(i * size + last, (i + 1) * size + last, (i + 2) * size + last);
                }

                if (edgeDetails[0] != detail) {
                    add(i, i + 1, i + 2);
                }

                if (edgeDetails[1] != detail) {
                    add(last * size + i, last * size + i + 2, last * size + i + 1);
                }
            }

            std::stable_sort(triangles.begin(), triangles.end(), [](const Triangle &a, const Triangle &b) { return a.depth > b.depth; });
            for (const Triangle &triangle : triangles) {
                state->rsp->drawIndexedTri(triangle.v[0], triangle.v[1], triangle.v[2]);
            }
        }

        // A rectangle at a vertex. The microcode makes a texture rectangle of it. Two triangles are the same on a flat screen
        // and have their place in the world for each eye.
        static void runSprite(State *state, const DisplayList &command) {
            RSP *rsp = state->rsp.get();
            const uint32_t data = f5.address;
            f5.address += 16;

            const uint32_t anchorIndex = command.p0(8, 8) / VertexStride;
            if (anchorIndex >= VertexMax) {
                return;
            }

            const int workloadCursor = state->ext.workloadQueue->writeCursor;
            const auto &posFloats = state->ext.workloadQueue->workloads[workloadCursor].drawData.posFloats;
            const uint32_t globalIndex = rsp->indices[anchorIndex];
            if ((globalIndex * 3 + 2) >= posFloats.size()) {
                return;
            }

            const hlslpp::float4 clip = transformed(state, anchorIndex);
            if (float(clip.w) <= 0.0f) {
                return;
            }

            const bool swap = command.p0(0, 1);
            const float width = int16_t(read16(state, data + (swap ? 0x6 : 0x4)));
            const float height = int16_t(read16(state, data + (swap ? 0x4 : 0x6)));
            const float depth = float(clip.z) / float(clip.w) * f5.depthScale + f5.depthTranslate;
            state->rdp->setPrimDepth(uint16_t(std::clamp(depth * 32.0f, 0.0f, 32767.0f)), 0);
            state->rdp->setPrimColor(0, 0, command.w1);
            if (f5.usesFog) {
                state->rdp->setFogColor((read32(state, data) & ~0xFFU) | f5.fogAlphas[anchorIndex]);
            }

            const hlslpp::float4x4 modelMatrix = rsp->modelMatrixStack[rsp->modelMatrixStackSize - 1];
            const hlslpp::float4 anchor(posFloats[globalIndex * 3 + 0], posFloats[globalIndex * 3 + 1], posFloats[globalIndex * 3 + 2], 1.0f);
            hlslpp::float4x4 spriteMatrix = hlslpp::float4x4::identity();
            spriteMatrix[0][0] = width * 0.5f;
            spriteMatrix[1][1] = height * 0.5f;
            spriteMatrix[3] = hlslpp::mul(anchor, modelMatrix);
            rsp->modelMatrixStack[rsp->modelMatrixStackSize - 1] = spriteMatrix;
            rsp->modelViewProjChanged = true;

            // After the last vertex the game can have.
            const std::array<RSP::Vertex, 4> corners = { position(-1, 1, 0), position(1, 1, 0), position(1, -1, 0), position(-1, -1, 0) };
            rsp->setVertexDecoded(corners.data(), data & AddressMask, 4, VertexMax);

            // Triangles without perspective correction get half of their coordinates, rectangles don't.
            const bool perspective = rsp->otherModeStack[rsp->otherModeStackSize - 1].H & PerspectiveBit;
            const int32_t scale = perspective ? 1 : 2;
            const int32_t sizeS = read16(state, data + 0x8);
            const int32_t sizeT = read16(state, data + 0xA);
            for (uint32_t i = 0; i < 4; i++) {
                const bool right = (i == 1) || (i == 2);
                const bool bottom = i >= 2;
                const bool endS = (swap ? bottom : right) != bool(command.p0(1, 1));
                const bool endT = (swap ? right : bottom) != bool(command.p0(2, 1));
                rsp->modifyVertex(VertexMax + i, G_MWO_POINT_RGBA, 0xFFFFFFFF);
                setTexcoord(state, VertexMax + i, ((endS ? sizeS : 0) - HalfTexel) * scale, ((endT ? sizeT : 0) - HalfTexel) * scale);
            }

            const uint32_t geometryMode = rsp->geometryModeStack[rsp->geometryModeStackSize - 1];
            const uint8_t textureOn = rsp->textureState.on;
            rsp->modifyGeometryMode(0, GeometryModeZBuffer | G_SHADE | GeometryModeSmooth);
            rsp->textureState.on = 1;
            rsp->drawIndexedTri(VertexMax + 0, VertexMax + 1, VertexMax + 2);
            rsp->drawIndexedTri(VertexMax + 0, VertexMax + 2, VertexMax + 3);
            rsp->textureState.on = textureOn;
            rsp->modifyGeometryMode(0, geometryMode);

            rsp->modelMatrixStack[rsp->modelMatrixStackSize - 1] = modelMatrix;
            rsp->modelViewProjChanged = true;
        }

        static void runMoveMem(State *state, const DisplayList &command) {
            const uint32_t data = f5.address;
            f5.address += 16;

            switch (command.p0(16, 8)) {
            case F3D_G_MV_VIEWPORT:
                state->rsp->setViewport(data & AddressMask);
                f5.depthScale = int16_t(read16(state, data + 0x4));
                f5.depthTranslate = int16_t(read16(state, data + 0xC));
                break;
            case F5ROGUE_G_MV_TEXTURE_SCALE:
                for (uint32_t i = 0; i < 2; i++) {
                    f5.textureScale[i] = int16_t(read16(state, data + i * 2)) + read16(state, data + 0x8 + i * 2) / 65536.0f;
                }

                break;
            default:
                break;
            }
        }

        static void runMoveWord(State *state, const DisplayList &command) {
            switch (command.p0(0, 8)) {
            case G_MW_FOG:
                // Scale and offset, each with its fraction.
                if (command.p0(8, 16) == 0) {
                    f5.fogScale = int32_t(command.w1) / 65536.0f;
                }
                else if (command.p0(8, 16) == 4) {
                    f5.fogOffset = int32_t(command.w1) / 65536.0f;
                }

                break;
            case (G_MW_FOG + 2):
                f5.fogOffset = int32_t(command.w1) / 65536.0f;
                break;
            default:
                break;
            }
        }

        static void runOtherModeMasked(State *state, const DisplayList &command, bool high) {
            const uint32_t mask = read32(state, f5.address);
            f5.address += 8;

            const interop::OtherMode otherMode = state->rsp->otherModeStack[state->rsp->otherModeStackSize - 1];
            const uint32_t H = high ? ((otherMode.H & mask) | command.w1) : uint32_t(otherMode.H);
            const uint32_t L = high ? uint32_t(otherMode.L) : ((otherMode.L & mask) | command.w1);
            state->rsp->setOtherMode(H, L);
        }

        static void enterChunk(uint32_t chunk) {
            f5.chunk = chunk & (AddressMask & ~7U);
            f5.address = f5.chunk + ChunkHeaderSize;
        }

        // Returns false at the end of the list.
        static bool runCommand(State *state) {
            DisplayList *dl = reinterpret_cast<DisplayList *>(state->fromRDRAM(f5.address));
            const DisplayList command = *dl;
            const uint8_t opCode = command.w0 >> 24;
            f5.address += sizeof(DisplayList);

            switch (opCode) {
            case F3D_G_MTX:
                runMatrix(state, command);
                break;
            case F5ROGUE_G_COLORS:
                runColors(state, command);
                break;
            case F3D_G_MOVEMEM:
                runMoveMem(state, command);
                break;
            case F3D_G_VTX:
                runVertices(state, command);
                break;
            case F5ROGUE_G_TERRAIN:
                runTerrain(state, command);
                break;
            case F3D_G_DL:
                if (f5.stackSize < StackMax) {
                    f5.stack[f5.stackSize++] = { f5.chunk, f5.address };
                }

                enterChunk(command.w1);
                return true;
            case F5ROGUE_G_BRANCH:
                enterChunk(command.w1);
                return true;
            case F3D_G_ENDDL:
                if (f5.stackSize == 0) {
                    return false;
                }

                f5.stackSize--;
                f5.chunk = f5.stack[f5.stackSize].chunk;
                f5.address = f5.stack[f5.stackSize].address;
                break;
            case F3D_G_TRI1:
                runTriangles(state, command, false);
                break;
            case F5ROGUE_G_TRI2:
                runTriangles(state, command, true);
                break;
            case F5ROGUE_G_SPRITE:
                runSprite(state, command);
                break;
            case F3D_G_MOVEWORD:
                runMoveWord(state, command);
                break;
            case F3D_G_TEXTURE:
                state->rsp->setTexture(command.p0(8, 3), command.p0(11, 3), command.p0(0, 1), 0xFFFF, 0xFFFF);
                break;
            case F5ROGUE_G_SETOTHERMODE_H_MASKED:
                runOtherModeMasked(state, command, true);
                break;
            case F5ROGUE_G_SETOTHERMODE_L_MASKED:
                runOtherModeMasked(state, command, false);
                break;
            case F3D_G_SETOTHERMODE_H:
                GBI_F3D::setOtherModeH(state, &dl);
                break;
            case F3D_G_SETOTHERMODE_L:
                GBI_F3D::setOtherModeL(state, &dl);
                break;
            case F3D_G_SETGEOMETRYMODE:
                f5.usesFog = f5.usesFog || (command.w1 & G_FOG);
                state->rsp->setGeometryMode(command.w1 & GeometryModeMask);
                break;
            case F3D_G_CLEARGEOMETRYMODE:
                f5.usesFog = f5.usesFog && !(command.w1 & G_FOG);
                state->rsp->clearGeometryMode(command.w1 & GeometryModeMask);
                break;
            case F5ROGUE_G_NEXT:
                enterChunk(read32(state, f5.chunk));
                return true;
            case G_TEXRECT:
            case G_TEXRECTFLIP: {
                // As the RDP has it, in two commands instead of three.
                const DisplayList &rest = dl[1];
                f5.address += sizeof(DisplayList);
                state->rdp->drawTexRect(command.p1(12, 12), command.p1(0, 12), command.p0(12, 12), command.p0(0, 12), command.p1(24, 3),
                    rest.p0(16, 16), rest.p0(0, 16), rest.p1(16, 16), rest.p1(0, 16), opCode == G_TEXRECTFLIP);
                break;
            }
            default:
                if (opCode >= 0xC0) {
                    const GBIFunction function = state->ext.interpreter->hleGBI->map[opCode];
                    if (function != nullptr) {
                        function(state, &dl);
                    }
                }

                break;
            }

            if (f5.address == (f5.chunk + ChunkSize)) {
                enterChunk(read32(state, f5.chunk));
            }

            return true;
        }

        // Every command is this one, so it gets the start of the list.
        void runList(State *state, DisplayList **dl) {
            enterChunk(uint32_t(reinterpret_cast<const uint8_t *>(*dl) - state->fromRDRAM(0)));
            while ((f5.address < MemorySize) && runCommand(state)) {
                continue;
            }

            *dl = nullptr;
        }

        void reset(State *state) {
            GBI_F3D::reset(state);
            f5 = {};
        }

        void setup(GBI *gbi) {
            // For the RDP's commands and the constants.
            GBI_F3D::setup(gbi);

            for (uint32_t opCode = 0; opCode < 0xC0; opCode++) {
                gbi->map[opCode] = &runList;
            }

            gbi->resetFromTask = &reset;
        }
    }
};
