//
// RT64
//
// Optional VR host interface. A host (an OpenXR layer in the application) can take over the
// workload thread's pacing and output: it waits for and begins each display frame, chooses
// between stereo eye passes and a flat render, places the camera for each eye, and receives the
// finished eye images and the flat output (as a panel). Without a host, RT64 runs as before.
// Compiled only with RT64_VR.
//

#pragma once

#include <cstdint>

#include "common/rt64_plume.h"
#include "shared/rt64_vr_billboard.h"

namespace RT64 {
    struct VrFrame {
        enum class Mode {
            // No display frame (no session yet, or it stopped): consume and render as usual.
            None,
            // A display frame without eye passes (a panel, standby, the probe): consume and render
            // each new workload once, flat.
            Flat,
            // Eye passes: the held pair of game frames is rendered once per eye every frame.
            Stereo,
            // No eye passes (the host holds its last eye images, e.g. under a pause menu): each new
            // workload is rendered once at the eye size, and its HUD into the HUD image
            // (hudAcquire). Without a camera in the workload, every 2D draw in the main color image
            // that does not cover the frame, and every perspective projection outside the camera
            // groups, is HUD: a menu drawn over a cleared frame.
            Hud
        };

        Mode mode = Mode::None;
        // Stereo and Hud: the eye image's size.
        uint32_t eyeWidth = 0;
        uint32_t eyeHeight = 0;
        // Height of the flat output in pixels (the panel); 0 keeps RT64's own resolution.
        uint32_t flatHeight = 0;
        // Flat: each workload is rendered twice, through eyeCamera, for a panel with depth. The 2D
        // stays in both pictures, and the right one goes to panelRightEye.
        bool flatPair = false;
    };

    struct VrWorkloadInfo {
        uint32_t viOriginalRate = 0;
        uint32_t cameraProjections = 0;  // perspective projections taken as the game camera
        bool cameraFromGroup = false;    // found through the camera's matrix groups
        uint32_t mainColorAddress = 0;
        uint32_t viWidth = 0;
        uint32_t viHeight = 0;
        // 2D draws after the camera in the main color image that are taken out of the eye passes
        // and drawn into the HUD image instead (see hudAcquire).
        uint32_t hudCalls = 0;
        // A hash of everything those draws depend on: equal signatures draw the same HUD.
        uint64_t hudSignature = 0;
        // Diagnostics: which parts of the signature changed since the last game frame (bits:
        // call state, colours, textures, positions, texcoords, vertex colours, world matrices).
        uint32_t hudChangedParts = 0;
        // The first camera projection's scissor, as fractions of the frame (0 top, 1 bottom):
        // the picture between letterbox bars.
        float cameraTop = 0.0f;
        float cameraBottom = 1.0f;
        // Its viewport, as fractions of the frame: the camera's projection spans these rows (DK64
        // narrows the viewport, and the projection's aspect, to the letterbox band).
        float viewportTop = 0.0f;
        float viewportBottom = 1.0f;
        // The game camera's view (row-major 4x4, RT64's row-vector convention) as the game set it
        // for this frame, before any interpolation: the first camera projection's, preferring the
        // primary camera group. The host's camera smoothing keeps a history of these.
        bool cameraViewValid = false;
        float cameraView[16] = {};
        // With flatPair: how far from the camera the nearest things are that cover a twentieth of
        // the frame, in the game's units. 0 without a 3D scene.
        float nearDistance = 0.0f;
    };

    // One eye pass, for the host's frame statistics.
    struct VrEyeStats {
        double cpuMs = 0.0;          // wall time of the whole pass on the workload thread
        double recordMs = 0.0;       // CPU until the submission
        double submitMs = 0.0;       // the submission call itself
        double waitMs = 0.0;         // waiting for the GPU to finish (0 for a deferred pass)
        double gpuMs = 0.0;          // RT64's passes (timestamps around the framebuffer pairs)
        double gpuCopyMs = 0.0;      // after them: the eye copy (and the HUD solve)
        uint32_t renderPasses = 0;   // render passes begun
        double passMpx = 0.0;        // their total area, millions of pixels
        uint32_t draws = 0;
        uint32_t uberDraws = 0;      // drawn with the ubershader (no specialized pipeline yet)
        uint32_t decalDraws = 0;
        uint32_t depthSwitches = 0;  // depth-write <-> depth-read framebuffer switches
        uint32_t testZ = 0;
        uint32_t clears = 0;
        double slotWaitMs = 0.0;     // acquiring a recording slot from an earlier display frame
        double resourceWaitMs = 0.0; // exceptional shared-image growth/drain during recording
        uint32_t frameSlots = 1;     // 1 = legacy shared resources; otherwise two recordings/slot
        uint32_t recordingSlot = UINT32_MAX;
        uint32_t gpuAge = 0;         // slot-mode display frames since submission; legacy reports 0
        uint64_t frameSerial = 0;
        uint64_t slotBufferBytes = 0; // total ring buffer allocations (excludes images/driver data)
    };

