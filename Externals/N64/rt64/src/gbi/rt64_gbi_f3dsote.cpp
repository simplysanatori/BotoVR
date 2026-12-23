//
// RT64
//
// Fast3D as Star Wars: Shadows of the Empire has it. Worked out from the microcode's text.
//
// It holds 32 vertices, with their commands packed for that, and draws quads along the diagonal that's shorter on the
// screen. There's no flat shading and nothing to cull front faces.

#include "rt64_gbi_f3dsote.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "hle/rt64_interpreter.h"

#include "rt64_f3d.h"
#include "rt64_gbi_f3d.h"

namespace RT64 {
    namespace GBI_F3DSOTE {
        constexpr uint32_t VertexMax = 32;
        constexpr uint32_t VertexStride = 5;
        constexpr uint32_t GeometryModeSmooth = 0x00000200;
        constexpr uint32_t GeometryModeCullFront = 0x00001000;

        void vertex(State *state, DisplayList **dl) {
            const uint32_t vtxCount = (*dl)->p0(9, 7);
            const uint32_t dstIndex = (*dl)->p0(16, 8) / VertexStride;
            if ((dstIndex + vtxCount) <= VertexMax) {
                state->rsp->setVertex((*dl)->w1, vtxCount, dstIndex);
            }
        }

        void tri1(State *state, DisplayList **dl) {
            state->rsp->drawIndexedTri((*dl)->p1(16, 8) / VertexStride, (*dl)->p1(8, 8) / VertexStride, (*dl)->p1(0, 8) / VertexStride);
        }

        void quad(State *state, DisplayList **dl) {
            RSP *rsp = state->rsp.get();
            const std::array<uint32_t, 4> v = {
                (*dl)->p1(16, 8) / VertexStride,
                (*dl)->p1(8, 8) / VertexStride,
                (*dl)->p1(0, 8) / VertexStride,
                (*dl)->p1(24, 8) / VertexStride
            };

            const int workloadCursor = state->ext.workloadQueue->writeCursor;
            const auto &posTransformed = state->ext.workloadQueue->workloads[workloadCursor].drawData.posTransformed;
            std::array<float, 4> y;
            for (uint32_t i = 0; i < 4; i++) {
                if ((v[i] >= VertexMax) || (rsp->indices[v[i]] >= posTransformed.size())) {
                    return;
                }

                const hlslpp::float4 &clip = posTransformed[rsp->indices[v[i]]];
                y[i] = float(clip.y) / std::max(std::abs(float(clip.w)), 1e-6f);
            }

            // The microcode only looks at the height of the diagonals.
            const uint32_t first = (std::abs(y[1] - y[3]) > std::abs(y[0] - y[2])) ? 0 : 1;
            rsp->drawIndexedTri(v[first], v[first + 1], v[first + 2]);
            rsp->drawIndexedTri(v[first + 2], v[(first + 3) & 3], v[first]);
        }

        void setGeometryMode(State *state, DisplayList **dl) {
            state->rsp->setGeometryMode((*dl)->w1 & ~GeometryModeCullFront);
        }

        void clearGeometryMode(State *state, DisplayList **dl) {
            state->rsp->clearGeometryMode((*dl)->w1 & ~GeometryModeSmooth);
        }

        void reset(State *state) {
            GBI_F3D::reset(state);
            state->rsp->setGeometryMode(GeometryModeSmooth);
        }

        void setup(GBI *gbi) {
            GBI_F3D::setup(gbi);

            gbi->map[F3D_G_VTX] = &vertex;
            gbi->map[F3D_G_TRI1] = &tri1;
            gbi->map[F3D_G_QUAD] = &quad;
            gbi->map[F3D_G_SETGEOMETRYMODE] = &setGeometryMode;
            gbi->map[F3D_G_CLEARGEOMETRYMODE] = &clearGeometryMode;

            gbi->resetFromTask = &reset;
        }
    }
};
