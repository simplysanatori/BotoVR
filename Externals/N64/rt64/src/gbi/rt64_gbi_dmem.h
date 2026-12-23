//
// RT64
//

#pragma once

#include <array>

#include "hle/rt64_interpreter.h"

namespace RT64 {
    // What a game puts in the RSP's data memory, for microcodes that read things there RT64 has no place for.
    // By byte address, in the console's order.
    struct GBIDMEM {
        std::array<uint8_t, 0x1000> bytes = {};

        uint8_t read8(uint32_t address) const {
            return bytes[address & 0xFFF];
        }

        int16_t read16(uint32_t address) const {
            return int16_t((read8(address) << 8) | read8(address + 1));
        }

        void write32(uint32_t address, uint32_t value) {
            for (uint32_t i = 0; i < 4; i++) {
                bytes[(address + i) & 0xFFF] = uint8_t(value >> (24 - i * 8));
            }
        }

        void load(State *state, uint32_t segAddress, uint32_t dmemAddress, uint32_t size) {
            loadPhysical(state, state->rsp->fromSegmentedMasked(segAddress), dmemAddress, size);
        }

        void loadPhysical(State *state, uint32_t rdramAddress, uint32_t dmemAddress, uint32_t size) {
            const uint8_t *src = state->fromRDRAM(rdramAddress);
            for (uint32_t i = 0; i < size; i++) {
                bytes[(dmemAddress + i) & 0xFFF] = src[i ^ 3];
            }
        }

        // The microcode's own data, which is loaded with it.
        void loadData(State *state, uint32_t size) {
            loadPhysical(state, state->ext.interpreter->UCode.dataAddress, 0, size);
        }
    };
};
