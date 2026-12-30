// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version

// The mouse in the headset. From Azahar VR's tests (tests/frame_xr/mouse.cpp).

#include <cmath>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "VideoCommon/VR/FrameUI/geometry.h"
#include "VideoCommon/VR/FrameUI/mouse.h"
#include "VideoCommon/VR/FrameUI/mouse_devices.h"
#include "VideoCommon/VR/FrameUI/mouse_pointer.h"

using namespace FrameXr::Input;

namespace
{
constexpr int64_t MS = 1'000'000;

struct Rig
{
  MouseLogic logic;
  MouseRaw raw;
  int64_t now = 1'000 * MS;

  Rig()
  {
    raw.present = true;
    Step(0);
  }
  MouseFrame Step(int64_t ms)
  {
    now += ms * MS;
    return logic.Update(raw, now);
  }
};
}  // namespace

TEST(VRMouse, AClickGoesAtOnceAndAChordLetsBothGo)
{
  Rig r;
  r.raw.buttons[1] = true;
  EXPECT_TRUE(r.Step(10).Held(MouseInput::RightClick));
  EXPECT_TRUE(r.Step(200).Held(MouseInput::RightClick));
  r.raw.buttons[1] = false;
  EXPECT_FALSE(r.Step(10).Held(MouseInput::RightClick));

  // Left, then Right 40 ms later: both let go, and the ring starts.
  r.raw.buttons[0] = true;
  EXPECT_TRUE(r.Step(10).Touch());
  EXPECT_TRUE(r.Step(30).Touch());
  r.raw.buttons[1] = true;
  MouseFrame f = r.Step(10);
  EXPECT_FALSE(f.Touch());
  EXPECT_FALSE(f.Held(MouseInput::RightClick));
  EXPECT_FLOAT_EQ(r.Step(1500).chord, 0.5f);
  EXPECT_TRUE(r.Step(1500).switch_mode);
  f = r.Step(500);
  EXPECT_FALSE(f.switch_mode);  // once
  EXPECT_FLOAT_EQ(f.chord, 0.0f);
  r.raw.buttons[0] = false;
  EXPECT_FALSE(r.Step(10).Held(MouseInput::RightClick));  // stays away until let go
  r.raw.buttons[1] = false;
  r.Step(10);

  // Let go early: no switch.
  r.raw.buttons[0] = r.raw.buttons[1] = true;
  EXPECT_FALSE(r.Step(10).Touch());
  EXPECT_GT(r.Step(2000).chord, 0.6f);
  r.raw.buttons[1] = false;
  f = r.Step(10);
  EXPECT_FALSE(f.switch_mode);
  EXPECT_FLOAT_EQ(f.chord, 0.0f);
  EXPECT_FALSE(f.Touch());
  r.raw.buttons[0] = false;
  r.Step(10);

  // One that was held for a while is no chord.
  r.raw.buttons[1] = true;
  r.Step(10);
  r.Step(100);
  r.raw.buttons[0] = true;
  f = r.Step(10);
  EXPECT_TRUE(f.Held(MouseInput::RightClick));
  EXPECT_TRUE(f.Touch());
}

