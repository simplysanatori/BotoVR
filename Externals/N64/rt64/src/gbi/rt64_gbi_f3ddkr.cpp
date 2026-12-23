//
// RT64
//
// Rare's Fast3D for Diddy Kong Racing, worked out from the microcode's text.
//
// - Three matrices and no stack: a load goes to one of them and selects it, G_MW_MATRIX_SELECT selects one again. Each is
//   the whole way from the model to clip space, so the camera's projection has to be found in them.
// - Vertices of 10 bytes, without texture coordinates. They can go after the ones of the load before.
// - Triangles come in lists: three indices, three pairs of texture coordinates and a flag for two sides.
// - Billboards: the clip position of vertex 0 is added to the vertices that are loaded.
// - No lights, no culling of display lists.

#include "rt64_gbi_f3ddkr.h"

#include <array>
#include <cmath>
#include <cstring>

#include "hle/rt64_interpreter.h"

#include "rt64_gbi_extended.h"
#include "rt64_gbi_f3d.h"
#include "rt64_gbi_rdp.h"

namespace RT64 {
    namespace GBI_F3DDKR {
        constexpr uint32_t MatrixCount = 3;
        constexpr uint32_t VertexMax = 32;

        // Row vectors, like RT64's. Doubles, as the projection is taken out of the product again.
        struct Matrix {
            double m[4][4];
        };

        static const Matrix Identity = { { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 }, { 0, 0, 0, 1 } } };

        static struct {
            std::array<Matrix, MatrixCount> matrices;
            std::array<uint32_t, MatrixCount> addresses;
            uint32_t selected;
            bool selectedChanged;
            bool billboard;
            uint32_t appendIndex;

            // The camera the matrices are taken apart with.
            bool cameraKnown;
            bool perspective;
            Matrix view;
            Matrix invView;
            Matrix proj;
        } dkr;

        static Matrix multiply(const Matrix &a, const Matrix &b) {
            Matrix r;
            for (int i = 0; i < 4; i++) {
                for (int j = 0; j < 4; j++) {
                    r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j] + a.m[i][3] * b.m[3][j];
                }
            }

