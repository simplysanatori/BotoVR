// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// Refer to the license.txt file included.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "VideoCommon/VR/FrameUI/types.h"

// The mouse in VR, from Azahar VR, pure logic (no evdev, OpenXR or settings): mouse_feed.h reads the
// mouse's running totals (MouseRaw), MouseLogic turns them into one frame of input (MouseFrame: the
// motion, the inputs held, Open Menu, the mode-switch chord) and, in Pointer mode, MousePointer
// (mouse_pointer.h) into a ray that stands in for a controller's.
//
// Two modes (Mouse Mode):
//   Secondary Screen  a Wii U game: the mouse moves a cursor on the GamePad's screen (relative, kept on
//                     it). Left Click touches there, held it drags; with Recentre at Edge a drag that
//                     runs into an edge lifts and touches again at the middle (WiiUTouchpad.h).
//   Pointer           the mouse turns a ray about you (yaw and pitch, fixed in the room) that works
//                     the menu, the screens and the grab bars as a controller's beam does: Left Click
//                     is its trigger. Picking up the controller hands it back; moving the mouse on
//                     purpose takes it again.
// Left and Right Click held together for 3 s switch between them (pressed within 80 ms of each other:
// both are let go for the game at once). Middle Click opens and closes the menu.
// Boto VR: no Trackball, and no mapping of the other inputs to the console's buttons.
namespace FrameXr::Input {

/// The inputs a mouse gives.
enum class MouseInput : int {
    LeftClick,
    RightClick,
    MiddleClick,
    Back,
    Forward,
    WheelUp,
    WheelDown,
    Count,
};
constexpr int kNumMouseInputs = static_cast<int>(MouseInput::Count);
/// The buttons as the kernel has them: left, right, middle, side (Back), extra (Forward).
constexpr int kNumMouseButtons = 5;

/// A source's mouse as running totals since it started, so each reader takes its own deltas.
struct MouseRaw {
    bool present = false; ///< a mouse is connected
    int64_t x = 0;        ///< counts, right positive
    int64_t y = 0;        ///< counts, down positive
    int64_t wheel_up = 0; ///< notches
    int64_t wheel_down = 0;
    std::array<bool, kNumMouseButtons> buttons{};
};

enum class MouseMode : uint8_t { SecondaryScreen = 0, Pointer = 1 };
constexpr MouseMode MouseModeFrom(int value) {
    return value == 1 ? MouseMode::Pointer : MouseMode::SecondaryScreen;
}

/// Cursor Speed: five steps, the middle one Normal. It scales the mouse's counts in both modes.
constexpr int kNumCursorSpeeds = 5;
constexpr int kCursorSpeedNormal = 2;
/// How much faster than Normal: 0.5, 0.7, 1, 1.4, 2.
float CursorSpeedScale(int speed);
/// Secondary Screen: shares of the screen's width per count (0.3 of 320 at Normal, as on a 3DS).
float MouseScreenGain(int speed);
/// Pointer: degrees per count (Frametop's 0.03 at Normal).
float MousePointerGain(int speed);
/// Which hand's place the Pointer's ray takes: the right one when its controller is off or asleep,
/// else the left one when that is, else the right one (shared with its controller: the one used last
/// has it). A controller in the other hand keeps its own ray.
int MousePointerHand(bool left_active, bool right_active);

/// One display frame of the mouse.
struct MouseFrame {
    bool present = false;
    Vec2f motion; ///< counts since the last frame (right, down)
    /// The inputs held for the game (and the touch, and Open Menu): after the chord and after a
    /// release (what is held then stays away until let go); a wheel notch is a short press.
    std::array<bool, kNumMouseInputs> held{};
    bool open_menu = false; ///< the Open Menu input went down
    /// Left and Right Click held together: how far (0..1) the hold that switches the mode is.
    float chord = 0.0f;
    bool switch_mode = false; ///< the hold completed this frame
    bool used = false;        ///< moved or pressed this frame
    int speed = kCursorSpeedNormal;
    bool Held(MouseInput input) const {
        return held[static_cast<std::size_t>(input)];
    }
    bool Touch() const {
        return Held(MouseInput::LeftClick);
    }
};

class MouseLogic {
public:
    /// Left and Right Click go to the game at once; the other one going down within this long
    /// is the chord: both are let go for the game at that moment (it may have seen a tap shorter
    /// than this) and stay away until let go.
    static constexpr int64_t kChordWindowNs = 80'000'000;
    /// The chord held this long switches the mode.
    static constexpr int64_t kChordHoldNs = 3'000'000'000;
    /// A wheel notch presses for kNotchOnNs, then lets go for kNotchOffNs before the next one.
    static constexpr int64_t kNotchOnNs = 50'000'000;
    static constexpr int64_t kNotchOffNs = 40'000'000;
    static constexpr int kMaxNotches = 4;

    MouseFrame Update(const MouseRaw& raw, int64_t now_ns);
    /// Everything held now stays away until let go (the menu closed, another mode).
    void Release();

private:
    struct Notches {
        int64_t queued = 0;
        bool on = false;
        int64_t until = 0;
    };
    bool Step(Notches& n, int64_t added, int64_t now);

    bool seen_ = false;
    MouseRaw last_;
    std::array<bool, kNumMouseButtons> swallowed_{};
    std::array<int64_t, 2> down_since_{}; ///< Left, Right: when the press began, 0 none
    bool chord_ = false;
    bool chord_fired_ = false;
    int64_t chord_since_ = 0;
    Notches up_;
    Notches down_;
    bool open_menu_prev_ = false;
    bool release_wheel_ = false;
};

} // namespace FrameXr::Input
