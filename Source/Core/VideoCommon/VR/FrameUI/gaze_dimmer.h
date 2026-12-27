// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version

// Gaze-Dim Secondary Screen, from Azahar VR: the Secondary Screen is dim while the eyes are elsewhere,
// and bright again as they get to it. It holds through a blink, and is bright without eye tracking. No
// OpenXR here (unit tested).

#pragma once

#include <algorithm>
#include <cmath>

namespace FrameXr {

class GazeDimmer {
public:
    /// The default (Dim Amount 70 %, vr_gaze_dim_amount); Update takes the setting's.
    static constexpr float kDimBrightness = 0.30f;
    static constexpr float kBrightBrightness = 1.0f;
    /// Grace hold after looking away so blinks or quick glances never flicker.
    static constexpr float kHoldSec = 0.45f;
    /// If eye tracking is invalid longer than this (beyond a normal ~250 ms blink), fail-safe
    /// back to full brightness so the secondary screen never gets stuck dim.
    static constexpr float kLostTrackingSec = 0.65f;
    /// Fast wake (~100 ms from 0.30 -> 1.00) so glancing down feels instant.
    static constexpr float kWakePerSec = (kBrightBrightness - kDimBrightness) / 0.10f;
    /// Gentle fade down (~350 ms from 1.00 -> 0.30).
    static constexpr float kDimPerSec = (kBrightBrightness - kDimBrightness) / 0.35f;
    /// Generous gaze hit margin around the secondary panel edges (fraction of width/height).
    static constexpr float kLookMargin = 0.18f;

    /// Returns true if a panel hit (unclamped u, v in 0..1) is within the look-at margin.
    static constexpr bool WithinLookMargin(bool on_plane, float u, float v) {
        return on_plane && u >= -kLookMargin && u <= 1.0f + kLookMargin &&
               v >= -kLookMargin && v <= 1.0f + kLookMargin;
    }

    /// The brightness for Dim Amount `amount_pct` (how much it dims, 10 to 90 %).
    static constexpr float DimBrightnessFor(unsigned amount_pct) {
        const unsigned a = amount_pct > 100u ? 100u : amount_pct;
        return 1.0f - static_cast<float>(a) * 0.01f;
    }

    /// `dim_brightness`: where it dims to; the wake and fade take the same times at any amount.
    float Update(bool enabled, bool looking_at_secondary, bool gaze_valid, bool force_bright,
                 float dt_sec, float dim_brightness = kDimBrightness) {
        const float dt = std::isfinite(dt_sec) ? std::clamp(dt_sec, 0.0f, 0.25f) : 0.0f;
        const float dim = std::isfinite(dim_brightness) ? std::clamp(dim_brightness, 0.0f, 1.0f)
                                                        : kDimBrightness;
        const float span = std::max(kBrightBrightness - dim, 0.01f);
        const float wake_per_sec = span / 0.10f;
        const float dim_per_sec = span / 0.35f;
        if (!enabled || force_bright) {
            hold_sec_ = kHoldSec;
            invalid_sec_ = 0.0f;
            brightness_ = MoveToward(brightness_, kBrightBrightness, wake_per_sec * dt);
            return brightness_;
        }
        if (looking_at_secondary && gaze_valid) {
            hold_sec_ = kHoldSec;
            invalid_sec_ = 0.0f;
            brightness_ = MoveToward(brightness_, kBrightBrightness, wake_per_sec * dt);
            return brightness_;
        }
        if (!gaze_valid) {
            invalid_sec_ += dt;
            if (invalid_sec_ < kLostTrackingSec) {
                // Likely an eye blink: hold current brightness steady.
                return brightness_;
            }
            // Eye tracking lost for >650 ms: fail-safe back to bright.
            brightness_ = MoveToward(brightness_, kBrightBrightness, wake_per_sec * dt);
            return brightness_;
        }
        // Gaze is valid and NOT on the secondary screen.
        invalid_sec_ = 0.0f;
        if (hold_sec_ > 0.0f) {
            hold_sec_ = std::max(0.0f, hold_sec_ - dt);
            return brightness_;
        }
        brightness_ = MoveToward(brightness_, dim, dim_per_sec * dt);
        return brightness_;
    }

    void Reset() {
        brightness_ = kBrightBrightness;
        hold_sec_ = kHoldSec;
        invalid_sec_ = 0.0f;
    }

    float brightness() const {
        return brightness_;
    }

private:
    static float MoveToward(float current, float target, float max_delta) {
        if (current < target) {
            return std::min(current + max_delta, target);
        }
        return std::max(current - max_delta, target);
    }

    float brightness_ = kBrightBrightness;
    float hold_sec_ = kHoldSec;
    float invalid_sec_ = 0.0f;
};

} // namespace FrameXr
