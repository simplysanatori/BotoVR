// Copyright 2026 Boto VR
// SPDX-License-Identifier: GPL-2.0-or-later

#include <optional>
#include <vector>

#include <gtest/gtest.h>

#include "Core/HW/WiiUTouchpad.h"

using namespace WiiUPads;
using Sample = Touchpad::Sample;

namespace
{
constexpr Sample AWAY{};
constexpr Sample FINGER{.contact = true, .click = false, .x = 0.25f, .y = 0.75f};
constexpr Sample PRESSED{.contact = true, .click = true, .x = 0.5f, .y = 0.1f};
}  // namespace

TEST(WiiUTouchpad, AFingerTouches)
{
  Touchpad pad;
  // One that was there from the start has to let go first.
  pad.Update(FINGER, TouchpadMode::Tap);
  EXPECT_FALSE(pad.GetTouch());
  EXPECT_TRUE(pad.IsPointing());
  pad.Update(AWAY, TouchpadMode::Tap);
  pad.Update(FINGER, TouchpadMode::Tap);
  EXPECT_EQ(pad.GetTouch(), (TouchPoint{0.25f, 0.75f}));
  pad.Update(PRESSED, TouchpadMode::Tap);
  EXPECT_EQ(pad.GetTouch(), (TouchPoint{0.5f, 0.1f}));
  // Unplugged, or the screen is hidden.
  pad.Update(std::nullopt, TouchpadMode::Tap);
  EXPECT_FALSE(pad.GetTouch());
  EXPECT_FALSE(pad.IsThere());
}

TEST(WiiUTouchpad, APressTouches)
{
  Touchpad pad;
  pad.Update(AWAY, TouchpadMode::Click);
  pad.Update(FINGER, TouchpadMode::Click);
  EXPECT_FALSE(pad.GetTouch());
  EXPECT_EQ(pad.GetPoint(), (TouchPoint{0.25f, 0.75f}));
  pad.Update(PRESSED, TouchpadMode::Click);
  EXPECT_EQ(pad.GetTouch(), (TouchPoint{0.5f, 0.1f}));
  // The pad loses the finger while it is still pressed.
  pad.Update(Sample{.click = true}, TouchpadMode::Click);
  EXPECT_EQ(pad.GetTouch(), (TouchPoint{0.5f, 0.1f}));
  pad.Update(FINGER, TouchpadMode::Click);
  EXPECT_FALSE(pad.GetTouch());
}

// A drag that reaches the edge lifts for a moment and goes on from the middle.
TEST(WiiUTouchpad, ADragGoesOnFromTheMiddle)
{
  const auto finger = [](float x) { return Sample{.contact = true, .x = x, .y = 0.5f}; };
  Touchpad pad;
  pad.Update(AWAY, TouchpadMode::Tap, true, 0);
  // One that begins at the edge stays.
  pad.Update(finger(1.0f), TouchpadMode::Tap, true, 0);
  EXPECT_EQ(pad.GetTouch(), (TouchPoint{1.0f, 0.5f}));
  pad.Update(finger(0.75f), TouchpadMode::Tap, true, 0);
  pad.Update(finger(1.0f), TouchpadMode::Tap, true, 0);
  EXPECT_FALSE(pad.GetTouch());
  EXPECT_EQ(pad.GetPoint(), (TouchPoint{0.5f, 0.5f}));
  pad.Update(finger(0.75f), TouchpadMode::Tap, true, RECENTRE_GAP_NS);
  EXPECT_EQ(pad.GetTouch(), (TouchPoint{0.25f, 0.5f}));
  // The next finger is where it is.
  pad.Update(AWAY, TouchpadMode::Tap, true, RECENTRE_GAP_NS);
  pad.Update(finger(0.75f), TouchpadMode::Tap, true, RECENTRE_GAP_NS);
  EXPECT_EQ(pad.GetTouch(), (TouchPoint{0.75f, 0.5f}));
  // Off: held at the edge.
  pad.Update(finger(1.0f), TouchpadMode::Tap, false, RECENTRE_GAP_NS);
  EXPECT_EQ(pad.GetTouch(), (TouchPoint{1.0f, 0.5f}));
}

TEST(WiiUTouchpad, TheMousesCursor)
{
  MouseCursor cursor;
  MouseCursor::Input input{.on = true, .down = true, .recentre = true};
  // Held from the start: it has to let go first.
  cursor.Update(input, 0);
  EXPECT_FALSE(cursor.GetTouch());
  input.down = false;
  input.motion = {0.25f, -0.25f};
  cursor.Update(input, 0);
  EXPECT_FALSE(cursor.GetTouch());
  EXPECT_EQ(cursor.GetPoint(), (TouchPoint{0.75f, 0.25f}));
  // It stays on the screen.
  cursor.Update(input, 0);
  cursor.Update(input, 0);
  EXPECT_EQ(cursor.GetPoint(), (TouchPoint{1.0f, 0.0f}));
  // A click at the edge touches there, and a drag past it goes on from the middle.
  input.down = true;
  input.motion = {};
  cursor.Update(input, 0);
  EXPECT_EQ(cursor.GetTouch(), (TouchPoint{1.0f, 0.0f}));
  input.motion = {0.25f, 0.0f};
  cursor.Update(input, 0);
  EXPECT_FALSE(cursor.GetTouch());
  input.motion = {};
  cursor.Update(input, RECENTRE_GAP_NS);
  EXPECT_EQ(cursor.GetTouch(), (TouchPoint{0.5f, 0.5f}));
  // Without Recentre at Edge it is held there.
  input.recentre = false;
  input.motion = {0.75f, 0.0f};
  cursor.Update(input, RECENTRE_GAP_NS);
  EXPECT_EQ(cursor.GetTouch(), (TouchPoint{1.0f, 0.5f}));
  // The screen is hidden.
  input.on = false;
  cursor.Update(input, RECENTRE_GAP_NS);
  EXPECT_FALSE(cursor.GetTouch());
}