    // A phosphor mask over an eye's finished image (VrEyePhosphorPS.hlsl, pushed as it is): the
    // room-from-eye rotation's rows with the eye's edge tangents, the mask's shape and the target.
    struct VrEyeOverlay {
        float room0[4];   // row 0, tangent of the left edge
        float room1[4];   // row 1, tangent of the right edge
        float room2[4];   // row 2, tangent of the top edge
        float shape[4];   // tangent of the bottom edge, triads a radian, scanlines a unit of tan(elevation), strength 0-1
        float target[4];  // 1 / width, 1 / height, gain at full strength, scanline depth 0-1
    };

    class VrHost {
    public:
        virtual ~VrHost() = default;

        // Workload thread. Waits for and begins the next display frame (or returns Mode::None at
        // once when there is none).
        virtual VrFrame beginFrame() = 0;

        // Opt in only when foveation uploads and diagnostic readbacks also respect recording
        // slots. Older hosts (including DK64) keep the legacy path without any source change.
        virtual bool supportsEyeSlots() const { return false; }
        virtual void eyeRecordingSlot(uint32_t slot) {}
        // Optional diagnostic HUD copy in the eye's own submission; completion is eyeDone.
        virtual void recordHud(RenderCommandList *commandList) {}

        // Workload thread. A new game frame was consumed during the current display frame.
        virtual void workloadArrived(const VrWorkloadInfo &info) = 0;

        // Workload thread. Interpolation weights for the current display frame (cur) and the one
        // before it (prev).
        virtual void frameWeights(float &curWeight, float &prevWeight) = 0;

        // Matrix groups that mark the game's camera projection (up to two; 0 = unused). When no
        // perspective projection in the main color image carries one, every perspective
        // projection drawn there is taken as the camera.
        virtual void cameraGroups(uint32_t &primary, uint32_t &secondary) const = 0;

        // Perspective projections drawn into the main color image after the camera that carry
        // none of the camera groups (only when the camera was found by its group). False keeps
        // them in the eye passes (DK64); true sends them to the HUD, for games that draw 3D HUD
        // items through their own perspective projection (Banjo-Kazooie's honeycombs, notes and
        // jiggies, PROJECTION_HUD_TRANSFORM_ID).
        virtual bool perspectiveHudAfterCamera() const { return false; }

        // Workload thread, eye passes, just before each eyeCamera call: the matrix group of the
        // camera projection it is for (so a host can treat a sky's own camera group differently).
        virtual void eyeCameraGroup(uint32_t matrixId) { }

        // Workload thread, eye passes. Replaces a camera projection's interpolated view and
        // projection (row-major 4x4, RT64's row-vector convention) for one eye.
        virtual void eyeCamera(uint32_t eye, const float view[16], const float proj[16], float outView[16], float outProj[16]) = 0;

        // Matrix groups whose model matrices are camera-facing billboards (rt64_vr_billboard.h).
        // In eye passes RT64 turns them to face billboardViewpoint after interpolation. None by
        // default.
        virtual uint32_t billboardGroups(const VrBillboardGroup **groups) const { return 0; }

        // Workload thread, eye passes, right after eyeCamera for the same projection (only when
        // billboardGroups names any): the point billboards face, in the world space of the view
        // eyeCamera was given, from the same pose as the eye's view. False leaves them facing the
        // game camera (a cinema screen). The billboards of a workload face the point given for the
        // camera projection in the primary camera group, else for its first camera projection.
        virtual bool billboardViewpoint(uint32_t eye, float point[3]) { return false; }

        // Workload thread, eye passes. Records the copy of the finished eye image (the main color
        // target, its top-left width x height) into the eye's output, in the pass's command list
        // before it is submitted. The source is in the SHADER_READ layout and must be left there.
        // `drawn`: RT64 already drew the image into eyeFramebuffer's framebuffer; the host only
        // finishes its own bookkeeping (dumps) and leaves that image in COLOR_WRITE.
        virtual void recordEye(uint32_t eye, RenderCommandList *commandList, RenderTexture *source, uint32_t width, uint32_t height, bool drawn) = 0;
        // Workload thread, eye passes. The eye's output image as an R8G8B8A8_UNORM colour
        // attachment in COLOR_WRITE (a view of the swapchain image keeping its bits), for RT64
        // to draw the finished image into. Null: RT64 lets recordEye copy it.
        virtual RenderFramebuffer *eyeFramebuffer(uint32_t eye, uint32_t *width, uint32_t *height) = 0;
        // Workload thread, eye passes, with eyeFramebuffer: just before RT64 draws into it, in the
        // same command list. For a host whose image isn't in COLOR_WRITE yet.
        virtual void beginEye(uint32_t eye, RenderCommandList *commandList) { }
        // Workload thread, eye passes, with eyeFramebuffer. True: the image is drawn into it through
        // the phosphor mask described in `overlay` instead of copied unchanged.
        virtual bool eyeOverlay(uint32_t eye, VrEyeOverlay &overlay) { return false; }

