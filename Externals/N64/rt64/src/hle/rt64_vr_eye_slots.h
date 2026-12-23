//
// RT64
//

#pragma once

#include <array>
#include <cassert>
#include <cstdint>

namespace RT64 {
    // CPU ownership only: the caller must observe/wait for the GPU fence before retiring a
    // submission. One frame slot contains two independent recordings, indexed by pass order
    // rather than eye number, so the diagnostic swapped-eye order follows the same protocol.
    struct VrEyeSlotRing {
        static constexpr uint32_t DefaultFrameSlots = 3;
        static constexpr uint32_t MaxFrameSlots = 4;

        struct Submission {
            bool pending = false;
            uint32_t eye = 0;
            uint64_t frame = 0;
        };

        uint32_t frameSlots;
        uint64_t frame = 0;
        std::array<Submission, MaxFrameSlots * 2> submissions = {};

        static uint32_t parseFrameSlots(const char *value) {
            return value && value[0] >= '1' && value[0] <= '4' && value[1] == '\0'
                ? uint32_t(value[0] - '0') : DefaultFrameSlots;
        }

        explicit VrEyeSlotRing(uint32_t count = DefaultFrameSlots) : frameSlots(count) {
            assert(count >= 1 && count <= MaxFrameSlots);
        }

        bool enabled() const { return frameSlots > 1; }
        uint32_t size() const { return frameSlots * 2; }
        void beginFrame() { ++frame; }

        uint32_t current(uint32_t pass) const {
            assert(frame > 0 && pass < 2);
            return uint32_t((frame - 1) % frameSlots) * 2 + pass;
        }

        void submit(uint32_t index, uint32_t eye) {
            assert(index < size() && eye < 2 && !submissions[index].pending);
            submissions[index] = { true, eye, frame };
        }

        void retire(uint32_t index) {
            assert(index < size() && submissions[index].pending);
            submissions[index].pending = false;
        }
    };
}