TEST(WiiUTouchpad, TheSideThatWasChosen)
{
  using Pads = Touchpads;
  const auto touches = [](TouchpadSide side, std::vector<Sample> samples) {
    Pads pads;
    const Pads::Settings settings{.left_mode = TouchpadMode::Click, .side = side};
    pads.Update(std::vector<Sample>(samples.size()), true, settings);
    pads.Update(samples, true, settings);
    return std::pair(pads.Get(Pads::LEFT).GetTouch().has_value(),
                     pads.Get(Pads::RIGHT).GetTouch().has_value());
  };
  EXPECT_EQ(touches(TouchpadSide::Left, {FINGER, FINGER}), std::pair(true, false));
  EXPECT_EQ(touches(TouchpadSide::Right, {FINGER, FINGER}), std::pair(false, true));
  // The left one has its own way with Both only.
  EXPECT_EQ(touches(TouchpadSide::Both, {FINGER, FINGER}), std::pair(false, true));
  EXPECT_EQ(touches(TouchpadSide::Both, {PRESSED, FINGER}), std::pair(true, true));
  // The only one there is.
  EXPECT_EQ(touches(TouchpadSide::Left, {FINGER}), std::pair(false, true));
}

TEST(WiiUTouchpad, TheDot)
{
  Touchpads pads;
  const Touchpads::Settings settings{.side = TouchpadSide::Both};
  pads.Update({AWAY, AWAY}, true, settings);
  EXPECT_FALSE(pads.GetDot({}, {}, PointerDot::Always));
  pads.Update({AWAY, FINGER}, true, settings);
  EXPECT_EQ(pads.GetDot({}, {}, PointerDot::WhileTouching), (TouchPoint{0.25f, 0.75f}));
  EXPECT_FALSE(pads.GetDot({}, {}, PointerDot::Off));
  // The one touched last.
  pads.Update({PRESSED, FINGER}, true, settings);
  EXPECT_EQ(pads.GetDot({}, {}, PointerDot::WhileTouching), (TouchPoint{0.5f, 0.1f}));
  pads.Update({AWAY, AWAY}, true, settings);
  EXPECT_FALSE(pads.GetDot({}, {}, PointerDot::WhileTouching));
  EXPECT_EQ(pads.GetDot({}, {}, PointerDot::Always), (TouchPoint{0.5f, 0.1f}));
  // Not on a hidden screen.
  pads.Update({AWAY, AWAY}, false, settings);
  EXPECT_FALSE(pads.GetDot({}, {}, PointerDot::Always));
}

TEST(WiiUTouchpad, TheMousesDot)
{
  Touchpads pads;
  using Mouse = Touchpads::Mouse;
  const Mouse moved{{0.1f, 0.2f}, true}, still{{0.1f, 0.2f}, false};
  EXPECT_EQ(pads.GetDot({}, moved, PointerDot::WhileTouching), moved.point);
  EXPECT_FALSE(pads.GetDot({}, still, PointerDot::WhileTouching));
  EXPECT_EQ(pads.GetDot({}, still, PointerDot::Always), still.point);
  EXPECT_FALSE(pads.GetDot({}, moved, PointerDot::Off));
  // Held where it is.
  EXPECT_EQ(pads.GetDot(Touchpads::MOUSE, still, PointerDot::WhileTouching), still.point);
  // A finger goes first.
  pads.Update({FINGER}, true, {});
  EXPECT_EQ(pads.GetDot({}, moved, PointerDot::WhileTouching), (TouchPoint{0.25f, 0.75f}));
}

TEST(WiiUTouchpad, TheLastToBeginTouches)
{
  TouchOwner<3> owner;
  const TouchPoint a{0.1f, 0.1f}, b{0.2f, 0.2f}, c{0.3f, 0.3f};
  owner.Set(0, a);
  EXPECT_EQ(owner.Get(), a);
  owner.Set(1, b);
  EXPECT_EQ(owner.Get(), b);
  owner.Set(0, c);
  EXPECT_EQ(owner.Get(), b);
  // The first one stayed down: it has to touch again.
  owner.Set(1, std::nullopt);
  EXPECT_FALSE(owner.Get());
  owner.Set(0, a);
  EXPECT_FALSE(owner.Get());
  owner.Set(0, std::nullopt);
  owner.Set(0, a);
  EXPECT_EQ(owner.Get(), a);
}