            return r;
        }

        // Of a matrix with 0, 0, 0, 1 as the last column.
        static bool invertAffine(const Matrix &a, Matrix &r) {
            const auto &m = a.m;
            const double c00 = m[1][1] * m[2][2] - m[1][2] * m[2][1];
            const double c01 = m[1][2] * m[2][0] - m[1][0] * m[2][2];
            const double c02 = m[1][0] * m[2][1] - m[1][1] * m[2][0];
            const double det = m[0][0] * c00 + m[0][1] * c01 + m[0][2] * c02;
            if (det == 0.0) {
                return false;
            }

            r = Identity;
            r.m[0][0] = c00 / det;
            r.m[1][0] = c01 / det;
            r.m[2][0] = c02 / det;
            r.m[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) / det;
            r.m[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) / det;
            r.m[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) / det;
            r.m[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) / det;
            r.m[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) / det;
            r.m[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) / det;
            for (int j = 0; j < 3; j++) {
                r.m[3][j] = -(m[3][0] * r.m[0][j] + m[3][1] * r.m[1][j] + m[3][2] * r.m[2][j]);
            }

            return true;
        }

        static hlslpp::float4x4 toFloat(const Matrix &a) {
            const auto &m = a.m;
            return hlslpp::float4x4(
                float(m[0][0]), float(m[0][1]), float(m[0][2]), float(m[0][3]),
                float(m[1][0]), float(m[1][1]), float(m[1][2]), float(m[1][3]),
                float(m[2][0]), float(m[2][1]), float(m[2][2]), float(m[2][3]),
                float(m[3][0]), float(m[3][1]), float(m[3][2]), float(m[3][3]));
        }

        static double columnLength(const Matrix &a, int column) {
            return std::sqrt(a.m[0][column] * a.m[0][column] + a.m[1][column] * a.m[1][column] + a.m[2][column] * a.m[2][column]);
        }

        static bool isPerspective(const Matrix &a) {
            return columnLength(a, 3) > 1e-4;
        }

        // The matrix without the projection: what it does up to the camera's space.
        static Matrix removeProjection(const Matrix &mvp) {
            const Matrix &p = dkr.proj;
            Matrix r;
            for (int i = 0; i < 4; i++) {
                r.m[i][0] = mvp.m[i][0] / p.m[0][0];
                r.m[i][1] = mvp.m[i][1] / p.m[1][1];
                r.m[i][2] = -mvp.m[i][3];
                r.m[i][3] = (mvp.m[i][2] + p.m[2][2] * mvp.m[i][3]) / p.m[3][2];
            }

            return r;
        }

        // Takes the camera out of a matrix that has nothing else in it, or only a scale.
        static void setCamera(State *state, const Matrix &mvp, uint32_t address) {
            RSP *rsp = state->rsp.get();
            const auto &m = mvp.m;
            Matrix view = Identity;
            Matrix proj = mvp;
            bool perspective = isPerspective(mvp);
            if (perspective) {
                const double length = columnLength(mvp, 3);
                proj = {};
                proj.m[0][0] = columnLength(mvp, 0) / length;
                proj.m[1][1] = columnLength(mvp, 1) / length;
                proj.m[2][2] = -(m[0][2] * m[0][3] + m[1][2] * m[1][3] + m[2][2] * m[2][3]) / (length * length);
                proj.m[2][3] = -1.0;
                proj.m[3][2] = m[3][2] + proj.m[2][2] * m[3][3];
                if ((proj.m[0][0] > 0.0) && (proj.m[1][1] > 0.0) && (proj.m[3][2] != 0.0)) {
                    dkr.proj = proj;
                    view = removeProjection(mvp);
                    view.m[0][3] = view.m[1][3] = view.m[2][3] = 0.0;
                    view.m[3][3] = 1.0;
                }
            }

            if (!invertAffine(view, dkr.invView)) {
                view = dkr.invView = Identity;
                proj = mvp;
                perspective = false;
            }

            const bool changed = !dkr.cameraKnown || (memcmp(&view, &dkr.view, sizeof(Matrix)) != 0) || (memcmp(&proj, &dkr.proj, sizeof(Matrix)) != 0) || perspective;
            dkr.cameraKnown = true;
            dkr.perspective = perspective;
            dkr.view = view;
            dkr.proj = proj;
            if (changed) {
                rsp->viewMatrixStack[0] = toFloat(view);
                rsp->projMatrixStack[0] = toFloat(proj);
                rsp->viewProjMatrixStack[0] = toFloat(multiply(view, proj));
                rsp->projectionMatrixSegmentedAddressStack[0] = address;
                rsp->projectionMatrixPhysicalAddressStack[0] = rsp->fromSegmentedMasked(address);
                rsp->projectionMatrixChanged = true;
                rsp->projectionMatrixInversed = false;
            }
        }

        // The world matrix that ends up at the same place with the camera's, if it's the same projection.
        // A billboard's axes are on the screen, they always look like they have no perspective.
        static bool getWorld(const Matrix &mvp, bool billboard, Matrix &world) {
            if (!dkr.cameraKnown || (!billboard && (dkr.perspective != isPerspective(mvp)))) {
                return false;
            }

            if (dkr.perspective) {
                Matrix modelView = removeProjection(mvp);
                for (int i = 0; i < 3; i++) {
                    if (!billboard && (std::abs(modelView.m[i][3]) > 1e-2)) {
                        return false;
                    }

                    modelView.m[i][3] = 0.0;
                }

                modelView.m[3][3] = 1.0;
                world = multiply(modelView, dkr.invView);
                return true;
            }

            Matrix invProj;
            if (!invertAffine(dkr.proj, invProj)) {
                return false;
            }

            world = multiply(mvp, invProj);
            return true;
        }

        static void applyMatrix(State *state) {
            if (!dkr.selectedChanged && !dkr.billboard) {
                return;
            }

            RSP *rsp = state->rsp.get();
            const uint32_t address = dkr.addresses[dkr.selected];
            Matrix mvp = dkr.matrices[dkr.selected];
            if (dkr.billboard) {
                const int workloadCursor = state->ext.workloadQueue->writeCursor;
                const auto &posTransformed = state->ext.workloadQueue->workloads[workloadCursor].drawData.posTransformed;
                const uint32_t anchorIndex = rsp->indices[0];
                if (anchorIndex < posTransformed.size()) {
                    const hlslpp::float4 &anchor = posTransformed[anchorIndex];
                    mvp.m[3][0] += float(anchor.x);
                    mvp.m[3][1] += float(anchor.y);
                    mvp.m[3][2] += float(anchor.z);
                    mvp.m[3][3] += float(anchor.w);
                }
            }

            Matrix world;
            if (!getWorld(mvp, dkr.billboard, world)) {
                setCamera(state, mvp, address);
                world = Identity;
            }

            rsp->modelMatrixStack[0] = toFloat(world);
            rsp->modelMatrixSegmentedAddressStack[0] = address;
            rsp->modelMatrixPhysicalAddressStack[0] = rsp->fromSegmentedMasked(address);
            rsp->modelViewProjChanged = true;

            // The next vertices may be without the billboard's position.
            dkr.selectedChanged = dkr.billboard;
        }

        static void selectMatrix(uint32_t dmemOffset) {
            const uint32_t index = (dmemOffset >> 6) & 0x3;
            if (index < MatrixCount) {
                dkr.selected = index;
                dkr.selectedChanged = true;
            }
        }

        void matrix(State *state, DisplayList **dl) {
            const uint32_t address = (*dl)->w1;
            const uint16_t *src = reinterpret_cast<const uint16_t *>(state->fromRDRAM(state->rsp->fromSegmentedMasked(address)));
            selectMatrix((*dl)->p0(16, 8));

            Matrix &dst = dkr.matrices[dkr.selected];
            for (uint32_t i = 0; i < 16; i++) {
                const int32_t fixed = int32_t((uint32_t(src[i ^ 1]) << 16) | src[(i + 16) ^ 1]);
                dst.m[i / 4][i % 4] = fixed / 65536.0;
            }

            dkr.addresses[dkr.selected] = address;

            // The first one is the camera's own.
            if (dkr.selected == 0) {
                setCamera(state, dst, address);
            }
        }

        void vertex(State *state, DisplayList **dl) {
            RSP *rsp = state->rsp.get();
            const uint32_t params = (*dl)->p0(16, 8);
            const uint32_t vtxCount = (params >> 3) + 1;
            const bool append = params & 0x1;
            const uint32_t dstIndex = append ? dkr.appendIndex : 0;
            if (!append) {
                dkr.appendIndex = vtxCount;
            }

            // DMA goes by 8 bytes, the parameters have the rest of the address.
            const uint32_t rdramAddress = rsp->fromSegmentedMasked((*dl)->w1) + (params & 0x6);
            const uint32_t halfAddress = rdramAddress / 2;
            const uint16_t *src = reinterpret_cast<const uint16_t *>(state->fromRDRAM(0));
            std::array<RSP::Vertex, VertexMax> decoded;
            for (uint32_t i = 0; i < vtxCount; i++) {
                const auto half = [&](uint32_t j) { return src[(halfAddress + i * 5 + j) ^ 1]; };
                RSP::Vertex &v = decoded[i];
                v.x = int16_t(half(0));
                v.y = int16_t(half(1));
                v.z = int16_t(half(2));
                v.flag = 0;
                v.s = 0;
                v.t = 0;
                v.color.r = half(3) >> 8;
                v.color.g = half(3) & 0xFF;
                v.color.b = half(4) >> 8;
                v.color.a = half(4) & 0xFF;
            }

            applyMatrix(state);
            rsp->setVertexDecoded(decoded.data(), rdramAddress, vtxCount, dstIndex);
        }

        void triangles(State *state, DisplayList **dl) {
            RSP *rsp = state->rsp.get();
            const uint32_t params = (*dl)->p0(16, 8);
            const uint32_t triCount = (params >> 4) + 1;
            const uint32_t *src = reinterpret_cast<const uint32_t *>(state->fromRDRAM(rsp->fromSegmentedMasked((*dl)->w1)));
            rsp->textureState.on = params & 0x1;
            for (uint32_t i = 0; i < triCount; i++, src += 4) {
                const uint32_t cullBack = (src[0] & 0x40000000) ? 0 : rsp->cullBothMask & ~rsp->cullFrontMask;
                const uint32_t geometryMode = rsp->geometryModeStack[rsp->geometryModeStackSize - 1];
                const uint32_t cullBackMask = rsp->cullBothMask & ~rsp->cullFrontMask;
                if ((geometryMode & cullBackMask) != cullBack) {
                    rsp->modifyGeometryMode(~cullBackMask, cullBack);
                }

                uint32_t v[3];
                bool valid = true;
                for (uint32_t j = 0; j < 3; j++) {
                    v[j] = (src[0] >> (16 - j * 8)) & 0xFF;
                    valid = valid && (v[j] < VertexMax);
                }

                if (!valid) {
                    continue;
                }

                for (uint32_t j = 0; j < 3; j++) {
                    rsp->modifyVertex(v[j], G_MWO_POINT_ST, src[1 + j]);
                }

                rsp->drawIndexedTri(v[0], v[1], v[2]);
            }
        }

        // A list of RDP commands, with its length instead of an end.
        void runDlCount(State *state, DisplayList **dl) {
            const GBI *gbi = state->ext.interpreter->hleGBI;
            const uint32_t count = (*dl)->p0(16, 8);
            DisplayList *commands = reinterpret_cast<DisplayList *>(state->fromRDRAM(state->rsp->fromSegmentedMasked((*dl)->w1)));
            for (uint32_t i = 0; i < count; i++) {
                DisplayList *command = &commands[i];
                const uint8_t opCode = command->w0 >> 24;
                if ((opCode >= G_TEXRECT) && (gbi->map[opCode] != nullptr)) {
                    gbi->map[opCode](state, &command);
                }
            }
        }

        void moveWord(State *state, DisplayList **dl) {
            switch ((*dl)->p0(0, 8)) {
            case F3DDKR_G_MW_BILLBOARD:
                if (dkr.billboard != ((*dl)->w1 != 0)) {
                    dkr.billboard = !dkr.billboard;
                    dkr.selectedChanged = true;
                }

                break;
            case F3DDKR_G_MW_MATRIX_SELECT:
                selectMatrix((*dl)->w1);
                break;
            case G_MW_CLIP:
            case G_MW_SEGMENT:
            case G_MW_FOG:
                GBI_F3D::moveWord(state, dl);
                break;
            default:
                break;
            }
        }

        void setGeometryMode(State *state, DisplayList **dl) {
            state->rsp->setGeometryMode((*dl)->w1 & ~G_LIGHTING);
        }

        void reset(State *state) {
            GBI_F3D::reset(state);
            dkr = {};
            dkr.matrices.fill(Identity);
            dkr.selectedChanged = true;
        }

        void setup(GBI *gbi) {
            GBI_F3D::setup(gbi);

            gbi->map[F3D_G_MTX] = &matrix;
            gbi->map[F3D_G_VTX] = &vertex;
            gbi->map[F3DDKR_G_TRIN] = &triangles;
            gbi->map[F3DDKR_G_DL_COUNT] = &runDlCount;
            gbi->map[F3D_G_MOVEWORD] = &moveWord;
            gbi->map[F3D_G_SETGEOMETRYMODE] = &setGeometryMode;
            gbi->map[F3DDKR_G_PERSPNORM] = &GBI_RDP::noOp;
            gbi->map[F3DDKR_G_RDPHALF_1] = &GBI_F3D::rdpHalf1;
            gbi->map[F3DDKR_G_RDPHALF_2] = &GBI_F3D::rdpHalf2;

            // The microcode goes past these.
            gbi->map[F3D_G_SPRITE2D_BASE] = &GBI_RDP::noOp;
            gbi->map[F3D_G_TRI1] = &GBI_RDP::noOp;
            gbi->map[F3D_G_QUAD] = &GBI_RDP::noOp;
            gbi->map[F3D_G_CULLDL] = &GBI_RDP::noOp;
            gbi->map[F3D_G_POPMTX] = &GBI_RDP::noOp;

            gbi->resetFromTask = &reset;
        }
    }
};