TEST(VRMouse, TheWheelTheMenuAndARelease)
{
  Rig r;
  r.raw.wheel_up += 2;
  EXPECT_TRUE(r.Step(10).Held(MouseInput::WheelUp));
  EXPECT_FALSE(r.Step(60).Held(MouseInput::WheelUp));
  EXPECT_TRUE(r.Step(50).Held(MouseInput::WheelUp));
  EXPECT_FALSE(r.Step(60).Held(MouseInput::WheelUp));
  EXPECT_FALSE(r.Step(60).Held(MouseInput::WheelUp));

  r.raw.buttons[2] = true;
  EXPECT_TRUE(r.Step(10).open_menu);
  EXPECT_FALSE(r.Step(10).open_menu);
  r.raw.buttons[2] = false;
  r.Step(10);

  // Held as the menu closes: not the game's until it is pressed again.
  r.raw.buttons[0] = true;
  EXPECT_TRUE(r.Step(10).Touch());
  r.logic.Release();
  EXPECT_FALSE(r.Step(10).Touch());
  r.raw.buttons[0] = false;
  r.Step(10);
  r.raw.buttons[0] = true;
  EXPECT_TRUE(r.Step(10).Touch());

  r.raw.x += 30;
  r.raw.y -= 4;
  MouseFrame f = r.Step(10);
  EXPECT_FLOAT_EQ(f.motion.x, 30.0f);
  EXPECT_FLOAT_EQ(f.motion.y, -4.0f);
  EXPECT_TRUE(f.used);

  // One that comes back: nothing it did meanwhile counts.
  r.raw.present = false;
  r.Step(10);
  r.raw.present = true;
  r.raw.x += 500;
  f = r.Step(10);
  EXPECT_FLOAT_EQ(f.motion.x, 0.0f);
  EXPECT_FALSE(f.Touch());
}

TEST(VRMouse, ThePointersRay)
{
  MousePointer p;
  MouseFrame m;
  m.present = true;
  MousePointer::Controller real;
  Posef head;
  head.position = {0.0f, 1.6f, 0.0f};
  int64_t now = 1'000 * MS;
  const auto step = [&](float dx, float dy, int64_t ms = 10) {
    now += ms * MS;
    m.motion = {dx, dy};
    m.used = dx != 0.0f || dy != 0.0f;
    return p.Update(m, true, real, head, true, now);
  };
  // A desk that shakes doesn't wake it.
  EXPECT_FALSE(step(5, 0).active);
  EXPECT_FALSE(step(5, 0).active);
  MousePointer::Result r = step(40, 0);
  ASSERT_TRUE(r.active);
  EXPECT_TRUE(r.took);
  EXPECT_FLOAT_EQ(r.aim.position.y, 1.6f);
  // From where you look, 40 counts to the right.
  EXPECT_NEAR(p.yaw_deg(), -1.2f, 0.01f);
  r = step(-1000, -1000);
  EXPECT_NEAR(p.yaw_deg(), 28.8f, 0.01f);
  EXPECT_NEAR(p.pitch_deg(), 30.0f, 0.01f);
  EXPECT_NEAR(Rotate(r.aim.orientation, {0.0f, 0.0f, -1.0f}).y, 0.5f, 1e-3f);
  step(0, -100000);
  EXPECT_FLOAT_EQ(p.pitch_deg(), MousePointer::kPitchClampDeg);

  EXPECT_TRUE(p.PlaceDot(2.0f, {0.0f, 0.0f, 1.0f}, false, head.position).on_panel);
  EXPECT_TRUE(p.PlaceDot(-1.0f, {}, false, head.position).shown);

  // The controller is picked up: it has its ray back.
  real.active = true;
  real.aim.position = {0.2f, 1.0f, -0.3f};
  step(0, 0, 600);
  ASSERT_TRUE(p.active());
  for (int i = 0; i < 20 && p.active(); i++)
  {
    real.aim.position.x += 0.01f;  // 1 m/s
    step(0, 0, 10);
  }
  EXPECT_FALSE(p.active());
  m.motion = {200, 0};
  EXPECT_FALSE(p.Update(m, false, real, head, true, now += 10 * MS).active);
}

TEST(VRMouse, SpeedAndHand)
{
  EXPECT_FLOAT_EQ(CursorSpeedScale(kCursorSpeedNormal), 1.0f);
  EXPECT_FLOAT_EQ(CursorSpeedScale(0), 0.5f);
  EXPECT_FLOAT_EQ(CursorSpeedScale(9), 2.0f);
  EXPECT_FLOAT_EQ(MousePointerGain(kCursorSpeedNormal), 0.03f);

  constexpr int LEFT = 0, RIGHT = 1;
  EXPECT_EQ(MousePointerHand(false, false), RIGHT);
  EXPECT_EQ(MousePointerHand(true, false), RIGHT);
  EXPECT_EQ(MousePointerHand(false, true), LEFT);
  EXPECT_EQ(MousePointerHand(true, true), RIGHT);
}