        // Workload thread, eye passes. The eye's commands completed on the GPU.
        virtual void eyeDone(uint32_t eye, const VrEyeStats &stats) = 0;

        // Workload thread, eye passes. The headset's hidden-area triangles for the eye: a triangle
        // list of x, y pairs in the eye image's normalized device coordinates (y up), or 0 when
        // there are none. RT64 draws them at the near plane before the eye's scene, so depth-tested
        // draws skip pixels the lenses never show.
        virtual uint32_t hiddenMesh(uint32_t eye, const float **ndcXY) = 0;

        // Optional: a companion framebuffer with a rate attachment for this eye's main
        // raster pass only. Normal images stay authoritative/sampleable. The host can
        // decline (off, cinema, unsupported) by returning the original framebuffer.
        virtual RenderFramebuffer *foveatedFramebuffer(uint32_t eye, RenderCommandList *commandList, RenderFramebuffer *framebuffer) {
            return framebuffer;
        }
        // Full-rate exceptions inside an attached pass (pixel-exact dither/decals/2D).
        virtual void setFoveationRate(RenderCommandList *commandList, bool useAttachment) {}

        // Workload thread, diagnostics. When this returns true for a new workload, RT64 measures the
        // world-space height range of the vertices drawn through the camera whose model matrix and
        // position lie within `radius` (horizontally) of `center`, and reports it to playerExtent.
        virtual bool wantPlayerExtent(float center[3], float &radius) = 0;
        virtual void playerExtent(float minY, float maxY, uint32_t vertexCount) = 0;

        // Workload thread, eye passes (or a Hud frame), a display frame that consumed a new game frame. The HUD (the
        // workload's `hudCalls` 2D draws, which the eye passes leave out) is rendered over black
        // and over white and solved into the returned framebuffer: an R8G8B8A8_UNORM colour
        // attachment in COLOR_WRITE (left there), of any size: 1280x960 is most games' own pixels
        // four times. Null skips the HUD.
        // Legacy hosts receive hudRecorded after GPU completion. Slot-aware hosts receive it
        // after submission, and record diagnostic copies via recordHud for retirement in eyeDone.
        virtual RenderFramebuffer *hudAcquire(uint32_t hudCalls, uint64_t hudSignature, uint32_t *width, uint32_t *height) = 0;
        // Around the draw into hudAcquire's image, in its command list, as beginEye.
        virtual void beginHud(RenderCommandList *commandList) { }
        virtual void endHud(RenderCommandList *commandList) { }
        virtual void hudRecorded(double cpuMs, double gpuMs) = 0;

        // Workload thread. Ends the display frame begun by beginFrame (any mode but None).
        virtual void endFrame() = 0;

        // Present thread. The image the flat output should be drawn into instead of the window's
        // swap chain, ready for drawing (COLOR_WRITE). Null when there is none this time; the
        // present is then skipped. Released by panelRelease once its commands completed.
        virtual RenderFramebuffer *panelAcquire(RenderTexture **texture, uint32_t *width, uint32_t *height) = 0;
        virtual void panelRelease() = 0;
        // Present thread, between the two, when the frame was rendered as a pair (flatPair): the
        // image for the right eye, like panelAcquire's (which is the left one's) and of its size.
        // Null shows the left one alone.
        virtual RenderFramebuffer *panelRightEye(RenderTexture **texture) { return nullptr; }

        // Present thread, after a successful panelAcquire: true draws only the UI hook into the
        // panel image, over transparent black (a menu that floats over the world), without the
        // game's output under it.
        virtual bool panelUiOnly() { return false; }

        // VI thread: true makes every screen update a present, also in present-early mode and when
        // nothing on screen changed (presents otherwise follow the game's workloads): a host menu
        // drawn by the UI hook over a paused game.
        virtual bool presentWithoutWorkloads() { return false; }

        // Workload thread, when it exits.
        virtual void threadExit() = 0;
    };

    void SetVrHost(VrHost *host);
    VrHost *GetVrHost();
};