TEST(VRMouse, WhichDevicesAreMice)
{
  // A keyboard with a mouse node of its own, a Bluetooth mouse without a mouse handler, a USB
  // receiver's, a touchpad, Valve's, one with only a wheel, Frametop's.
  const std::string text = R"(I: Bus=0005 Vendor=3434 Product=0610 Version=0132
N: Name="Keychron Q1 Pro Keyboard"
P: Phys=00:11:22:33:44:55
U: Uniq=aa:aa:aa:00:00:01
H: Handlers=sysrq kbd leds event5
B: EV=12001f
B: KEY=3f00733fff 0 0 483ffff17aff32d bfd4444600000000 1 130ff38b17d007 ffff7bfad9415fff ffbeffdfffefffff fffffffffffffffe
B: REL=1040
B: LED=1f

I: Bus=0005 Vendor=3434 Product=0610 Version=0132
N: Name="Keychron Q1 Pro Mouse"
P: Phys=00:11:22:33:44:55
U: Uniq=aa:aa:aa:00:00:01
H: Handlers=event6
B: EV=17
B: KEY=1f0000 0 0 0 0
B: REL=1943

I: Bus=0005 Vendor=046d Product=b023 Version=0015
N: Name="MX Master 3 Mouse"
P: Phys=00:11:22:33:44:55
U: Uniq=bb:bb:bb:00:00:02
H: Handlers=event8
B: EV=17
B: KEY=ffff0000 0 0 0 0
B: REL=1943

I: Bus=0003 Vendor=046d Product=c52b Version=0111
N: Name="Logitech USB Receiver Mouse"
P: Phys=usb-xhci-hcd.1-1/input2
U: Uniq=
H: Handlers=event9
B: EV=17
B: KEY=ffff0000 0 0 0 0
B: REL=1943

I: Bus=0018 Vendor=06cb Product=7e7e Version=0100
N: Name="SYNA Touchpad"
H: Handlers=event10 mouse3
B: EV=b
B: KEY=e520 10000 0 0 0 0
B: ABS=260800000000003

I: Bus=0003 Vendor=28de Product=1205 Version=0111
N: Name="Valve Software Steam Deck Mouse"
H: Handlers=event11 mouse1
B: EV=17
B: KEY=70000 0 0 0 0
B: REL=903

I: Bus=0003 Vendor=1234 Product=0001 Version=0001
N: Name="Wheel Only Mouse"
H: Handlers=event12
B: EV=7
B: REL=3

I: Bus=0006 Vendor=4d44 Product=0001 Version=0001
N: Name="frametop virtual mouse"
H: Handlers=event13
B: EV=7
B: KEY=1f0000 0 0 0 0
B: REL=1943
)";
  const std::vector<MouseCandidate> all = ClassifyInputDevices(text);
  ASSERT_EQ(all.size(), 8u);
  EXPECT_EQ(all[0].verdict, MouseVerdict::NoMotion);
  EXPECT_EQ(all[1].verdict, MouseVerdict::Companion);
  EXPECT_TRUE(all[1].info.companion);
  EXPECT_EQ(all[2].verdict, MouseVerdict::Mouse);
  EXPECT_EQ(all[2].info.event, "event8");
  EXPECT_NE(all[1].info.group, all[2].info.group);
  EXPECT_EQ(all[3].verdict, MouseVerdict::Mouse);
  EXPECT_EQ(all[4].verdict, MouseVerdict::NoMotion);
  EXPECT_EQ(all[5].verdict, MouseVerdict::Valve);
  EXPECT_EQ(all[6].verdict, MouseVerdict::NoButton);
  EXPECT_EQ(all[7].verdict, MouseVerdict::Relay);
  EXPECT_TRUE(ClassifyInputDevices("").empty());
}
