// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cmath>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <fmt/format.h>
#include <gtest/gtest.h>

#include "Common/Config/Config.h"
#include "Common/FileUtil.h"
#include "Core/Autosave.h"
#include "Core/Config/GraphicsSettings.h"
#include "Core/Config/MainSettings.h"
#include "Core/Config/WiimoteSettings.h"
#include "Core/ConfigLoaders/BaseConfigLoader.h"
#include "Core/ConfigManager.h"
#include "Core/GameSettingScope.h"
#include "Core/HW/SI/SI_Device.h"
#include "Core/HW/Wiimote.h"
#include "Core/SelfUpdate/SelfUpdate.h"
#include "Core/VRWiiController.h"
#include "InputCommon/ControllerInterface/OpenXR/FrameControllerNames.h"
#include "VideoCommon/VR/FrameUI/GrabHint.h"
#include "VideoCommon/VR/FrameUI/MenuSettings.h"
#include "VideoCommon/VR/FrameUI/PadBindings.h"
#include "Common/VR/FlatShortcuts.h"
#include "Common/VR/PadFilter.h"
#include "VideoCommon/VR/FrameUI/ScreenPlacement.h"
#include "VideoCommon/VR/FrameUI/VrMenu.h"
#include "VideoCommon/VR/FrameUI/geometry.h"
#include "VideoCommon/VR/FrameUI/grab_rules.h"
#include "VideoCommon/VR/FrameUI/window_parallax.h"
#include "VideoCommon/VR/eye_foveation.h"
#include "VideoCommon/PostProcessing.h"
#include "VideoCommon/VideoConfig.h"
#include "UICommon/UICommon.h"

using namespace VR::UI;

namespace
{
constexpr s64 MS = 1'000'000;

// Holds `set` for `ms` at 90 Hz and counts what it did.
struct Pad
{
  PadFilter filter;
  Controllers raw{};
  Controllers seen{};
  s64 now = 1'000 * MS;
  bool blocked = false;
  int grab = -1;
  int stats = -1;
  int menus = 0, stops = 0, saves = 0, loads = 0, resets = 0, fasts = 0, switches = 0, vr_flats = 0;
  bool game_menu = false, game_view = false, game_bumper = false, game_trigger = false;
  bool stopping = false;

  // A session begins with the VR / Flat chord latched: a second with nothing held arms it.
  explicit Pad(bool warm = true)
  {
    if (warm)
      Run(1100);
  }

  void Run(int ms)
  {
    for (const s64 end = now + ms * MS; now < end; now += 11 * MS)
    {
      seen = raw;
      const PadEvents e = filter.Update(&seen, now, blocked, grab, stats);
      menus += e.open_menu;
      stops += e.stop;
      saves += e.quick_save;
      loads += e.quick_load;
      resets += e.reset_screen;
      fasts += e.fast_forward;
      switches += e.switch_mode;
      vr_flats += e.vr_flat;
      stopping |= e.stopping;
      game_menu |= seen[1].menu_button;
      game_view |= seen[0].view_button;
      game_bumper |= seen[0].bumper_button || seen[1].bumper_button;
      game_trigger |= seen[1].trigger_value > 0.0f;
    }
  }
  void ClearSeen() { game_menu = game_view = game_bumper = game_trigger = stopping = false; }
};

// Every page of the menu, the lists at their top, middle and end.
std::vector<MenuState> GetPages(bool immersive)
{
  std::vector<MenuState> pages;
  MenuState base;
  base.settings.immersive = immersive;
  base.settings.has_game = true;
  for (const MenuTab tab : {MenuTab::Main, MenuTab::Stats, MenuTab::Controls, MenuTab::Mods})
  {
    for (const int page : {0, 1, 2})
    {
      MenuState s = base;
      s.tab = tab;
      s.controls_page = page == 1 ? 1 : 0;
      s.wii = page == 2;
      s.controller = 3;
      s.mods.resize(13);
      s.mods_page = page * 2;
      s.mods_changed = true;
      pages.push_back(s);
    }
  }
  for (const PadKind kind : {PadKind::GameCube, PadKind::WiiRemote, PadKind::WiiRemoteSideways,
                             PadKind::WiiNunchuk, PadKind::WiiClassic})
  {
    for (const PadTarget listening : {PadTarget::None, PadTarget::A})
    {
      MenuState s = base;
      s.tab = MenuTab::Controls;
      s.page = MenuPage::EditControls;
      s.pad = kind;
      s.edit.listening = listening;
      s.edit.countdown = 3;
      pages.push_back(s);
    }
  }
  for (std::size_t i = 0; i < static_cast<std::size_t>(MenuSection::Stats); ++i)
  {
    MenuState s = base;
    s.section = static_cast<MenuSection>(i);
    s.tab = s.section == MenuSection::Screen ? MenuTab::Position :
            s.section == MenuSection::Online ? MenuTab::Online :
                                               MenuTab::Settings;
    const float most = VrMenu::GetList(s)->bar.max_scroll;
    for (const float scroll : {0.0f, most * 0.5f, most})
    {
      s.scroll[i] = scroll;
      pages.push_back(s);
    }
  }
  return pages;
}

FrameXr::Menu::Rect GetVisible(const MenuWidget& w)
{
  FrameXr::Menu::Rect r = w.rect;
  if (w.clipped)
  {
    r = {std::max(r.x0, w.clip.x0), std::max(r.y0, w.clip.y0), std::min(r.x1, w.clip.x1),
         std::min(r.y1, w.clip.y1)};
  }
  return r;
}

bool Overlaps(const FrameXr::Menu::Rect& a, const FrameXr::Menu::Rect& b)
{
  return std::min(a.x1, b.x1) - std::max(a.x0, b.x0) > 0.01f &&
         std::min(a.y1, b.y1) - std::max(a.y0, b.y0) > 0.01f;
}

const MenuWidget* FindSetting(const std::vector<MenuWidget>& widgets, SettingId id)
{
  const auto it = std::ranges::find_if(widgets, [id](const MenuWidget& w) {
    return w.item == MenuItem::Setting && w.index == static_cast<int>(id);
  });
  return it != widgets.end() ? &*it : nullptr;
}
}  // namespace

TEST(VRFrameUI, MenuTapAndHold)
{
  Pad pad;
  pad.raw[1].menu_button = true;
  pad.Run(150);
  EXPECT_FALSE(pad.game_menu);
  pad.raw[1].menu_button = false;
  pad.Run(50);
  EXPECT_TRUE(pad.game_menu);
  pad.Run(300);
  pad.ClearSeen();
  pad.Run(100);
  EXPECT_FALSE(pad.game_menu);
  EXPECT_EQ(pad.menus, 0);

  pad.raw[1].menu_button = true;
  pad.Run(1500);
  EXPECT_EQ(pad.menus, 1);
  pad.raw[1].menu_button = false;
  pad.ClearSeen();
  pad.Run(300);
  EXPECT_FALSE(pad.game_menu);
}

TEST(VRFrameUI, ViewTapAndStop)
{
  Pad pad;
  pad.raw[0].view_button = true;
  pad.Run(200);
  EXPECT_FALSE(pad.game_view);
  pad.raw[0].view_button = false;
  pad.Run(50);
  EXPECT_TRUE(pad.game_view);
  pad.Run(300);

  pad.ClearSeen();
  pad.raw[0].view_button = true;
  pad.Run(1000);
  EXPECT_TRUE(pad.stopping);
  EXPECT_EQ(pad.stops, 0);
  pad.Run(700);
  EXPECT_EQ(pad.stops, 1);
  EXPECT_FALSE(pad.game_view);
}

TEST(VRFrameUI, ViewCombinations)
{
  Pad pad;
  pad.raw[0].view_button = true;
  pad.Run(100);
  pad.raw[1].bumper_button = true;
  pad.Run(200);
  EXPECT_EQ(pad.saves, 0);
  pad.raw[1].bumper_button = false;
  pad.Run(100);
  EXPECT_EQ(pad.saves, 1);

  // A brush of the left bumper loads nothing.
  pad.raw[0].bumper_button = true;
  pad.Run(200);
  pad.raw[0].bumper_button = false;
  pad.Run(100);
  EXPECT_EQ(pad.loads, 0);
  pad.raw[0].bumper_button = true;
  pad.Run(1200);
  EXPECT_EQ(pad.loads, 1);
  pad.raw[0].bumper_button = false;

  pad.raw[1].trigger_value = 1.0f;
  pad.Run(200);
  EXPECT_EQ(pad.fasts, 0);
  pad.raw[1].trigger_value = 0.0f;
  pad.Run(100);
  EXPECT_EQ(pad.fasts, 1);

  pad.raw[0].view_button = false;
  pad.Run(500);
  EXPECT_EQ(pad.stops, 0);
  EXPECT_FALSE(pad.game_view);
  EXPECT_FALSE(pad.game_bumper);
  EXPECT_FALSE(pad.game_trigger);
}

TEST(VRFrameUI, WhatWasDownBeforeViewIsTheGames)
{
  Pad pad;
  pad.raw[1].trigger_value = 1.0f;
  pad.raw[1].bumper_button = true;
  pad.Run(200);
  pad.raw[0].view_button = true;
  pad.Run(300);
  pad.raw[1].trigger_value = 0.0f;
  pad.raw[1].bumper_button = false;
  pad.Run(100);
  EXPECT_EQ(pad.saves, 0);
  EXPECT_EQ(pad.fasts, 0);
  EXPECT_TRUE(pad.game_bumper);
  EXPECT_TRUE(pad.game_trigger);
}

TEST(VRFrameUI, VrFlatChord)
{
  Pad pad;
  const auto chord = [&pad](bool down) {
    pad.raw[0].bumper_button = pad.raw[1].bumper_button = down;
    pad.Run(100);
    pad.raw[0].view_button = down;
    pad.Run(50);
    pad.raw[1].menu_button = down;
  };
  chord(true);
  pad.Run(3000);
  EXPECT_EQ(pad.vr_flats, 1);
  EXPECT_EQ(pad.switches, 0);
  EXPECT_EQ(pad.stops, 0);
  EXPECT_EQ(pad.menus, 0);
  EXPECT_EQ(pad.loads, 0);
  EXPECT_EQ(pad.saves, 0);
  EXPECT_FALSE(pad.game_menu);
  EXPECT_FALSE(pad.game_view);

  chord(false);
  pad.Run(1100);
  chord(true);
  pad.Run(200);
  EXPECT_EQ(pad.vr_flats, 2);

  // Made again within a second of the last: nothing, and the game does not get the four.
  chord(false);
  pad.Run(100);
  pad.ClearSeen();
  chord(true);
  pad.Run(1500);
  EXPECT_EQ(pad.vr_flats, 2);
  EXPECT_FALSE(pad.game_bumper);
  EXPECT_FALSE(pad.game_menu);
  // All four up, a second after the last: it fires again.
  chord(false);
  pad.Run(100);
  chord(true);
  pad.Run(100);
  EXPECT_EQ(pad.vr_flats, 3);
}

// In every order and slowly, it only switches: nothing is stopped, saved or loaded.
TEST(VRFrameUI, VrFlatChordSlowlyInAnyOrder)
{
  std::array<int, 4> order{0, 1, 2, 3};
  do
  {
    for (const int gap : {50, 2000})
    {
      Pad pad;
      const std::array<bool*, 4> buttons{&pad.raw[0].bumper_button, &pad.raw[1].bumper_button,
                                         &pad.raw[0].view_button, &pad.raw[1].menu_button};
      // Two that are a shortcut of their own are not held long alone.
      const auto is_shortcut = [&] {
        const bool bumper = pad.raw[0].bumper_button != pad.raw[1].bumper_button;
        const bool view = pad.raw[0].view_button, menu = pad.raw[1].menu_button;
        return view != menu && !(pad.raw[0].bumper_button && pad.raw[1].bumper_button) &&
               (bumper || !pad.raw[0].bumper_button);
      };
      for (const int button : order)
      {
        *buttons[button] = true;
        pad.Run(is_shortcut() ? 50 : gap);
      }
      for (const int button : order)
      {
        *buttons[button] = false;
        pad.Run(100);
      }
      EXPECT_EQ(pad.vr_flats, 1);
      EXPECT_EQ(pad.stops, 0);
      EXPECT_EQ(pad.saves, 0);
      EXPECT_EQ(pad.loads, 0);
      EXPECT_EQ(pad.menus, 0);
    }
  } while (std::next_permutation(order.begin(), order.end()));
}

TEST(VRFrameUI, VrFlatChordOverTheMenu)
{
  Pad pad;
  pad.blocked = true;
  pad.Run(100);
  pad.raw[0].bumper_button = pad.raw[1].bumper_button = true;
  pad.Run(100);
  pad.raw[0].view_button = true;
  pad.Run(2000);
  EXPECT_EQ(pad.stops, 0);
  pad.raw[1].menu_button = true;
  pad.Run(500);
  EXPECT_EQ(pad.vr_flats, 1);
  // Closing the menu does not make it again.
  pad.blocked = false;
  pad.Run(1500);
  EXPECT_EQ(pad.vr_flats, 1);
  EXPECT_EQ(pad.stops, 0);
  EXPECT_FALSE(pad.game_bumper);
}

// Held as a session begins (the switch back to VR): no switch until let go and a second has passed.
TEST(VRFrameUI, VrFlatChordHeldAsTheSessionBegins)
{
  Pad pad(false);
  pad.raw[0].bumper_button = pad.raw[1].bumper_button = true;
  pad.raw[0].view_button = pad.raw[1].menu_button = true;
  pad.Run(2000);
  EXPECT_EQ(pad.vr_flats, 0);
  EXPECT_FALSE(pad.game_bumper);
  EXPECT_FALSE(pad.game_menu);
  EXPECT_FALSE(pad.game_view);
  pad.raw = {};
  pad.Run(1100);
  pad.raw[0].bumper_button = pad.raw[1].bumper_button = true;
  pad.raw[0].view_button = pad.raw[1].menu_button = true;
  pad.Run(100);
  EXPECT_EQ(pad.vr_flats, 1);
}

// Off (controllers made into the Frame's): the four do nothing together.
TEST(VRFrameUI, VrFlatChordOff)
{
  Pad pad;
  pad.filter.SetVrFlatChord(false);
  pad.filter.Reset();
  pad.raw[0].bumper_button = pad.raw[1].bumper_button = true;
  pad.raw[0].view_button = pad.raw[1].menu_button = true;
  pad.Run(500);
  EXPECT_EQ(pad.vr_flats, 0);
  EXPECT_EQ(pad.switches, 0);
}

TEST(VRFrameUI, MenuGivesBackOnlyWhatIsLetGo)
{
  Pad pad;
  pad.blocked = true;
  pad.raw[1].primary_button = true;
  pad.Run(100);
  EXPECT_FALSE(pad.seen[1].primary_button);
  pad.blocked = false;
  pad.Run(100);
  EXPECT_FALSE(pad.seen[1].primary_button);
  pad.raw[1].primary_button = false;
  pad.Run(50);
  pad.raw[1].primary_button = true;
  pad.Run(50);
  EXPECT_TRUE(pad.seen[1].primary_button);
}

TEST(VRFrameUI, ViewStopsFromTheMenu)
{
  Pad pad;
  pad.blocked = true;
  pad.raw[0].view_button = true;
  pad.Run(1000);
  EXPECT_TRUE(pad.stopping);
  EXPECT_EQ(pad.stops, 0);
  pad.Run(1500);
  EXPECT_EQ(pad.stops, 1);
  EXPECT_FALSE(pad.game_view);

  // Let go half way, or closed the menu half way: nothing.
  Pad other;
  other.blocked = true;
  other.raw[0].view_button = true;
  other.Run(1000);
  other.raw[0].view_button = false;
  other.Run(100);
  other.raw[0].view_button = true;
  other.Run(1000);
  other.blocked = false;
  other.Run(2000);
  EXPECT_EQ(other.stops, 0);
  EXPECT_FALSE(other.game_view);
}

TEST(VRFrameUI, GrabKeepsTheStickFromTheGame)
{
  Pad pad;
  pad.grab = 1;
  pad.raw[1].squeeze_value = 1.0f;
  pad.raw[1].thumbstick_y = 1.0f;
  pad.raw[0].thumbstick_y = 1.0f;
  pad.Run(100);
  EXPECT_EQ(pad.seen[1].thumbstick_y, 0.0f);
  EXPECT_EQ(pad.seen[1].squeeze_value, 0.0f);
  EXPECT_EQ(pad.seen[0].thumbstick_y, 1.0f);
  pad.grab = -1;
  pad.raw[1].squeeze_value = 0.0f;
  pad.Run(50);
  EXPECT_EQ(pad.seen[1].thumbstick_y, 0.0f);
  pad.raw[1].thumbstick_y = 0.0f;
  pad.Run(50);
  pad.raw[1].thumbstick_y = 1.0f;
  pad.Run(50);
  EXPECT_EQ(pad.seen[1].thumbstick_y, 1.0f);
}

TEST(VRFrameUI, StatsKeepTheGripAndTheStickFromTheGame)
{
  Pad p;
  p.raw[0].connected = p.raw[1].connected = true;
  p.Run(50);
  for (auto& c : p.raw)
  {
    c.squeeze_value = 1.0f;
    c.thumbstick_x = 0.7f;
    c.thumbstick_y = -0.9f;
  }
  p.raw[0].dpad_up = true;
  p.raw[1].trigger_value = 0.8f;
  p.raw[1].screen_hit.valid = true;
  p.stats = 1;
  p.Run(50);
  EXPECT_EQ(p.seen[1].squeeze_value, 0.0f);
  EXPECT_EQ(p.seen[1].thumbstick_x, 0.0f);
  EXPECT_EQ(p.seen[1].thumbstick_y, 0.0f);
  EXPECT_FALSE(p.seen[1].screen_hit.valid);
  // The other hand, the D-Pad and the rest are the game's.
  EXPECT_EQ(p.seen[0].squeeze_value, 1.0f);
  EXPECT_EQ(p.seen[0].thumbstick_x, 0.7f);
  EXPECT_TRUE(p.seen[0].dpad_up);
  EXPECT_EQ(p.seen[1].trigger_value, 0.8f);

  // Let go of, what is still held is not for the game.
  p.stats = -1;
  p.Run(50);
  EXPECT_EQ(p.seen[1].squeeze_value, 0.0f);
  EXPECT_EQ(p.seen[1].thumbstick_y, 0.0f);
  p.raw[1].squeeze_value = 0.0f;
  p.raw[1].thumbstick_x = p.raw[1].thumbstick_y = 0.0f;
  p.Run(50);
  p.raw[1].squeeze_value = 1.0f;
  p.raw[1].thumbstick_y = -0.9f;
  p.Run(50);
  EXPECT_EQ(p.seen[1].squeeze_value, 1.0f);
  EXPECT_EQ(p.seen[1].thumbstick_y, -0.9f);
}

TEST(VRFrameUI, ResetIsAHold)
{
  Pad pad;
  pad.raw[1].thumbstick_button = true;
  pad.Run(500);
  EXPECT_TRUE(pad.seen[1].thumbstick_button);
  pad.Run(800);
  EXPECT_EQ(pad.resets, 1);
  pad.raw[1].thumbstick_button = false;
  pad.Run(50);
  // Pushed in while turning: not a reset.
  pad.raw[1].thumbstick_x = 1.0f;
  pad.raw[1].thumbstick_button = true;
  pad.Run(1500);
  EXPECT_EQ(pad.resets, 1);
}

TEST(VRFrameUI, SwitchIsAHoldOfL3)
{
  Pad pad;
  pad.raw[0].thumbstick_button = true;
  pad.Run(900);
  EXPECT_TRUE(pad.seen[0].thumbstick_button);
  EXPECT_EQ(pad.switches, 0);
  pad.Run(200);
  EXPECT_EQ(pad.switches, 1);
  EXPECT_FALSE(pad.seen[0].thumbstick_button);
  // Once a hold.
  pad.Run(3000);
  EXPECT_EQ(pad.switches, 1);
  EXPECT_EQ(pad.resets, 0);
  pad.raw = {};
  pad.Run(50);
  // Pushed in while moving: the game's.
  pad.raw[0].thumbstick_y = 1.0f;
  pad.raw[0].thumbstick_button = true;
  pad.Run(1500);
  EXPECT_EQ(pad.switches, 1);
  EXPECT_TRUE(pad.seen[0].thumbstick_button);
}

// L3 Switches Immersive Mode off: the hold does nothing and the game keeps L3; R3 still resets.
TEST(VRFrameUI, L3HoldOffIsTheGames)
{
  Pad pad;
  pad.filter.SetL3SwitchesDisplay(false);
  pad.raw[0].thumbstick_button = true;
  pad.Run(3000);
  EXPECT_EQ(pad.switches, 0);
  EXPECT_TRUE(pad.seen[0].thumbstick_button);
  pad.raw = {};
  pad.Run(50);
  EXPECT_FALSE(pad.seen[0].thumbstick_button);
  pad.raw[1].thumbstick_button = true;
  pad.Run(1300);
  EXPECT_EQ(pad.resets, 1);
  EXPECT_FALSE(pad.seen[1].thumbstick_button);
}

// Kept by Reset, and on again: the hold switches once more.
TEST(VRFrameUI, L3HoldSettingKeptByReset)
{
  Pad pad;
  pad.filter.SetL3SwitchesDisplay(false);
  pad.filter.Reset();
  pad.Run(1100);
  pad.raw[0].thumbstick_button = true;
  pad.Run(1500);
  EXPECT_EQ(pad.switches, 0);
  EXPECT_TRUE(pad.seen[0].thumbstick_button);
  pad.raw = {};
  pad.Run(50);
  pad.filter.SetL3SwitchesDisplay(true);
  pad.raw[0].thumbstick_button = true;
  pad.Run(1200);
  EXPECT_EQ(pad.switches, 1);
  EXPECT_FALSE(pad.seen[0].thumbstick_button);
}

// Turned off mid-hold: no switch, and the click is the game's again.
TEST(VRFrameUI, L3HoldOffMidHold)
{
  Pad pad;
  pad.raw[0].thumbstick_button = true;
  pad.Run(500);
  pad.filter.SetL3SwitchesDisplay(false);
  pad.Run(1500);
  EXPECT_EQ(pad.switches, 0);
  EXPECT_TRUE(pad.seen[0].thumbstick_button);
}

TEST(VRFrameUI, GrabCarriesTheScreenUnderTheBeam)
{
  const ScreenAnchor anchor{{0.1f, 1.6f, 0.2f}, 0.3f};
  ScreenPlacement placement;
  FrameXr::Input::Ray ray{{0.3f, 1.2f, 0.0f}, {0.0f, 0.0f, -1.0f}};
  ScreenGrab grab;
  grab.Begin(anchor, placement, ray);
  const ScreenPlacement same = grab.Update(anchor, placement, ray);
  EXPECT_NEAR(same.yaw_deg, 0.0f, 1e-3f);
  EXPECT_NEAR(same.pitch_deg, 0.0f, 1e-3f);

  const float angle = 0.2f;
  ray.direction = {-std::sin(angle), 0.0f, -std::cos(angle)};
  const ScreenPlacement moved = grab.Update(anchor, placement, ray);
  EXPECT_GT(moved.yaw_deg, 5.0f);
  EXPECT_EQ(moved.distance, placement.distance);

  const ScreenPlacement nudged = grab.Nudge(moved, 0.5f);
  EXPECT_NEAR(nudged.yaw_deg, moved.yaw_deg + 0.5f, 1e-3f);
  EXPECT_NEAR(grab.Update(anchor, nudged, ray).yaw_deg, nudged.yaw_deg, 1e-2f);
}

TEST(VRFrameUI, NaturalShiftIsTheEyesApartAtInfinity)
{
  // 1 in NDC is half the screen. Right minus left eye, in metres on the screen.
  constexpr float WIDTH = 2.67f, EYES = 0.063f, DISTANCE = 2.0f, CONVERGENCE = 20.0f;
  const auto apart = [&](float w) {
    return 2.0f * NaturalShift(EYES, WIDTH) * (1.0f - CONVERGENCE / w) * WIDTH * 0.5f;
  };
  EXPECT_NEAR(apart(1e9f), EYES, 1e-5f);
  EXPECT_NEAR(apart(CONVERGENCE), 0.0f, 1e-6f);
  for (const float w : {10.0f, 40.0f, 200.0f})
    EXPECT_NEAR(DISTANCE / (1.0f - apart(w) / EYES), DISTANCE * w / CONVERGENCE, 1e-2f);
}

TEST(VRFrameUI, FlatSideBySideHasStereoscopic3DsEyes)
{
  // Without a headset: the headset's screen (Screen Size high, the game's shape) and its fallback
  // eyes, so the window gets the eyes a headset with those would.
  constexpr float HEIGHT = 1.5f, ASPECT = 16.0f / 9.0f, EYES = 0.065f;
  EXPECT_FLOAT_EQ(FlatNaturalShift(HEIGHT, ASPECT, EYES), NaturalShift(EYES, HEIGHT * ASPECT));
  EXPECT_EQ(FlatNaturalShift(0.0f, ASPECT, EYES), 0.0f);
  EXPECT_EQ(FlatNaturalShift(HEIGHT, 0.0f, EYES), 0.0f);
  EXPECT_EQ(Config::GFX_VR_FLAT_SIDE_BY_SIDE.GetDefaultValue(), 0);

  struct Resolved
  {
    StereoMode mode;
    bool full;
    int flat;
  };
  const auto apply = [](int choice, bool openxr, Resolved before) {
    ApplyFlatSideBySide(choice, openxr, &before.mode, &before.full, &before.flat);
    return before;
  };
  // Off, an unknown value and VR leave what was resolved before: the old hotkeys' TAB, an
  // OpenXR display's mode, the upstream Full Resolution setting.
  for (const auto& [choice, openxr] :
       {std::pair{0, false}, std::pair{3, false}, std::pair{-1, false}, std::pair{1, true},
        std::pair{2, true}})
  {
    const Resolved r = apply(choice, openxr, {StereoMode::TopAndBottom, true, 0});
    EXPECT_EQ(r.mode, StereoMode::TopAndBottom);
    EXPECT_TRUE(r.full);
    EXPECT_EQ(r.flat, 0);
  }
  Resolved r = apply(1, false, {StereoMode::Off, true, 0});
  EXPECT_EQ(r.mode, StereoMode::SideBySide);
  EXPECT_FALSE(r.full);  // each eye half the width
  EXPECT_EQ(r.flat, 1);
  r = apply(2, false, {StereoMode::Off, false, 0});
  EXPECT_EQ(r.mode, StereoMode::SideBySide);
  EXPECT_TRUE(r.full);
  EXPECT_EQ(r.flat, 2);

  // Stereoscopic 3D's depth, HUD Depth and Convergence follow it, and nothing else does.
  VideoConfig config;
  EXPECT_FALSE(config.StereoscopicEyes());
  config.vr_flat_side_by_side = 2;
  EXPECT_TRUE(config.StereoscopicEyes());
  EXPECT_FALSE(config.VRSessionActive());
}

TEST(VRFrameUI, HudDepthMovesTheHudOffTheScreen)
{
  constexpr float WIDTH = 2.67f, EYES = 0.063f, DISTANCE = 2.0f;
  const float natural = NaturalShift(EYES, WIDTH);
  // Where the HUD is seen: the eyes' pictures apart by `shift` each, on a screen DISTANCE away.
  const auto seen = [&](float hud_depth) {
    const float apart = 2.0f * HudDepthShift(hud_depth, natural) * WIDTH * 0.5f;
    return DISTANCE / (1.0f - apart / EYES);
  };
  EXPECT_EQ(HudDepthShift(0.0f, natural), 0.0f);
  EXPECT_NEAR(seen(0.0f), DISTANCE, 1e-5f);
  EXPECT_NEAR(seen(50.0f), 2.0f * DISTANCE, 1e-3f);
  EXPECT_NEAR(seen(-50.0f), DISTANCE * 2.0f / 3.0f, 1e-3f);
  EXPECT_GT(seen(10.0f), DISTANCE);
  EXPECT_LT(seen(-10.0f), DISTANCE);
  // Never past infinity, however it is set; nothing without a screen.
  EXPECT_LT(HudDepthShift(1000.0f, natural), natural);
  EXPECT_GT(HudDepthShift(-1000.0f, natural), -natural);
  EXPECT_EQ(HudDepthShift(1000.0f, natural), HudDepthShift(50.0f, natural));
  EXPECT_EQ(HudDepthShift(30.0f, 0.0f), 0.0f);
  // The row: Off at 0, a sign otherwise, Stereoscopic 3D only.
  const SettingRow& row = GetSettingRow(SettingId::ScreenHudDepth);
  EXPECT_EQ(row.label, "HUD Depth");
  EXPECT_EQ(FormatValue(row, 0.0f), "Off");
  EXPECT_EQ(FormatValue(row, 15.0f), "+15");
  EXPECT_EQ(FormatValue(row, -15.0f), "-15");
  EXPECT_EQ(row.display, RowDisplay::Screen);
  EXPECT_EQ(Config::GFX_VR_SCREEN_HUD_DEPTH.GetDefaultValue(), 0.0f);
}

// 3D Depth Off is plain 2D: neither eye's picture moves, the game's 3D or the HUD, whatever HUD
// Depth, Window Parallax and Swap Eyes are (GeometryShaderManager's stereoparams).
TEST(VRFrameUI, DepthOffIsTheSamePictureInBothEyes)
{
  constexpr float WIDTH = 2.67f, EYES = 0.063f;
  const float natural = NaturalShift(EYES, WIDTH);
  for (const float depth : {0.0f, 0.4f})
  {
    EXPECT_TRUE(Config::IsVRScreenDepthOff(depth));
    for (const bool swap : {false, true})
    {
      for (const float window : {0.0f, 0.7f, -1.0f})
        EXPECT_EQ(ScreenEyeShifts(depth, natural, window, swap), EyeShifts{});
      for (const float hud_depth : {-50.0f, 30.0f, 50.0f})
        EXPECT_EQ(HudEyeShifts(depth, hud_depth, natural, swap), EyeShifts{});
    }
  }
  // On: natural 3D at 100, the left eye left unless the eyes are swapped, the head's move in both.
  EXPECT_FALSE(Config::IsVRScreenDepthOff(5.0f));
  EXPECT_EQ(ScreenEyeShifts(100.0f, natural, 0.0f, false), (EyeShifts{-natural, natural}));
  EXPECT_EQ(ScreenEyeShifts(100.0f, natural, 0.0f, true), (EyeShifts{natural, -natural}));
  const EyeShifts half = ScreenEyeShifts(50.0f, natural, 0.5f, false);
  EXPECT_FLOAT_EQ(half.left, -0.25f * natural);
  EXPECT_FLOAT_EQ(half.right, 0.75f * natural);
  const float hud = HudDepthShift(30.0f, natural);
  EXPECT_EQ(HudEyeShifts(5.0f, 30.0f, natural, false), (EyeShifts{-hud, hud}));
  EXPECT_EQ(HudEyeShifts(5.0f, 30.0f, natural, true), (EyeShifts{hud, -hud}));

  // The row: 0 is reachable and is Off, 100 is Natural.
  const SettingRow& row = GetSettingRow(SettingId::ScreenDepth);
  EXPECT_EQ(row.minimum, 0.0f);
  EXPECT_EQ(SliderValue(row, 0.0f), 0.0f);
  EXPECT_EQ(FormatValue(row, 0.0f), "Off");
  EXPECT_EQ(FormatValue(row, 5.0f), "5%");
  EXPECT_EQ(FormatValue(row, 100.0f), "Natural");
}

// Azahar VR's layout: no Display row; Graphics opens with the Stereoscopic 3D header and 3D Depth;
// the Immersive section opens with Immersive Mode, a switch.
TEST(VRFrameUI, LayoutIsAzaharVRs)
{
  const auto section = [](MenuSection of) {
    std::vector<const SettingRow*> rows;
    for (const SettingRow& row : GetSettingRows())
    {
      if (row.section == of)
        rows.push_back(&row);
    }
    return rows;
  };
  for (const SettingRow* row : section(MenuSection::Screen))
  {
    EXPECT_NE(row->label, "Display");
    EXPECT_NE(row->id, SettingId::ImmersiveMode);
  }
  EXPECT_EQ(section(MenuSection::Screen).front()->id, SettingId::Distance);

  const auto graphics = section(MenuSection::Graphics);
  ASSERT_GE(graphics.size(), 8u);
  EXPECT_EQ(graphics[0]->kind, RowKind::Header);
  EXPECT_EQ(graphics[0]->label, "Stereoscopic 3D");
  EXPECT_EQ(graphics[1]->id, SettingId::ScreenDepth);
  EXPECT_EQ(graphics[1]->label, "3D Depth");
  EXPECT_EQ(graphics[2]->id, SettingId::Conversion3D);
  EXPECT_EQ(graphics[3]->id, SettingId::Convergence);
  EXPECT_EQ(graphics[4]->id, SettingId::LayerSeparation);
  EXPECT_EQ(graphics[5]->id, SettingId::ScreenHudDepth);
  EXPECT_EQ(graphics[6]->id, SettingId::WindowParallax);
  // Azahar VR's order for the rows both have: Super Resolution, Sharpness, then Frame Generation
  // and Flow Scale in Picture; Black Frame Insertion last.
  EXPECT_EQ(graphics[7]->kind, RowKind::Header);
  EXPECT_EQ(graphics[7]->label, "Picture");
  const auto at = [&graphics](SettingId id) {
    return std::ranges::find(graphics, id, &SettingRow::id) - graphics.begin();
  };
  EXPECT_EQ(at(SettingId::DynamicResolution), at(SettingId::InternalResolution) + 1);
  EXPECT_EQ(at(SettingId::SuperResolution), at(SettingId::DynamicResolution) + 1);
  EXPECT_EQ(at(SettingId::FrameGen), at(SettingId::SuperResolutionSharpness) + 1);
  EXPECT_EQ(at(SettingId::FrameGenFlow), at(SettingId::FrameGen) + 1);
  EXPECT_LT(at(SettingId::FrameGen), at(SettingId::FoveatedRendering));
  EXPECT_LT(at(SettingId::FoveatedRendering), at(SettingId::Shader));
  EXPECT_EQ(graphics.back()->id, SettingId::MotionClarity);
  EXPECT_GT(at(SettingId::MotionClarity), at(SettingId::PerformanceLog));
  // Optimize, not a setting, is drawn under Dynamic Resolution (Azahar VR's is under its
  // resolution rows), not over the Stereoscopic 3D header.
  {
    MenuState s;
    s.tab = MenuTab::Settings;
    s.section = MenuSection::Graphics;
    s.settings.has_game = true;
    const MenuWidget* dynamic = nullptr;
    const MenuWidget* optimize = nullptr;
    std::vector<MenuWidget> widgets;
    for (float scroll = 0.0f; scroll < 4000.0f && !(dynamic && optimize); scroll += 32.0f)
    {
      s.scroll[static_cast<std::size_t>(MenuSection::Graphics)] = scroll;
      widgets = VrMenu::Layout(s);
      dynamic = FindSetting(widgets, SettingId::DynamicResolution);
      const auto it = std::ranges::find(widgets, MenuItem::Optimize, &MenuWidget::item);
      optimize = it != widgets.end() ? &*it : nullptr;
    }
    ASSERT_NE(dynamic, nullptr);
    ASSERT_NE(optimize, nullptr);
    EXPECT_GT(optimize->rect.y0, dynamic->rect.y0);
    const MenuWidget* const super = FindSetting(widgets, SettingId::SuperResolution);
    if (super)
      EXPECT_LT(optimize->rect.y0, super->rect.y0);
  }

  const SettingRow& immersive_mode = *section(MenuSection::Immersive).front();
  EXPECT_EQ(immersive_mode.id, SettingId::ImmersiveMode);
  EXPECT_EQ(immersive_mode.label, "Immersive Mode");
  EXPECT_EQ(immersive_mode.kind, RowKind::Switch);
  EXPECT_EQ(immersive_mode.display, RowDisplay::Any);
  EXPECT_EQ(immersive_mode.tooltip,
            "The game camera follows your head.");

  const SettingRow& l3 = GetSettingRow(SettingId::L3SwitchesDisplay);
  EXPECT_EQ(l3.label, "L3 Switches Immersive Mode");
  EXPECT_EQ(l3.tooltip, "Holding L3 for 1 second turns Immersive Mode on or off.");
  EXPECT_EQ(GetSettingLocation(SettingId::L3SwitchesDisplay),
            Config::GFX_VR_L3_SWITCHES_DISPLAY.GetLocation());

  // Nothing in the menu says Display or Flat for the headset's displays.
  for (const SettingRow& row : GetSettingRows())
  {
    EXPECT_EQ(row.label.find("Display"), std::string::npos) << row.label;
    EXPECT_EQ(row.tooltip.find("Display"), std::string::npos) << row.label;
    EXPECT_EQ(row.label.find("Flat"), std::string::npos) << row.label;
  }
}

// The rest of Stereoscopic 3D is greyed out while 3D Depth is Off, and in Immersive as before.
TEST(VRFrameUI, DepthOffLocksTheOther3DRows)
{
  SettingState state;
  state.scope = SettingScope::Global;
  state.Set(SettingId::ScreenDepth, 50.0f);
  const SettingId rows[] = {SettingId::Conversion3D, SettingId::Convergence,
                            SettingId::LayerSeparation, SettingId::ScreenHudDepth,
                            SettingId::WindowParallax};
  for (const SettingId id : rows)
    EXPECT_EQ(GetLock(GetSettingRow(id), state), Lock::None);
  state.Set(SettingId::ScreenDepth, 0.0f);
  for (const SettingId id : rows)
  {
    EXPECT_EQ(GetLock(GetSettingRow(id), state), Lock::DepthOff);
    EXPECT_EQ(ExplainLock(Lock::DepthOff, GetSettingRow(id)), "Turn up 3D Depth to change it.");
  }
  // 3D Depth itself, and what is not 3D, stay.
  EXPECT_EQ(GetLock(GetSettingRow(SettingId::ScreenDepth), state), Lock::None);
  EXPECT_EQ(GetLock(GetSettingRow(SettingId::MotionClarity), state), Lock::None);
  // Immersive Mode on: all of them, 3D Depth too, are for Stereoscopic 3D only.
  state.immersive = true;
  for (const SettingId id : {SettingId::ScreenDepth, SettingId::Convergence,
                             SettingId::ScreenHudDepth, SettingId::WindowParallax})
  {
    EXPECT_EQ(GetLock(GetSettingRow(id), state), Lock::ScreenOnly);
  }
  EXPECT_EQ(ExplainLock(Lock::ScreenOnly, GetSettingRow(SettingId::Convergence)),
            "Turn off Immersive Mode to change it.");
  state.immersive = false;
  EXPECT_EQ(ExplainLock(Lock::ImmersiveOnly, GetSettingRow(SettingId::WorldScale)),
            "Turn on Immersive Mode to change it.");
  EXPECT_EQ(GetLock(GetSettingRow(SettingId::WorldScale), state), Lock::ImmersiveOnly);
}

// Holding L3 toggles Immersive Mode: one switch a hold, each hold the other way; the controls
// page says so while L3 Switches Immersive Mode is on.
TEST(VRFrameUI, L3HoldTogglesImmersiveMode)
{
  Pad pad;
  for (int hold = 1; hold <= 3; ++hold)
  {
    pad.raw[0].thumbstick_button = true;
    pad.Run(1200);
    EXPECT_EQ(pad.switches, hold);
    pad.raw = {};
    pad.Run(50);
  }

  const auto help = [](bool on) {
    MenuState s;
    s.tab = MenuTab::Controls;
    s.controls_page = 1;  // Shortcuts
    s.settings.l3_switches_display = on;
    for (const MenuWidget& w : VrMenu::Layout(s))
    {
      if (w.value == "Hold L3 for 1 Second")
        return w.label;
    }
    return std::string();
  };
  EXPECT_EQ(help(true), "Immersive Mode On or Off");
  EXPECT_EQ(help(false), "");
}

TEST(VRFrameUI, ShaderRowFitsItsMenu)
{
  const std::vector<std::string> bundled{"FXAA",     "32bit",           "16bit",
                                         "grayscale", "sepia",          "bad_shader",
                                         "auto_hdr", "invert",          "lens_distortion",
                                         "integer_scaling"};
  // Dolphin's that suit a headset, in order.
  EXPECT_EQ(PickShaders({}, bundled, {}),
            (std::vector<std::string>{"FXAA", "32bit", "16bit", "grayscale", "sepia"}));
  // The player's own first, sorted.
  EXPECT_EQ(PickShaders({"zz", "crt"}, {"FXAA", "sepia"}, {""}),
            (std::vector<std::string>{"crt", "zz", "FXAA", "sepia"}));
  // The one in use always, even when the list is full.
  std::vector<std::string> own;
  for (int i = 0; i < 12; ++i)
    own.push_back(fmt::format("own{:02}", i));
  const std::vector<std::string> full = PickShaders(own, bundled, {"invert", "own00"});
  EXPECT_EQ(full.size(), MAX_SHADERS);
  EXPECT_EQ(full.front(), "own00");
  EXPECT_EQ(full.back(), "invert");
  EXPECT_EQ(std::ranges::count(full, "own00"), 1);
  // The row: Off, then the list, by name.
  const SettingRow& row = GetSettingRow(SettingId::Shader);
  SettingState state;
  state.values.shaders = {"crt", "FXAA"};
  const std::vector<SettingOption> options = GetOptions(row, state);
  ASSERT_EQ(options.size(), 3u);
  EXPECT_EQ(options[0].label, "Off");
  EXPECT_EQ(FormatValue(row, 0.0f, state), "Off");
  EXPECT_EQ(FormatValue(row, 2.0f, state), "FXAA");
}

TEST(VRFrameUI, ShadersHavePlainNames)
{
  EXPECT_EQ(ShaderLabel("CRT"), "CRT");
  EXPECT_EQ(ShaderLabel("32bit"), "32-bit Colour");
  EXPECT_EQ(ShaderLabel("16bit"), "16-bit Colour");
  EXPECT_EQ(ShaderLabel("grayscale"), "Grayscale");
  EXPECT_EQ(ShaderLabel("sepia"), "Sepia");
  EXPECT_EQ(ShaderLabel("my_soft_crt"), "My Soft Crt");
  EXPECT_EQ(ShaderLabel("Lottes"), "Lottes");
  // The config keeps the file name; each choice of Sys's has its own tooltip.
  SettingState settings;
  settings.values.shaders = {"my_soft_crt", "CRT", "32bit"};
  const std::vector<SettingOption> options =
      GetOptions(GetSettingRow(SettingId::Shader), settings);
  ASSERT_EQ(options.size(), 4u);
  EXPECT_EQ(options[1].label, "My Soft Crt");
  EXPECT_EQ(options[2].label, "CRT");
  EXPECT_EQ(options[3].label, "32-bit Colour");
  EXPECT_TRUE(options[0].tooltip.empty());
  for (std::size_t i = 1; i < options.size(); ++i)
    EXPECT_FALSE(options[i].tooltip.empty()) << options[i].label;
  EXPECT_NE(options[2].tooltip, options[3].tooltip);

  // In the open menu: Off has the row's tooltip, the others their own.
  MenuState s;
  s.tab = MenuTab::Settings;
  s.section = MenuSection::Graphics;
  s.open_setting = SettingId::Shader;
  s.settings = settings;
  std::vector<std::string> shown;
  for (float scroll = 0.0f; scroll < 4000.0f && shown.empty(); scroll += 48.0f)
  {
    s.scroll[static_cast<std::size_t>(MenuSection::Graphics)] = scroll;
    for (const MenuWidget& w : VrMenu::Layout(s))
    {
      if (w.kind == MenuWidget::Kind::Option)
        shown.push_back(w.tooltip);
    }
  }
  ASSERT_EQ(shown.size(), 4u);
  EXPECT_EQ(shown[0], GetSettingRow(SettingId::Shader).tooltip);
  EXPECT_EQ(shown[2], options[2].tooltip);
}

// Needs the Sys folder.
TEST(VRFrameUI, CrtShaderIsListedFirstOfSys)
{
  const std::vector<std::string> sys = VideoCommon::PostProcessing::GetShaderList();
  ASSERT_TRUE(std::ranges::find(sys, "CRT") != sys.end()) << "Sys/Shaders/CRT.glsl is missing";
  EXPECT_EQ(PickShaders({}, sys, {}).front(), "CRT");
}

// Azahar VR's test of its HoloFollow, at 90 Hz, then at 30 game frames a second.
TEST(VRFrameUI, WindowParallaxFollowsAMoveNotAPlace)
{
  constexpr float HALF_IPD = 0.032f;
  for (const float hz : {90.0f, 30.0f})
  {
    const float dt = 1.0f / hz;
    const auto steps = [hz](float seconds) { return static_cast<int>(seconds * hz); };
    WindowParallax h;
    // Sitting 10 cm off centre: no shift at the start, none later.
    EXPECT_EQ(h.Step(0.10f, HALF_IPD, dt), 0.0f);
    float v = 0.0f;
    for (int i = 0; i < steps(13.3f); ++i)
      v = h.Step(0.10f, HALF_IPD, dt);
    EXPECT_LT(std::abs(v), 0.01f);
    // A quick 2 cm lean to the right: positive, under one eye's shift.
    for (int i = 0; i < steps(0.11f); ++i)
      v = h.Step(0.12f, HALF_IPD, dt);
    EXPECT_GT(v, 0.4f);
    EXPECT_LE(v, 1.0f);
    // A big lean is clamped to one eye's shift,
    for (int i = 0; i < steps(0.22f); ++i)
      v = h.Step(0.40f, HALF_IPD, dt);
    EXPECT_NEAR(v, 1.0f, 0.02f);
    // and back to the rest over time.
    for (int i = 0; i < steps(33.3f); ++i)
      v = h.Step(0.40f, HALF_IPD, dt);
    EXPECT_LT(std::abs(v), 0.05f);
    h.Reset();
    EXPECT_EQ(h.Step(-0.3f, HALF_IPD, dt), 0.0f);
  }
  // A long pause is one short step: the rest does not jump to the head.
  WindowParallax h;
  h.Step(0.0f, HALF_IPD, 0.0f);
  EXPECT_GT(h.Step(0.032f, HALF_IPD, 60.0f), 0.5f);
}

TEST(VRFrameUI, WindowParallaxMeasuresAlongTheScreen)
{
  FrameXr::Input::Posef screen;
  screen.position = {0.0f, 1.5f, -2.0f};
  EXPECT_NEAR(HeadAcross({0.1f, 1.5f, 0.0f}, screen), 0.1f, 1e-6f);
  EXPECT_NEAR(HeadAcross({-0.1f, 1.7f, -0.5f}, screen), -0.1f, 1e-6f);
  // A screen turned 90 degrees to the left (about +Y) has its right along -Z.
  const float s = std::sqrt(0.5f);
  screen.orientation = {0.0f, s, 0.0f, s};
  EXPECT_NEAR(HeadAcross({0.0f, 1.5f, -2.3f}, screen), 0.3f, 1e-5f);
  EXPECT_NEAR(HeadAcross({0.4f, 1.5f, -2.0f}, screen), 0.0f, 1e-5f);
  // The row.
  const SettingRow& row = GetSettingRow(SettingId::WindowParallax);
  EXPECT_EQ(row.label, "Window Parallax");
  EXPECT_EQ(row.display, RowDisplay::Screen);
  EXPECT_FALSE(Config::GFX_VR_WINDOW_PARALLAX.GetDefaultValue());
}

TEST(VRFrameUI, Rail)
{
  MenuState s;
  s.tab = MenuTab::Position;
  std::vector<std::string> labels;
  for (const MenuWidget& w : VrMenu::Layout(s))
  {
    if (w.kind != MenuWidget::Kind::Rail)
      continue;
    labels.push_back(w.label);
    EXPECT_EQ(w.active, w.label == "Position");
    EXPECT_GE(w.rect.y0, 0.0f);
    EXPECT_LE(w.rect.y1, VrMenu::HEIGHT);
  }
  EXPECT_EQ(labels, (std::vector<std::string>{"Main", "Games", "Position", "Controls", "Mods",
                                              "Stats", "Online", "Settings"}));
}

TEST(VRFrameUI, TheGameGoesOnWhereItsSettingsShow)
{
  for (const MenuTab tab : {MenuTab::Main, MenuTab::Stats, MenuTab::Controls, MenuTab::Mods})
  {
    for (const MenuSection section : {MenuSection::General, MenuSection::Graphics,
                                      MenuSection::Immersive})
    {
      EXPECT_FALSE(ShowsGame(tab, section));
      EXPECT_TRUE(ShowsGame(MenuTab::Position, section));
    }
  }
  EXPECT_FALSE(ShowsGame(MenuTab::Settings, MenuSection::General));
  EXPECT_TRUE(ShowsGame(MenuTab::Settings, MenuSection::Graphics));
  EXPECT_TRUE(ShowsGame(MenuTab::Settings, MenuSection::Immersive));
}

TEST(VRFrameUI, MenuFindsWhatIsOnTop)
{
  MenuState state;
  state.page = MenuPage::Load;
  state.settings.Set(SettingId::Autosave, 1.0f);
  state.autosave_list = true;
  state.saves.autosaves.resize(3);
  state.saves.slots.fill("2026-11-24 10:00");
  const auto widgets = VrMenu::Layout(state);
  const MenuWidget* const entry = VrMenu::At(widgets, 590.0f, 208.0f);
  ASSERT_NE(entry, nullptr);
  EXPECT_EQ(entry->item, MenuItem::AutosaveEntry);
  EXPECT_EQ(entry->index, 0);
  const MenuWidget* const slot = VrMenu::At(widgets, 200.0f, 208.0f);
  ASSERT_NE(slot, nullptr);
  EXPECT_EQ(slot->item, MenuItem::Slot);
  EXPECT_EQ(slot->index, 1);
}

TEST(VRFrameUI, MainPage)
{
  MenuState s;
  s.title = "Game";
  for (const bool wii : {false, true})
  {
    s.wii = wii;
    const auto widgets = VrMenu::Layout(s);
    std::vector<MenuItem> tiles;
    for (const MenuWidget& w : widgets)
    {
      if (w.kind == MenuWidget::Kind::Tile)
        tiles.push_back(w.item);
    }
    EXPECT_EQ(tiles, (std::vector{MenuItem::QuickSave, MenuItem::QuickLoad, MenuItem::SaveState,
                                  MenuItem::LoadState, MenuItem::Screenshot, MenuItem::Restart,
                                  wii ? MenuItem::Home : MenuItem::FastForward, MenuItem::Stop}));
    const auto flat = std::ranges::find(widgets, MenuItem::SwitchToFlat, &MenuWidget::item);
    const auto resume = std::ranges::find(widgets, MenuItem::Resume, &MenuWidget::item);
    ASSERT_TRUE(flat != widgets.end() && resume != widgets.end());
    EXPECT_EQ(flat->rect.W(), resume->rect.W());
  }

  // A Wii U game: no save states, two screens.
  s.settings.wiiu = true;
  std::vector<MenuItem> tiles;
  for (const MenuWidget& w : VrMenu::Layout(s))
  {
    if (w.kind == MenuWidget::Kind::Tile)
      tiles.push_back(w.item);
  }
  EXPECT_EQ(tiles, (std::vector{MenuItem::FastForward, MenuItem::SwapScreens,
                                MenuItem::HideSecondaryScreen, MenuItem::Screenshot,
                                MenuItem::Restart, MenuItem::Stop}));
}

TEST(VRFrameUI, MenuIsOnThePanelWithoutOverlaps)
{
  for (const bool immersive : {false, true})
  {
    for (const MenuState& state : GetPages(immersive))
    {
      const auto widgets = VrMenu::Layout(state);
      for (const MenuWidget& w : widgets)
      {
        const auto r = GetVisible(w);
        EXPECT_GE(r.x0, 0.0f);
        EXPECT_GE(r.y0, 0.0f);
        EXPECT_LE(r.x1, VrMenu::WIDTH);
        EXPECT_LE(r.y1, VrMenu::HEIGHT - 16.0f);
      }
      for (std::size_t i = 0; i < widgets.size(); ++i)
      {
        for (std::size_t k = i + 1; k < widgets.size(); ++k)
        {
          const MenuWidget& a = widgets[i];
          const MenuWidget& b = widgets[k];
          // A mod's controls are on its card.
          if (a.kind == MenuWidget::Kind::Mod || b.kind == MenuWidget::Kind::Mod)
            continue;
          EXPECT_FALSE(Overlaps(GetVisible(a), GetVisible(b)))
              << static_cast<int>(state.tab) << ": " << a.label << " and " << b.label;
        }
      }
    }
  }
}

TEST(VRFrameUI, MenuTextFits)
{
  // What is hit is laid out without the fonts: it has to agree with what is drawn.
  FrameXr::Menu::Kit kit(1.5f);
  for (const MenuState& state : GetPages(false))
  {
    for (const MenuWidget& w : VrMenu::Layout(state))
    {
      using Kind = MenuWidget::Kind;
      if (w.kind == Kind::Segmented)
      {
        EXPECT_LE(kit.SegmentedWidth(w.options), w.control.W() + 0.5f) << w.options.front();
        const auto edges = kit.SegmentEdges(w.control, w.options);
        for (std::size_t i = 0; i < w.options.size(); ++i)
        {
          EXPECT_EQ(VrMenu::OptionAt(w, (edges[i] + edges[i + 1]) * 0.5f), static_cast<int>(i));
        }
      }
      if (w.item == MenuItem::Setting)
      {
        EXPECT_LE(128.0f + kit.TextWidth(FrameXr::Menu::Type::Body, w.label),
                  w.control.x0 - 8.0f)
            << w.label;
      }
      if (w.kind == Kind::Action)
      {
        EXPECT_LE(kit.TextWidth(FrameXr::Menu::Type::Body, w.label) +
                      kit.TextWidth(FrameXr::Menu::Type::Label, w.value),
                  w.rect.W() - 64.0f)
            << w.label;
      }
      if (w.kind == Kind::Dropdown)
      {
        EXPECT_LE(kit.TextWidth(FrameXr::Menu::Type::Label, w.value), w.control.W() - 64.0f)
            << w.value;
      }
      if (w.kind == Kind::Button || w.kind == Kind::Tile)
      {
        EXPECT_LE(kit.TextWidth(FrameXr::Menu::Type::Label, w.label), w.rect.W() - 16.0f)
            << w.label;
      }
    }
  }
}

TEST(VRFrameUI, EveryRowCanBeScrolledTo)
{
  for (std::size_t i = 0; i < static_cast<std::size_t>(MenuSection::Stats); ++i)
  {
    MenuState s;
    s.settings.can_eye_track = true;  // every row shown: the rings while Foveated Rendering is on
    s.settings.Set(SettingId::FoveatedRendering, 2.0f);
    s.section = static_cast<MenuSection>(i);
    s.tab = s.section == MenuSection::Screen ? MenuTab::Position :
            s.section == MenuSection::Online ? MenuTab::Online :
                                               MenuTab::Settings;
    std::set<int> found;
    // The rows for two screens are there in a Wii U game only, and others are not.
    for (const float layout : {-1.0f, 0.0f, 2.0f})
    {
      for (float scroll = 0.0f;; scroll += 8.0f)
      {
        s.settings.wiiu = layout >= 0.0f;
        s.settings.has_eye_gaze = true;
        s.settings.has_two_touchpads = true;
        s.settings.has_mouse = true;
        s.settings.Set(SettingId::TouchpadSide, 2.0f);
        s.settings.Set(SettingId::GazeDimSecondary, 1.0f);
        s.settings.Set(SettingId::ScreenLayout, std::max(layout, 0.0f));
        const MenuList list = *VrMenu::GetList(s);
        s.scroll[i] = std::min(scroll, list.bar.max_scroll);
        for (const MenuWidget& w : VrMenu::Layout(s))
        {
          if (w.item == MenuItem::Setting && w.rect.y0 >= list.bar.list.y0 &&
              w.rect.y1 <= list.bar.list.y1)
          {
            found.insert(w.index);
          }
        }
        if (scroll >= list.bar.max_scroll)
          break;
      }
    }
    for (const SettingRow& row : GetSettingRows())
    {
      if (row.section == s.section && row.id != SettingId::None)
      {
        EXPECT_TRUE(found.contains(static_cast<int>(row.id))) << row.label;
      }
    }
  }
}

TEST(VRFrameUI, HelpIsAfterGeneralsSettings)
{
  MenuState s;
  s.tab = MenuTab::Settings;
  for (const MenuSection section :
       {MenuSection::General, MenuSection::Graphics, MenuSection::Immersive})
  {
    const bool general = section == MenuSection::General;
    s.section = section;
    s.scroll[static_cast<std::size_t>(section)] = VrMenu::GetList(s)->bar.max_scroll;
    const MenuList list = *VrMenu::GetList(s);
    const auto widgets = VrMenu::Layout(s);
    for (const MenuItem item : {MenuItem::ReportProblem, MenuItem::Support})
    {
      const auto row = std::ranges::find(widgets, item, &MenuWidget::item);
      ASSERT_EQ(row != widgets.end(), general);
      if (!general)
        continue;
      // At the end of the list all of it can be pressed, without a game, too.
      EXPECT_GE(row->rect.y0, list.bar.list.y0);
      EXPECT_LE(row->rect.y1, list.bar.list.y1);
      EXPECT_EQ(VrMenu::At(widgets, row->rect.Cx(), row->rect.Cy()), &*row);
      EXPECT_FALSE(row->tooltip.empty());
    }
  }
  const auto widgets = [&s] {
    s.section = MenuSection::General;
    return VrMenu::Layout(s);
  }();
  const auto report = std::ranges::find(widgets, MenuItem::ReportProblem, &MenuWidget::item);
  const auto support = std::ranges::find(widgets, MenuItem::Support, &MenuWidget::item);
  EXPECT_LT(report->rect.y0, support->rect.y0);
  EXPECT_EQ(support->value, "ko-fi.com/sana748653");
}

TEST(VRFrameUI, ARowPastTheListIsNotHit)
{
  MenuState s;
  s.tab = MenuTab::Settings;
  const MenuList list = *VrMenu::GetList(s);
  ASSERT_TRUE(list.bar.Valid());
  s.scroll[static_cast<std::size_t>(MenuSection::General)] = 40.0f;
  const auto widgets = VrMenu::Layout(s);
  const MenuWidget& row = *std::ranges::find(widgets, MenuItem::Setting, &MenuWidget::item);
  EXPECT_LT(row.rect.y0, list.bar.list.y0);
  const MenuWidget* const over = VrMenu::At(widgets, 400.0f, list.bar.list.y0 - 4.0f);
  EXPECT_TRUE(!over || over->item != MenuItem::Setting);
  const MenuWidget* const in = VrMenu::At(widgets, 400.0f, list.bar.list.y0 + 4.0f);
  ASSERT_NE(in, nullptr);
  EXPECT_EQ(in->index, row.index);
}

TEST(VRFrameUI, EveryRowHasItsPlaceAndWords)
{
  std::set<SettingId> seen;
  for (const SettingRow& row : GetSettingRows())
  {
    EXPECT_FALSE(row.label.empty());
    if (row.kind == RowKind::Header)
      continue;
    EXPECT_FALSE(row.tooltip.empty()) << row.label;
    EXPECT_TRUE(seen.insert(row.id).second) << row.label;
    // (The Shader row's options are the shaders found: GetOptions.)
    if ((row.kind == RowKind::Segmented || row.kind == RowKind::Dropdown) &&
        row.id != SettingId::Shader)
    {
      EXPECT_GE(row.options.size(), 2u) << row.label;
    }
    if (row.kind == RowKind::Slider && row.options.empty())
    {
      EXPECT_NE(row.format, nullptr) << row.label;
      EXPECT_LT(row.minimum, row.maximum) << row.label;
      for (const float t : {0.0f, 0.3f, 0.5f, 1.0f})
      {
        const float value = SliderValue(row, t);
        EXPECT_NEAR(SliderFraction(row, value), t, row.exponential ? 0.02f : 0.06f) << row.label;
        EXPECT_NEAR(SliderValue(row, SliderFraction(row, value)), value,
                    std::abs(value) * 1e-3f + 1e-4f)
            << row.label;
      }
    }
  }
  // Rows a build leaves out: Controllers off PC VR, Check for Updates off a release build.
  std::size_t left_out = 0;
  if (!Config::VR_CONTROLLERS_CAN_BE_CHOSEN)
    ++left_out;
  if (!SelfUpdate::IsAvailable())
    ++left_out;
  EXPECT_EQ(seen.size() + left_out, NUM_SETTINGS);
  EXPECT_EQ(seen.contains(SettingId::CheckForUpdates), SelfUpdate::IsAvailable());
  // Its binding reads a left-out row as a global one.
  EXPECT_EQ(GetSettingRow(SettingId::CheckForUpdates).store, SettingStore::Global);
}

// A level sets its rings, which are what the eye-tracked one draws with.
TEST(VRFrameUI, FoveationLevelsHaveTheirOwnRings)
{
  const auto low = VR::Foveation::PresetRings(1);
  const auto medium = VR::Foveation::PresetRings(2);
  const auto high = VR::Foveation::PresetRings(3);
  EXPECT_FALSE(VR::Foveation::PresetRings(0));
  ASSERT_TRUE(low && medium && high);
  EXPECT_EQ(*medium, VR::Foveation::Rings{});
  EXPECT_GT(low->inner_pct, medium->inner_pct);
  EXPECT_GT(medium->inner_pct, high->inner_pct);
  // Turned off during a game: full detail to the corners.
  EXPECT_EQ(VR::Foveation::RateForDistance(VR::Foveation::FULL_DETAIL, 3.0f), 0);
}

// Rows that do nothing in an N64 game are not there, and come back with the next game.
TEST(VRFrameUI, RowsOfAnN64Game)
{
  SettingState s;
  s.has_game = true;
  const auto shown = [&s](SettingId id) { return IsRowShown(GetSettingRow(id), s); };
  for (const SettingId id : {SettingId::AntiAliasing, SettingId::HudLayerSeparation,
                             SettingId::WiimoteMotionModel, SettingId::WindowParallax})
  {
    s.n64 = false;
    EXPECT_TRUE(shown(id));
    s.n64 = true;
    EXPECT_FALSE(shown(id));
  }
  for (const bool immersive : {false, true})
  {
    s.immersive = immersive;
    for (const SettingId id : {SettingId::WorldScale, SettingId::Strength3D, SettingId::ScreenDepth,
                               SettingId::Convergence, SettingId::HeadTracking, SettingId::Autosave,
                               SettingId::FastForwardSpeed, SettingId::Achievements})
    {
      EXPECT_TRUE(shown(id));
    }
    EXPECT_EQ(shown(SettingId::InternalResolution), !immersive);
    EXPECT_EQ(shown(SettingId::DynamicResolution), !immersive);
  }
}

// 3D Conversion is for a Wii U game only: the others draw both eyes by themselves.
TEST(VRFrameUI, ThreeDRowsOfAWiiUGame)
{
  SettingState s;
  s.has_game = true;
  s.Set(SettingId::ScreenDepth, 50.0f);
  s.Set(SettingId::Conversion3D, 2.0f);
  const SettingRow& conversion = GetSettingRow(SettingId::Conversion3D);
  EXPECT_FALSE(IsRowShown(conversion, s));
  s.n64 = true;
  EXPECT_FALSE(IsRowShown(conversion, s));
  s.n64 = false;
  s.wiiu = true;
  for (const SettingId id : {SettingId::ScreenDepth, SettingId::Conversion3D, SettingId::Convergence})
  {
    EXPECT_TRUE(IsRowShown(GetSettingRow(id), s));
    EXPECT_EQ(GetLock(GetSettingRow(id), s), Lock::None);
  }
  EXPECT_FALSE(IsRowShown(GetSettingRow(SettingId::ScreenHudDepth), s));

  // Off: there is nothing for Convergence to change. It says so for a Wii U game only.
  s.Set(SettingId::Conversion3D, 0.0f);
  const SettingRow& convergence = GetSettingRow(SettingId::Convergence);
  EXPECT_EQ(GetLock(convergence, s), Lock::ConversionOff);
  EXPECT_EQ(ExplainLock(Lock::ConversionOff, convergence), "Turn on 3D Conversion to change it.");
  EXPECT_EQ(GetLock(conversion, s), Lock::None);
  s.wiiu = false;
  EXPECT_EQ(GetLock(convergence, s), Lock::None);
}

// As Azahar VR's: one Foveated Rendering row, its rings under it while it is on, where it follows
// the eyes; greyed out where the runtime and GPU cannot foveate at all.
TEST(VRFrameUI, FoveatedRenderingIsOneRow)
{
  SettingState s;
  s.scope = SettingScope::Global;
  const SettingId rings[] = {SettingId::FoveationInnerRing, SettingId::FoveationMiddleRing,
                             SettingId::FoveationMiddleRate, SettingId::FoveationOuterRate};
  const SettingRow& row = GetSettingRow(SettingId::FoveatedRendering);
  EXPECT_EQ(row.label, "Foveated Rendering");
  EXPECT_EQ(row.tooltip, "Lowers resolution outside where you look to save GPU time.");
  ASSERT_EQ(row.options.size(), 4u);
  EXPECT_EQ(row.options[3].label, "High");
  EXPECT_EQ(GetSettingRow(SettingId::FoveationMiddleRing).tooltip,
            "Outer edge of the middle ring. Everything beyond uses the outer resolution.");
  EXPECT_EQ(GetSettingRow(SettingId::FoveationMiddleRate).tooltip,
            "Detail in the middle ring. Lower fractions save more GPU time.");
  EXPECT_EQ(GetSettingRow(SettingId::FoveationOuterRate).tooltip,
            "Detail past the middle ring. Lower fractions save more GPU time.");
  for (const SettingRow& any : GetSettingRows())
    EXPECT_NE(any.label, "Eye-Tracked Foveation");
  // Under it: the rings, then Foveate the Game's Own Picture and Smart Foveated EFB.
  const std::vector<SettingRow>& all = GetSettingRows();
  const auto at = [&all](SettingId id) {
    return std::ranges::find(all, id, &SettingRow::id) - all.begin();
  };
  EXPECT_EQ(at(SettingId::FoveationInnerRing), at(SettingId::FoveatedRendering) + 1);
  EXPECT_EQ(at(SettingId::FoveateEFB), at(SettingId::FoveationOuterRate) + 1);
  EXPECT_EQ(at(SettingId::SmartFoveatedEFB), at(SettingId::FoveateEFB) + 1);

  // The rings: only where it follows the eyes, and while it is on.
  EXPECT_TRUE(IsRowShown(row, s));
  s.can_eye_track = true;
  for (const SettingId id : rings)
  {
    EXPECT_FALSE(IsRowShown(GetSettingRow(id), s));
    EXPECT_EQ(GetSettingRow(id).section, MenuSection::Graphics);
  }
  s.Set(SettingId::FoveatedRendering, 2.0f);
  for (const SettingId id : rings)
    EXPECT_TRUE(IsRowShown(GetSettingRow(id), s));
  s.can_eye_track = false;
  for (const SettingId id : rings)
    EXPECT_FALSE(IsRowShown(GetSettingRow(id), s));

  // Neither fixed nor eye-tracked foveation: greyed out, with why. Immersive only, as before.
  s.immersive = true;
  EXPECT_EQ(GetLock(row, s), Lock::None);
  s.can_foveate = false;
  EXPECT_EQ(GetLock(row, s), Lock::CannotFoveate);
  EXPECT_EQ(ExplainLock(Lock::CannotFoveate, row), "This VR runtime or GPU cannot foveate.");
  s.immersive = false;
  EXPECT_EQ(GetLock(row, s), Lock::ImmersiveOnly);

  // A Wii U game has it on its screen, with the rings also where it follows the head.
  s.wiiu = true;
  EXPECT_EQ(GetLock(row, s), Lock::CannotFoveate);
  EXPECT_FALSE(IsRowShown(GetSettingRow(rings[0]), s));
  s.can_foveate = true;
  EXPECT_TRUE(IsRowShown(row, s));
  EXPECT_EQ(GetLock(row, s), Lock::None);
  for (const SettingId id : rings)
  {
    EXPECT_TRUE(IsRowShown(GetSettingRow(id), s));
    EXPECT_EQ(GetLock(GetSettingRow(id), s), Lock::None);
  }
  EXPECT_FALSE(IsRowShown(GetSettingRow(SettingId::FoveateEFB), s));
  s.wiiu = false;

  // A config from before: the old Eye-Tracked Foveation switch on with the level Off is Medium.
  EXPECT_EQ(Config::FoveationLevelOf(0, true), Config::GFX_VR_FOVEATION_LEVEL_MEDIUM);
  EXPECT_EQ(Config::FoveationLevelOf(0, false), 0);
  EXPECT_EQ(Config::FoveationLevelOf(1, true), 1);
  EXPECT_EQ(Config::FoveationLevelOf(3, false), 3);

  // Azahar VR's choices.
  const SettingRow& inner = GetSettingRow(SettingId::FoveationInnerRing);
  ASSERT_FALSE(inner.options.empty());
  EXPECT_EQ(inner.options.front().label, "10%");
  EXPECT_EQ(inner.options.back().label, "80%");
  const SettingRow& outer = GetSettingRow(SettingId::FoveationOuterRate);
  ASSERT_EQ(outer.options.size(), 5u);
  EXPECT_EQ(outer.options.back().label, "1/16");
}

TEST(VRFrameUI, AntiAliasingIsWhatTheGPUCanDo)
{
  SettingState s;
  s.values.aa_modes = {1, 2, 4};
  std::vector<std::string> labels;
  for (const SettingOption& option : GetOptions(GetSettingRow(SettingId::AntiAliasing), s))
    labels.push_back(option.label);
  EXPECT_EQ(labels, (std::vector<std::string>{"None", "2x", "4x"}));
}

TEST(VRFrameUI, SliderWithASwitch)
{
  MenuState s;
  s.tab = MenuTab::Settings;
  s.section = MenuSection::Immersive;
  s.settings.immersive = true;
  for (const bool on : {false, true})
  {
    s.settings.Set(SettingId::LeanBackOn, on ? 1.0f : 0.0f);
    const auto widgets = VrMenu::Layout(s);
    const MenuWidget* const slider = FindSetting(widgets, SettingId::LeanBack);
    const MenuWidget* const toggle = FindSetting(widgets, SettingId::LeanBackOn);
    ASSERT_TRUE(slider && toggle);
    EXPECT_EQ(slider->disabled, !on);
    EXPECT_FALSE(toggle->disabled);
    EXPECT_EQ(toggle->active, on);
    EXPECT_EQ(slider->rect.Cy(), toggle->rect.Cy());
    if (!on)
    {
      EXPECT_EQ(slider->tooltip, "Turn on Lean Back to change it.");
    }
  }
}

TEST(VRFrameUI, WorldScaleSlider)
{
  const SettingRow& row = GetSettingRow(SettingId::WorldScale);
  EXPECT_NEAR(SliderValue(row, 0.0f), 0.1f, 1e-4f);
  EXPECT_NEAR(SliderValue(row, 1.0f), 2000.0f, 1.0f);
  EXPECT_NEAR(SliderValue(row, SliderFraction(row, 100.0f)), 100.0f, 0.1f);
  EXPECT_EQ(FormatValue(row, 120.0f), "120");
  EXPECT_EQ(FormatValue(row, 1.3f), "1.3");
}

// One setting under it: Black is off, Passthrough on. A third choice is a third value.
TEST(VRFrameUI, BackgroundIsAChoice)
{
  const SettingRow& row = GetSettingRow(SettingId::Background);
  EXPECT_EQ(row.label, "Background");
  EXPECT_EQ(row.kind, RowKind::Segmented);
  ASSERT_EQ(row.options.size(), 3u);
  EXPECT_EQ(row.options[0].label, "Black");
  EXPECT_EQ(row.options[0].value, 0.0f);
  EXPECT_EQ(row.options[1].label, "Passthrough");
  EXPECT_EQ(row.options[1].value, 1.0f);
  EXPECT_EQ(row.options[2].label, "Chroma Key");
  EXPECT_EQ(row.options[2].value, 2.0f);
  for (const SettingOption& option : row.options)
  EXPECT_EQ(row.options[2].label, "Chroma Key");
  EXPECT_EQ(row.options[2].value, 2.0f);
  for (const SettingOption& option : row.options)
    EXPECT_FALSE(option.tooltip.empty()) << option.label;

  // Only where the runtime has a passthrough.
  SettingState state;
  EXPECT_EQ(GetOptions(row, state).size(), 3u);
  state.can_passthrough = false;
  const std::vector<SettingOption> options = GetOptions(row, state);
  ASSERT_EQ(options.size(), 2u);
  EXPECT_EQ(options[1].label, "Chroma Key");
  EXPECT_EQ(options[1].value, 2.0f);
}
TEST(VRFrameUI, SliderWithStops)
{
  const SettingRow& every = GetSettingRow(SettingId::AutosaveEvery);
  EXPECT_EQ(SliderValue(every, 0.0f), 1.0f);
  EXPECT_EQ(SliderValue(every, 0.5f), 5.0f);
  EXPECT_EQ(SliderValue(every, 1.0f), 15.0f);
  EXPECT_EQ(SliderFraction(every, 10.0f), 0.75f);
  EXPECT_EQ(SliderFraction(every, 7.0f), 0.5f);
}

TEST(VRFrameUI, GreyedRowsSayWhy)
{
  MenuState s;
  s.tab = MenuTab::Position;
  s.settings.immersive = true;
  const auto widgets = VrMenu::Layout(s);
  const MenuWidget* const lock = FindSetting(widgets, SettingId::LockScreen);
  ASSERT_NE(lock, nullptr);
  EXPECT_TRUE(lock->disabled);
  EXPECT_EQ(lock->tooltip, "Turn off Immersive Mode to change it.");
  EXPECT_EQ(VrMenu::At(widgets, 400.0f, lock->rect.Cy()), nullptr);
  EXPECT_EQ(VrMenu::At(widgets, 400.0f, lock->rect.Cy(), true), lock);

  const SettingRow& curve = GetSettingRow(SettingId::ScreenCurve);
  EXPECT_EQ(GetLock(curve, s.settings), Lock::ScreenOnly);
  s.settings.immersive = false;
  EXPECT_EQ(GetLock(curve, s.settings), Lock::None);
  s.settings.can_curve = false;
  EXPECT_EQ(GetLock(curve, s.settings), Lock::CannotCurve);
  EXPECT_EQ(ExplainLock(Lock::CannotCurve, curve), "This VR runtime cannot curve the screen.");
  EXPECT_EQ(GetLock(GetSettingRow(SettingId::Size), s.settings), Lock::None);

  s.settings.Set(SettingId::Autosave, 0.0f);
  EXPECT_EQ(GetLock(GetSettingRow(SettingId::AutosaveKeep), s.settings), Lock::AutosaveOff);
  s.settings.Set(SettingId::Autosave, 1.0f);
  EXPECT_EQ(GetLock(GetSettingRow(SettingId::AutosaveKeep), s.settings), Lock::None);
}

TEST(VRFrameUI, AChoiceCanHaveItsOwnTooltip)
{
  MenuWidget w;
  w.tooltip = "The row.";
  EXPECT_EQ(GetTooltip(w, 0), "The row.");
  w.option_tooltips = {"The first.", ""};
  EXPECT_EQ(GetTooltip(w, 0), "The first.");
  EXPECT_EQ(GetTooltip(w, 1), "The row.");
  EXPECT_EQ(GetTooltip(w, -1), "The row.");
  EXPECT_EQ(GetTooltip(w, 2), "The row.");
  // A locked row says why.
  w.disabled = true;
  EXPECT_EQ(GetTooltip(w, 0), "The row.");
  // A drop-down without them: its menu's options have none, as before.
  MenuState s;
  s.tab = MenuTab::Settings;
  s.section = MenuSection::Graphics;
  s.open_setting = SettingId::InternalResolution;
  for (const MenuWidget& option : VrMenu::Layout(s))
  {
    if (option.kind == MenuWidget::Kind::Option)
      EXPECT_TRUE(option.tooltip.empty());
  }
}

TEST(VRFrameUI, ChoicesThatNeedItAreExplained)
{
  for (const SettingId id :
       {SettingId::Background, SettingId::KeyColor, SettingId::FastForwardAudio,
        SettingId::FramePacing, SettingId::TextureFiltering, SettingId::ShaderCompilation})
  {
    for (const SettingOption& option : GetSettingRow(id).options)
      EXPECT_FALSE(option.tooltip.empty()) << GetSettingRow(id).label << ": " << option.label;
  }
}

TEST(VRFrameUI, DropDownMenu)
{
  MenuState s;
  s.tab = MenuTab::Settings;
  s.section = MenuSection::Graphics;
  s.open_setting = SettingId::InternalResolution;
  s.settings.Set(SettingId::InternalResolution, 2.0f);
  // Past the Stereoscopic 3D rows and Picture's header: Internal Resolution at the top.
  s.scroll[static_cast<std::size_t>(MenuSection::Graphics)] = 6 * 64.0f;
  const auto widgets = VrMenu::Layout(s);
  const auto menu = std::ranges::find(widgets, MenuWidget::Kind::Menu, &MenuWidget::kind);
  ASSERT_NE(menu, widgets.end());
  EXPECT_EQ(menu->selected, 2);
  EXPECT_GE(menu->rect.y0, 16.0f);
  EXPECT_LE(menu->rect.y1, VrMenu::HEIGHT - 16.0f);
  const MenuWidget* const option =
      VrMenu::At(widgets, menu->rect.Cx(), menu->rect.y0 + 8.0f + 48.0f * 3.5f);
  ASSERT_NE(option, nullptr);
  EXPECT_EQ(option->item, MenuItem::PopupOption);
  EXPECT_EQ(option->index, 3);
  // Its edge does nothing, and keeps the rows under it from being pressed.
  const MenuWidget* const edge = VrMenu::At(widgets, menu->rect.Cx(), menu->rect.y0 + 2.0f);
  ASSERT_NE(edge, nullptr);
  EXPECT_EQ(edge->item, MenuItem::Popup);

  // Out of the list (6x from the settings page), it still says what it is.
  EXPECT_EQ(FormatValue(GetSettingRow(SettingId::InternalResolution), 6.0f), "6x");
}

TEST(VRFrameUI, ModRows)
{
  MenuState s;
  s.tab = MenuTab::Mods;
  s.mods.resize(4);
  s.mods[0].state = GameMods::State::On;
  s.mods[1].downloads = true;
  s.mods[2].downloads = true;
  s.mods[2].state = GameMods::State::Off;
  s.mods[3].state = GameMods::State::LinkOnly;
  const auto widgets = VrMenu::Layout(s);
  const auto count = [&](MenuItem item, int index) {
    return std::ranges::count_if(
        widgets, [&](const MenuWidget& w) { return w.item == item && w.index == index; });
  };
  EXPECT_EQ(count(MenuItem::ModSwitch, 0), 1);
  EXPECT_EQ(count(MenuItem::ModGet, 1), 1);
  EXPECT_EQ(count(MenuItem::ModSwitch, 2), 1);
  EXPECT_EQ(count(MenuItem::ModRemove, 2), 1);
  EXPECT_EQ(count(MenuItem::ModSwitch, 3), 0);
  for (const MenuWidget& w : widgets)
  {
    if (w.kind == MenuWidget::Kind::Mod)
      EXPECT_GT(w.control.W(), 250.0f);
  }
}

// Codes: a switch, and a row for one that is on and has values to choose from.
TEST(VRFrameUI, N64CodeRows)
{
  MenuState s;
  s.tab = MenuTab::Mods;
  s.settings.n64 = true;
  s.mods.resize(2);
  s.mods[0].state = GameMods::State::On;
  s.mods[0].choices = {{.options = {"One", "Two"}, .chosen = 1}};
  s.mods[1].state = GameMods::State::Off;
  const auto widgets = VrMenu::Layout(s);
  const auto count = [&](MenuItem item) {
    return std::ranges::count(widgets, item, &MenuWidget::item);
  };
  EXPECT_EQ(count(MenuItem::ModsList), 0);
  EXPECT_EQ(count(MenuItem::ModSwitch), 2);
  EXPECT_EQ(count(MenuItem::ModRemove), 0);
  ASSERT_EQ(count(MenuItem::ModChoice), 1);
  EXPECT_EQ(std::ranges::find(widgets, MenuItem::ModChoice, &MenuWidget::item)->value, "Two");
  EXPECT_EQ(std::ranges::count(widgets, "Value", &MenuWidget::label), 1);

  // A mod before them can be removed, and one that is not here has a button to get it.
  s.mods.insert(s.mods.begin(), 2, {});
  s.mods[0].downloads = s.mods[1].downloads = true;
  s.mods[0].state = GameMods::State::On;
  const auto with_mods = VrMenu::Layout(s);
  EXPECT_EQ(std::ranges::count(with_mods, MenuItem::ModSwitch, &MenuWidget::item), 3);
  EXPECT_EQ(std::ranges::count(with_mods, MenuItem::ModRemove, &MenuWidget::item), 1);
  EXPECT_EQ(std::ranges::count(with_mods, MenuItem::ModGet, &MenuWidget::item), 1);
}

// A group is one row until it is opened, and its page is found.
TEST(VRFrameUI, ModGroups)
{
  MenuState s;
  s.tab = MenuTab::Mods;
  s.settings.n64 = true;
  s.mods.resize(20);
  for (int i = 0; i < 20; ++i)
  {
    GameMods::Item& item = s.mods[static_cast<size_t>(i)];
    item.group = i < 9 ? "Player 1" : i < 18 ? "Player 2" : "";
    item.name = (item.group.empty() ? "" : item.group + ": ") + std::to_string(i);
    item.state = i == 3 ? GameMods::State::On : GameMods::State::Off;
  }
  const auto labels = [&](MenuWidget::Kind kind) {
    std::vector<std::string> found;
    for (const MenuWidget& w : VrMenu::Layout(s))
    {
      if (w.kind == kind)
        found.push_back(w.label);
    }
    return found;
  };
  using Labels = std::vector<std::string>;
  EXPECT_EQ(labels(MenuWidget::Kind::FileRow), (Labels{"Player 1 (9 · 1 On)", "Player 2 (9)"}));
  EXPECT_EQ(labels(MenuWidget::Kind::Mod), (Labels{"18", "19"}));

  s.open_mod_group = "Player 1";
  EXPECT_EQ(labels(MenuWidget::Kind::Mod), (Labels{"0", "1", "2", "3"}));
  EXPECT_EQ(GetModGroupPage(s, "Player 1"), 0);
  EXPECT_EQ(GetModGroupPage(s, "Player 2"), 2);
  s.mods_page = 2;
  EXPECT_EQ(labels(MenuWidget::Kind::FileRow), (Labels{"Player 2 (9)"}));
  s.open_mod_group = "Player 2";
  EXPECT_EQ(GetModGroupPage(s, "Player 2"), 0);
}

// Cemu's graphic packs: one list, and a row for each choice of a pack that is on.
TEST(VRFrameUI, WiiUPackRows)
{
  MenuState s;
  s.tab = MenuTab::Mods;
  s.settings.wiiu = true;
  s.mods.resize(3);
  s.mods[0].downloads = true;
  s.mods[0].size = 3017030;
  s.mods[1].state = GameMods::State::On;
  s.mods[1].choices.resize(2);
  s.mods[1].choices[0].options = {"One", "Two"};
  s.mods[1].choices[0].chosen = 1;
  s.mods[1].choices[1].name = "Resolution";
  for (int i = 0; i < 20; ++i)
    s.mods[1].choices[1].options.push_back("Option " + std::to_string(i));
  s.mods[1].choices[1].chosen = 17;
  s.mods[2].state = GameMods::State::Off;
  s.mods[2].choices = s.mods[1].choices;
  auto widgets = VrMenu::Layout(s);
  const auto count = [&](MenuItem item) {
    return std::ranges::count(widgets, item, &MenuWidget::item);
  };
  EXPECT_EQ(count(MenuItem::ModsList), 0);
  EXPECT_EQ(count(MenuItem::ModGet), 1);
  EXPECT_EQ(count(MenuItem::ModSwitch), 2);
  EXPECT_EQ(count(MenuItem::ModRemove), 0);
  ASSERT_EQ(count(MenuItem::ModChoice), 2);
  EXPECT_EQ(std::ranges::count(widgets, "Value", &MenuWidget::label), 1);
  EXPECT_EQ(std::ranges::count(widgets, "Two", &MenuWidget::value), 1);
  const auto second = std::ranges::find(widgets, "Option 17", &MenuWidget::value);
  ASSERT_NE(second, widgets.end());
  const auto place = GetModChoice(s, second->index);
  ASSERT_TRUE(place);
  EXPECT_EQ(place->item, 1);
  EXPECT_EQ(place->choice, 1);
  EXPECT_FALSE(GetModChoice(s, 0));
  EXPECT_FALSE(GetModChoice(s, 100));

  // Its drop-down has pages, which fit, and what is chosen is marked on its own.
  s.open_mod_choice = second->index;
  for (const int page : {0, 1, 2})
  {
    s.mod_choice_page = page;
    widgets = VrMenu::Layout(s);
    const auto menu = std::ranges::find(widgets, MenuItem::Popup, &MenuWidget::item);
    ASSERT_NE(menu, widgets.end());
    EXPECT_EQ(menu->options.size(), page == 2 ? 5u : 9u);
    EXPECT_EQ(menu->options.back(), MORE_MOD_OPTIONS);
    EXPECT_EQ(menu->selected == 1, page == 2);
    EXPECT_GE(menu->rect.y0, 0.0f);
    EXPECT_LE(menu->rect.y1, VrMenu::HEIGHT);
  }
  // Nine fit without a page.
  s.mods[1].choices[1].options.resize(9);
  s.mods[1].choices[1].chosen = 8;
  s.mod_choice_page = 1;
  widgets = VrMenu::Layout(s);
  const auto menu = std::ranges::find(widgets, MenuItem::Popup, &MenuWidget::item);
  ASSERT_NE(menu, widgets.end());
  EXPECT_EQ(menu->options.size(), 9u);
  EXPECT_EQ(menu->selected, 8);
}

TEST(VRFrameUI, PackRows)
{
  MenuState s;
  s.tab = MenuTab::Mods;
  s.mods.resize(2);
  GameMods::Item& dx = s.mods[0];
  dx.state = GameMods::State::On;
  dx.downloads = true;
  dx.add_file = true;
  dx.update = true;
  dx.update_version = "2026-03-01";
  dx.link = "https://example.com/x";
  dx.link_label = "Get It";
  dx.editions.resize(3);
  dx.editions[2].disc = true;
  s.mods[1].state = GameMods::State::Off;
  const auto count = [](const std::vector<MenuWidget>& widgets, MenuItem item, int index) {
    return std::ranges::count_if(
        widgets, [&](const MenuWidget& w) { return w.item == item && w.index == index; });
  };
  auto widgets = VrMenu::Layout(s);
  EXPECT_EQ(count(widgets, MenuItem::ModSwitch, 0), 1);
  EXPECT_EQ(count(widgets, MenuItem::ModUpdate, 0), 1);
  EXPECT_EQ(count(widgets, MenuItem::ModRemove, 0), 1);
  EXPECT_EQ(count(widgets, MenuItem::ModEdition, 0), 1);
  EXPECT_EQ(count(widgets, MenuItem::ModAddFile, 0), 1);
  EXPECT_EQ(count(widgets, MenuItem::ModLink, 0), 1);
  EXPECT_EQ(count(widgets, MenuItem::ModSwitch, 1), 1);  // after the pack's two rows
  EXPECT_EQ(count(widgets, MenuItem::PopupOption, 0), 0);
  for (const MenuWidget& w : widgets)
  {
    if (w.kind == MenuWidget::Kind::Mod)
      EXPECT_GT(w.control.W(), 250.0f);
  }

  // Its game running: Update, Remove and Add from File over the installed edition are greyed, and
  // say why.
  dx.in_use = true;
  dx.editions[0].installed = true;
  widgets = VrMenu::Layout(s);
  for (const MenuItem item : {MenuItem::ModUpdate, MenuItem::ModRemove, MenuItem::ModAddFile})
  {
    const auto it = std::ranges::find_if(
        widgets, [&](const MenuWidget& w) { return w.item == item && w.index == 0; });
    ASSERT_NE(it, widgets.end());
    EXPECT_TRUE(it->disabled);
    EXPECT_EQ(it->tooltip, GameMods::PACK_IN_USE);
  }
  EXPECT_FALSE(std::ranges::find_if(widgets, [](const MenuWidget& w) {
                 return w.item == MenuItem::ModSwitch && w.index == 0;
               })->disabled);
  dx.in_use = false;

  // The drop-down open: one option per edition.
  s.open_mod_edition = 0;
  widgets = VrMenu::Layout(s);
  EXPECT_EQ(std::ranges::count(widgets, MenuItem::PopupOption, &MenuWidget::item), 3);

  // A disc image: Add Folder instead of the switch, no Add from File.
  s.open_mod_edition = -1;
  dx.edition = 2;
  dx.add_file = false;
  widgets = VrMenu::Layout(s);
  EXPECT_EQ(count(widgets, MenuItem::ModAddFolder, 0), 1);
  EXPECT_EQ(count(widgets, MenuItem::ModSwitch, 0), 0);
  EXPECT_EQ(count(widgets, MenuItem::ModAddFile, 0), 0);

  // Add from File's page on the Mods tab.
  s.page = MenuPage::Files;
  s.files.purpose = FilePurpose::Archive;
  s.files.listing.readable = true;
  s.files.listing.rows = {{"pack.zip", "/x/pack.zip", false, 0}};
  widgets = VrMenu::Layout(s);
  EXPECT_EQ(std::ranges::count(widgets, MenuItem::FileRow, &MenuWidget::item), 1);
  EXPECT_EQ(std::ranges::count(widgets, MenuItem::FileAdd, &MenuWidget::item), 0);
}

TEST(VRFrameUI, FrameNames)
{
  using namespace ciface::OpenXR;
  EXPECT_EQ(GetFrameInputName("Right Button A"), "A");
  EXPECT_EQ(GetFrameInputName("Left Button View"), "View");

  std::string expression = "`Right Button A` | `Left Thumbstick Y+`";
  UpdateFrameExpression("Buttons/A", &expression);
  EXPECT_EQ(expression, "`A` | `Left Stick Up`");
  std::string own = "`Return`";
  UpdateFrameExpression("Buttons/A", &own);
  EXPECT_EQ(own, "`Return`");

  EXPECT_EQ(DescribeExpression("`A` | `Right Trigger`"), "A or Right Trigger");
  EXPECT_EQ(DescribeUp("`Left Stick Up`"), "Left Stick");
  EXPECT_EQ(DescribeUp("`D-Pad Up`"), "D-Pad");
}

TEST(VRFrameUI, AutosaveRules)
{
  using namespace Autosave;
  Scheduler s;
  s64 now = 5'000;
  EXPECT_FALSE(s.IsAllowed(Reason::Timer, now, false));
  const auto play = [&](s64 ms) {
    for (const s64 end = now + ms; now < end; now += 16)
      s.Field(now);
  };
  play(30'000);
  EXPECT_FALSE(s.IsAllowed(Reason::MenuOpen, now, false));
  play(31'000);
  EXPECT_TRUE(s.IsAllowed(Reason::MenuOpen, now, false));
  EXPECT_TRUE(s.IsDue(60'000));
  EXPECT_FALSE(s.IsDue(300'000));
  s.Fired(now);
  EXPECT_FALSE(s.IsAllowed(Reason::Quit, now, false));
  // A pause is no play.
  now += 600'000;
  s.Field(now);
  EXPECT_FALSE(s.IsDue(60'000));
  EXPECT_TRUE(s.IsAllowed(Reason::Timer, now, false));
  EXPECT_FALSE(s.IsAllowed(Reason::Timer, now, true));
  // Closed while paused, or hung.
  now += 10'000;
  EXPECT_TRUE(s.IsAllowed(Reason::Quit, now, true));
  EXPECT_FALSE(s.IsAllowed(Reason::Quit, now, false));
  s.Stop();
  EXPECT_FALSE(s.IsAllowed(Reason::Quit, now, true));

  EXPECT_EQ(Ago(1000, 1030, 1, 1, "x"), "Just Now");
  EXPECT_EQ(Ago(1000, 1090, 1, 1, "x"), "1 Minute Ago");
  EXPECT_EQ(Ago(1000, 8300, 1, 1, "x"), "2 Hours Ago");
  EXPECT_EQ(Ago(1000, 90000, 1, 2, "x"), "Yesterday");
  EXPECT_EQ(Ago(1000, 900000, 1, 11, "x"), "x");
}

TEST(VRFrameUI, ScopeControls)
{
  MenuState s;
  s.tab = MenuTab::Position;
  const auto find = [&s](MenuItem item) {
    const auto widgets = VrMenu::Layout(s);
    return *std::ranges::find(widgets, item, &MenuWidget::item);
  };
  EXPECT_TRUE(find(MenuItem::Scope).disabled);
  EXPECT_EQ(find(MenuItem::ScopeMore).tooltip, "Per-Game values need a running game.");

  s.settings.has_game = true;
  EXPECT_EQ(find(MenuItem::Scope).selected, 1);
  EXPECT_EQ(find(MenuItem::Scope).tooltip, "No Per-Game Values Set");
  EXPECT_EQ(find(MenuItem::ScopeMore).tooltip, "Nothing on this tab is set for this game.");
  s.settings.values.own_value.set(static_cast<std::size_t>(SettingId::Size));
  s.settings.values.game_value.set(static_cast<std::size_t>(SettingId::Size));
  EXPECT_EQ(find(MenuItem::Scope).tooltip, "1 Per-Game Value Set");
  EXPECT_FALSE(find(MenuItem::ScopeMore).disabled);
  // Another tab has none.
  s.tab = MenuTab::Settings;
  EXPECT_TRUE(find(MenuItem::ScopeMore).disabled);

  s.tab = MenuTab::Position;
  EXPECT_EQ(GetLock(GetSettingRow(SettingId::Size), s.settings), Lock::None);
  s.settings.scope = SettingScope::Global;
  EXPECT_EQ(GetLock(GetSettingRow(SettingId::Size), s.settings), Lock::GameValue);
  EXPECT_EQ(GetLock(GetSettingRow(SettingId::Distance), s.settings), Lock::None);

  s.settings.values.global[static_cast<std::size_t>(SettingId::Size)] = 1.5f;
  s.settings.values.game[static_cast<std::size_t>(SettingId::Size)] = 2.5f;
  EXPECT_EQ(s.settings.Get(SettingId::Size), 1.5f);
  s.settings.scope = SettingScope::PerGame;
  EXPECT_EQ(s.settings.Get(SettingId::Size), 2.5f);

  s.open_scope = true;
  const MenuWidget option = find(MenuItem::PopupOption);
  EXPECT_LE(option.rect.x1, VrMenu::WIDTH - 16.0f);
}

TEST(VRFrameUI, EditVRSettingsKeepsTheRest)
{
  using GameSettingScope::EditVRSettings;
  EXPECT_EQ(EditVRSettings("", "Gamma", "1.2"), "[Graphics.VR]\nGamma = 1.2\n");
  EXPECT_EQ(EditVRSettings("[Graphics.VR]\nGamma = 1.2\n", "Gamma", std::nullopt), "");
  const std::string file = "# Mine\n[Graphics.VR]\nUnitsPerMeter = 10\ngamma = 2\n\n"
                           "[Hidden]\n$One\n";
  EXPECT_EQ(EditVRSettings(file, "Gamma", "1.5"), "# Mine\n[Graphics.VR]\nUnitsPerMeter = 10\n"
                                                  "Gamma = 1.5\n\n[Hidden]\n$One\n");
  EXPECT_EQ(EditVRSettings(file, "Gamma", std::nullopt),
            "# Mine\n[Graphics.VR]\nUnitsPerMeter = 10\n\n[Hidden]\n$One\n");
  EXPECT_EQ(EditVRSettings("[GFX.VR]\nARMode = True\n", "Passthrough", "False"),
            "[GFX.VR]\nPassthrough = False\n");
  EXPECT_EQ(EditVRSettings("[Hidden]\n$One\n", "Gamma", "1.5"),
            "[Hidden]\n$One\n\n[Graphics.VR]\nGamma = 1.5\n");
}

namespace
{
constexpr auto GLOBAL = SettingScope::Global;
constexpr auto PER_GAME = SettingScope::PerGame;

// A running game, with settings of its own.
class VRFrameUISettings : public testing::Test
{
protected:
  void SetUp() override
  {
    m_folder = File::CreateTempDir();
    UICommon::SetUserDirectory(m_folder);
    UICommon::CreateDirectories();
    // A shader of the player's own for the Shader row (there is no Sys folder here).
    File::CreateFullPath(File::GetUserPath(D_SHADERS_IDX));
    File::WriteStringToFile(File::GetUserPath(D_SHADERS_IDX) + "mine.glsl", "void main() {}\n");
    Config::Init();
    Config::AddLayer(ConfigLoaders::GenerateBaseConfigLoader());
    SConfig::Init();
    SConfig::GetInstance().SetRunningGameMetadata("GTST01");
  }
  void TearDown() override
  {
    EndGame();
    SConfig::Shutdown();
    Config::Shutdown();
    File::DeleteDirRecursively(m_folder);
  }

  static std::string Read(const std::string& path)
  {
    std::string text;
    File::ReadFileToString(path, text);
    return text;
  }
  // As BootManager.
  static void EndGame()
  {
    Config::ClearCurrentRunLayer();
    Config::RemoveLayer(Config::LayerType::GlobalGame);
    Config::RemoveLayer(Config::LayerType::LocalGame);
    SConfig::GetInstance().ResetRunningGameMetadata();
  }
  static std::string VRFile()
  {
    return File::GetUserPath(D_GAMESETTINGSVR_IDX) + "GTST01.ini";
  }
  static std::string GameFile() { return File::GetUserPath(D_GAMESETTINGS_IDX) + "GTST01.ini"; }
  static bool Has(const std::bitset<NUM_SETTINGS>& bits, SettingId id)
  {
    return bits[static_cast<std::size_t>(id)];
  }

  std::string m_folder;
};
}  // namespace

TEST_F(VRFrameUISettings, EverySettingCanBeReadAndWritten)
{
  for (const SettingRow& row : GetSettingRows())
  {
    if (row.id == SettingId::None)
      continue;
    const auto i = static_cast<std::size_t>(row.id);
    for (const SettingScope scope : {GLOBAL, PER_GAME})
    {
      const SettingValues before = ReadSettings();
      float value = before.game[i] != 0.0f ? 0.0f : 1.0f;
      if (row.kind == RowKind::Slider)
        value = SliderValue(row, 0.25f) != before.game[i] ? SliderValue(row, 0.25f) :
                                                            SliderValue(row, 0.75f);
      else if (!row.options.empty())
      {
        SettingState state;
        state.values = before;
        const std::vector<SettingOption> options =
            row.id == SettingId::Shader ? GetOptions(row, state) : row.options;
        ASSERT_GE(options.size(), 2u) << row.label;
        value = options[0].value != before.game[i] ? options[0].value : options[1].value;
      }
      WriteSetting(row.id, value, scope, true);
      const SettingValues after = ReadSettings();
      EXPECT_NEAR(after.game[i], value, 1e-3f) << row.label;
      const bool own = scope == PER_GAME && row.store != SettingStore::Global;
      EXPECT_EQ(Has(after.own_value, row.id), own) << row.label;
      if (own)
      {
        EXPECT_EQ(after.global[i], before.global[i]) << row.label;
      }
      else
      {
        EXPECT_NEAR(after.global[i], value, 1e-3f) << row.label;
      }
    }
  }
  SettingState state;
  state.values = ReadSettings();
  for (const MenuSection section : {MenuSection::Screen, MenuSection::General,
                                    MenuSection::Graphics, MenuSection::Immersive})
  {
    EXPECT_GT(CountOwnValues(section, state), 0);
    UseGlobalValues(section);
    state.values = ReadSettings();
    EXPECT_EQ(CountOwnValues(section, state), 0);
  }
  EXPECT_FALSE(File::Exists(VRFile()));
}

// Immersive Mode is the saved display, with the Display row's key and values: a setting saved
// before reads as the switch, and the switch writes what the Display row wrote, for every game
// and for one.
TEST_F(VRFrameUISettings, ImmersiveModeIsTheSavedDisplay)
{
  constexpr auto SWITCH = static_cast<std::size_t>(SettingId::ImmersiveMode);
  EXPECT_EQ(GetSettingLocation(SettingId::ImmersiveMode),
            Config::GFX_VR_PRESENTATION_MODE.GetLocation());
  EXPECT_EQ(GetSettingRow(SettingId::ImmersiveMode).store, SettingStore::VRFile);

  // Saved before, for every game: Stereoscopic 3D is Off, Immersive On.
  Config::SetBase(Config::GFX_VR_PRESENTATION_MODE, OpenXRPresentationMode::StereoScreen);
  EXPECT_EQ(ReadSettings().global[SWITCH], 0.0f);
  Config::SetBase(Config::GFX_VR_PRESENTATION_MODE, OpenXRPresentationMode::Immersive);
  EXPECT_EQ(ReadSettings().global[SWITCH], 1.0f);
  // And a game's own, in its file.
  File::CreateFullPath(VRFile());
  File::WriteStringToFile(
      VRFile(), fmt::format("[Graphics.VR]\nPresentationMode = {}\n",
                            static_cast<int>(OpenXRPresentationMode::StereoScreen)));
  SConfig::GetInstance().ReloadGameVRConfigOverrides();
  SettingValues values = ReadSettings();
  EXPECT_EQ(values.game[SWITCH], 0.0f);
  EXPECT_EQ(values.global[SWITCH], 1.0f);
  EXPECT_TRUE(Has(values.own_value, SettingId::ImmersiveMode));
  // The game's own goes from its file. The display shown stays until it is switched
  // (VrUi::UseGlobalValues switches it); the game's next start has every game's.
  UseGlobalValues(MenuSection::Immersive);
  values = ReadSettings();
  EXPECT_FALSE(Has(values.own_value, SettingId::ImmersiveMode));
  EXPECT_EQ(Read(VRFile()).find("PresentationMode"), std::string::npos);
  EndGame();
  SConfig::GetInstance().SetRunningGameMetadata("GTST01");
  EXPECT_EQ(ReadSettings().game[SWITCH], 1.0f);

  // Written: the same values.
  for (const SettingScope scope : {GLOBAL, PER_GAME})
  {
    for (const bool on : {true, false, true})
    {
      const OpenXRPresentationMode mode =
          on ? OpenXRPresentationMode::Immersive : OpenXRPresentationMode::StereoScreen;
      WriteSetting(SettingId::ImmersiveMode, on ? 1.0f : 0.0f, scope, true);
      values = ReadSettings();
      EXPECT_EQ(values.game[SWITCH], on ? 1.0f : 0.0f);
      EXPECT_EQ(Config::Get(Config::GFX_VR_PRESENTATION_MODE), mode);
      if (scope == GLOBAL)
      {
        EXPECT_EQ(Config::GetBase(Config::GFX_VR_PRESENTATION_MODE), mode);
      }
      else
      {
        EXPECT_TRUE(Has(values.own_value, SettingId::ImmersiveMode));
        EXPECT_NE(Read(VRFile()).find(
                      fmt::format("PresentationMode = {}", static_cast<int>(mode))),
                  std::string::npos);
      }
    }
  }
  // It can be turned on where the rest of the page is locked.
  SettingState state;
  state.immersive = false;
  EXPECT_EQ(GetLock(GetSettingRow(SettingId::ImmersiveMode), state), Lock::None);
  EXPECT_EQ(GetLock(GetSettingRow(SettingId::WorldScale), state), Lock::ImmersiveOnly);
  state.can_switch_mode = false;
  EXPECT_EQ(GetLock(GetSettingRow(SettingId::ImmersiveMode), state), Lock::DisplayFixed);
}

// Foveated Rendering is one row: a config with the old Eye-Tracked Foveation switch on and the
// level Off gets Medium, for every game and in a game's own file, and nothing reads the switch
// after that.
TEST_F(VRFrameUISettings, OldEyeTrackedFoveationBecomesMedium)
{
  constexpr auto ROW = static_cast<std::size_t>(SettingId::FoveatedRendering);
  Config::SetBase(Config::GFX_VR_FOVEATION_LEVEL, 0);
  Config::SetBase(Config::GFX_VR_EYE_TRACKED_FOVEATION, true);
  Config::Save();
  SConfig::GetInstance().LoadSettings();
  EXPECT_EQ(Config::GetBase(Config::GFX_VR_FOVEATION_LEVEL), Config::GFX_VR_FOVEATION_LEVEL_MEDIUM);
  EXPECT_FALSE(Config::GetBase(Config::GFX_VR_EYE_TRACKED_FOVEATION));
  // A level of its own stays.
  Config::SetBase(Config::GFX_VR_FOVEATION_LEVEL, 3);
  Config::SetBase(Config::GFX_VR_EYE_TRACKED_FOVEATION, true);
  Config::Save();
  SConfig::GetInstance().LoadSettings();
  EXPECT_EQ(Config::GetBase(Config::GFX_VR_FOVEATION_LEVEL), 3);

  // A game's own file.
  Config::SetBase(Config::GFX_VR_FOVEATION_LEVEL, 0);
  File::CreateFullPath(VRFile());
  File::WriteStringToFile(VRFile(), "[Graphics.VR]\nEyeTrackedFoveation = True\n");
  SConfig::GetInstance().ReloadGameVRConfigOverrides();
  EXPECT_EQ(Config::Get(Config::GFX_VR_FOVEATION_LEVEL), Config::GFX_VR_FOVEATION_LEVEL_MEDIUM);
  EXPECT_EQ(ReadSettings().game[ROW], 2.0f);
  // A level chosen for the game takes the old switch out of its file: Off stays Off.
  WriteSetting(SettingId::FoveatedRendering, 0.0f, PER_GAME, true);
  EXPECT_EQ(Read(VRFile()).find("EyeTrackedFoveation"), std::string::npos);
  EndGame();
  SConfig::GetInstance().SetRunningGameMetadata("GTST01");
  EXPECT_EQ(Config::Get(Config::GFX_VR_FOVEATION_LEVEL), 0);
}

TEST_F(VRFrameUISettings, PerGameInTheVRFile)
{
  constexpr auto ID = SettingId::ScreenDepth;
  constexpr auto AT = static_cast<std::size_t>(ID);
  const float base = Config::GetBase(Config::GFX_VR_SCREEN_DEPTH);
  // A slider that is being moved.
  WriteSetting(ID, 40.0f, PER_GAME, false);
  EXPECT_EQ(Config::Get(Config::GFX_VR_SCREEN_DEPTH), 40.0f);
  EXPECT_FALSE(File::Exists(VRFile()));
  WriteSetting(ID, 45.0f, PER_GAME, true);
  EXPECT_NE(Read(VRFile()).find("ScreenDepth = 45"), std::string::npos);
  EXPECT_EQ(Config::GetBase(Config::GFX_VR_SCREEN_DEPTH), base);
  SettingValues values = ReadSettings();
  EXPECT_EQ(values.game[AT], 45.0f);
  EXPECT_EQ(values.global[AT], base);
  EXPECT_TRUE(Has(values.own_value, ID));
  EXPECT_TRUE(Has(values.game_value, ID));

  // The game starts again.
  EndGame();
  EXPECT_EQ(Config::Get(Config::GFX_VR_SCREEN_DEPTH), base);
  SConfig::GetInstance().SetRunningGameMetadata("GTST01");
  EXPECT_EQ(Config::Get(Config::GFX_VR_SCREEN_DEPTH), 45.0f);
  EXPECT_TRUE(Has(ReadSettings().own_value, ID));

  WriteSetting(ID, 70.0f, GLOBAL, true);
  EXPECT_EQ(Config::Get(Config::GFX_VR_SCREEN_DEPTH), 45.0f);
  UseGlobalValues(MenuSection::Graphics);
  EXPECT_EQ(Config::Get(Config::GFX_VR_SCREEN_DEPTH), 70.0f);
  EXPECT_FALSE(File::Exists(VRFile()));
  values = ReadSettings();
  EXPECT_FALSE(Has(values.own_value, ID));
  EXPECT_FALSE(Has(values.game_value, ID));
}

TEST_F(VRFrameUISettings, ValuesForSeveralGamesStay)
{
  // "GTS.ini" is for every region.
  const std::string path = File::GetUserPath(D_GAMESETTINGSVR_IDX) + "GTS.ini";
  File::CreateFullPath(path);
  File::WriteStringToFile(path, "[Graphics.VR]\nScreenDepth = 30\n");
  SConfig::GetInstance().ReloadGameVRConfigOverrides();
  SettingValues values = ReadSettings();
  EXPECT_TRUE(Has(values.game_value, SettingId::ScreenDepth));
  EXPECT_FALSE(Has(values.own_value, SettingId::ScreenDepth));
  WriteSetting(SettingId::ScreenDepth, 60.0f, PER_GAME, true);
  EXPECT_EQ(Config::Get(Config::GFX_VR_SCREEN_DEPTH), 60.0f);
  UseGlobalValues(MenuSection::Graphics);
  EXPECT_EQ(Config::Get(Config::GFX_VR_SCREEN_DEPTH), 30.0f);
  EXPECT_TRUE(Has(ReadSettings().game_value, SettingId::ScreenDepth));
  EXPECT_NE(Read(path).find("ScreenDepth = 30"), std::string::npos);
}

TEST_F(VRFrameUISettings, PerGameInTheGameFile)
{
  const int base = Config::GetBase(Config::GFX_EFB_SCALE);
  WriteSetting(SettingId::InternalResolution, 3.0f, PER_GAME, true);
  EXPECT_EQ(Config::Get(Config::GFX_EFB_SCALE), 3);
  EXPECT_EQ(Config::GetBase(Config::GFX_EFB_SCALE), base);
  EXPECT_NE(Read(GameFile()).find("InternalResolution = 3"), std::string::npos);
  EXPECT_TRUE(Has(ReadSettings().own_value, SettingId::InternalResolution));
  // A hot key changes it until the game ends; the menu's value is from now on.
  Config::SetCurrent(Config::GFX_EFB_SCALE, 1);
  WriteSetting(SettingId::InternalResolution, 4.0f, PER_GAME, true);
  EXPECT_EQ(Config::Get(Config::GFX_EFB_SCALE), 4);
  UseGlobalValues(MenuSection::Graphics);
  EXPECT_EQ(Config::Get(Config::GFX_EFB_SCALE), base);
  EXPECT_EQ(Read(GameFile()).find("InternalResolution"), std::string::npos);
}

TEST_F(VRFrameUISettings, WhereItIs)
{
  using namespace GameSettingScope;
  SetWhereItIs(Config::GFX_VR_SCREEN_SIZE, 2.0f, Store::VRFile);
  EXPECT_EQ(Config::GetBase(Config::GFX_VR_SCREEN_SIZE), 2.0f);
  EXPECT_FALSE(File::Exists(VRFile()));
  SetForGame(Config::GFX_VR_SCREEN_SIZE, 3.0f, Store::VRFile);
  SetWhereItIs(Config::GFX_VR_SCREEN_SIZE, 3.5f, Store::VRFile);
  EXPECT_EQ(Config::GetBase(Config::GFX_VR_SCREEN_SIZE), 2.0f);
  EXPECT_EQ(Config::Get(Config::GFX_VR_SCREEN_SIZE), 3.5f);
  EXPECT_NE(Read(VRFile()).find("ScreenSize = 3.5"), std::string::npos);
}

namespace
{
PadBinding On(std::string name)
{
  return {{std::move(name)}, {}};
}

struct Editor
{
  PadEdit edit;
  Controllers raw{};

  const PadBinding& Get(PadTarget target) const
  {
    return edit.GetView().table[static_cast<std::size_t>(target)];
  }
  PadEdit::Event Frame(float seconds = 0.011f, bool on_cancel = false)
  {
    return edit.Update(raw, seconds, on_cancel);
  }
};

PadTable GameCubeTable()
{
  PadTable table;
  const auto set = [&table](PadTarget target, PadBinding binding) {
    table[static_cast<std::size_t>(target)] = std::move(binding);
  };
  set(PadTarget::A, On("B"));
  set(PadTarget::B, On("A"));
  set(PadTarget::L, On("Left Trigger"));
  set(PadTarget::Z, {{}, "`Right Bumper` & `X`"});
  set(PadTarget::X, {{"Y", "Left Bumper"}, {}});
  set(PadTarget::Stick,
      {{"Left Stick Up", "Left Stick Down", "Left Stick Left", "Left Stick Right"}, {}});
  set(PadTarget::CStick,
      {{"Right Stick Up", "Right Stick Down", "Right Stick Left", "Right Stick Right"}, {}});
  return table;
}
}  // namespace

TEST(VRFrameUI, DirectionsAreTheirStick)
{
  EXPECT_EQ(DescribeUp("`D-Pad Up` | `Left Stick Up`"), "D-Pad or Left Stick");
  EXPECT_EQ(DescribeUp("`Y`"), "Y");
  EXPECT_EQ(DescribeUp("`Left Stick Up` & !`X`"), "Left Stick Up & !X");
}

TEST(VRFrameUI, BindingsAreExpressions)
{
  EXPECT_EQ(ParseBinding("`A`"), On("A"));
  EXPECT_EQ(ParseBinding(" `Right Trigger` | `A` "), (PadBinding{{"Right Trigger", "A"}, {}}));
  EXPECT_EQ(ParseBinding("").names.size(), 0u);
  EXPECT_EQ(ParseBinding("`A` & `B`").custom, "`A` & `B`");
  EXPECT_EQ(ParseBinding("if(`A`|`B`,1,0)").custom, "if(`A`|`B`,1,0)");
  for (const char* const text : {"`A`", "`Right Trigger` | `A`", "", "`A` & !`B`"})
    EXPECT_EQ(MakeExpression(ParseBinding(text)), text);
  EXPECT_EQ(DescribeBinding(PadTarget::A, ParseBinding("`X` | `Y`")), "X or Y");
  EXPECT_EQ(DescribeBinding(PadTarget::A, ParseBinding("")), "None");
  EXPECT_EQ(DescribeBinding(PadTarget::A, ParseBinding("`X` & `Y`")), "Custom");
  const PadTable table = GameCubeTable();
  EXPECT_EQ(DescribeBinding(PadTarget::Stick, table[static_cast<std::size_t>(PadTarget::Stick)]),
            "Left Stick");
}

TEST(VRFrameUI, EditControlsSwaps)
{
  Editor e;
  e.edit.Begin(PadKind::GameCube, GameCubeTable());
  // The trigger that chose the chip is still down.
  e.raw[1].trigger_value = 1.0f;
  e.edit.Choose(PadTarget::A);
  EXPECT_TRUE(e.edit.IsListening());
  EXPECT_EQ(GetPrompt(e.edit.GetView()), "Press a Button\u2026");
  EXPECT_EQ(e.Frame(), PadEdit::Event::None);
  e.raw[1].trigger_value = 0.0f;
  EXPECT_EQ(e.Frame(), PadEdit::Event::None);
  e.raw[1].primary_button = true;
  EXPECT_EQ(e.Frame(), PadEdit::Event::Changed);
  EXPECT_FALSE(e.edit.IsListening());
  EXPECT_EQ(e.Get(PadTarget::A), On("A"));
  EXPECT_EQ(e.Get(PadTarget::B), On("B"));
  auto changes = e.edit.TakeChanges();
  std::ranges::sort(changes);
  EXPECT_EQ(changes, (std::vector{PadTarget::A, PadTarget::B}));
  EXPECT_TRUE(e.edit.TakeChanges().empty());

  // The same again changes nothing.
  e.raw = {};
  e.edit.Choose(PadTarget::A);
  e.Frame();
  e.raw[1].primary_button = true;
  EXPECT_EQ(e.Frame(), PadEdit::Event::Cancelled);
  EXPECT_TRUE(e.edit.TakeChanges().empty());

  // One of two inputs is exchanged.
  e.raw = {};
  e.edit.Choose(PadTarget::L);
  e.Frame();
  e.raw[0].bumper_button = true;
  EXPECT_EQ(e.Frame(), PadEdit::Event::Changed);
  EXPECT_EQ(e.Get(PadTarget::L), On("Left Bumper"));
  EXPECT_EQ(e.Get(PadTarget::X), (PadBinding{{"Y", "Left Trigger"}, {}}));

  // A formula is kept until it is replaced.
  e.raw = {};
  e.edit.Choose(PadTarget::Y);
  e.Frame();
  e.raw[1].bumper_button = true;
  EXPECT_EQ(e.Frame(), PadEdit::Event::Changed);
  EXPECT_EQ(e.Get(PadTarget::Z).custom, "`Right Bumper` & `X`");
}

// Share Buttons off is the swap above; on, a press adds the button and nobody else changes.
TEST(VRFrameUI, ShareButtonsAdds)
{
  PadEdit edit;
  EXPECT_FALSE(edit.GetShareButtons());
  const PadTable table = GameCubeTable();
  edit.SetShareButtons(true);
  edit.Begin(PadKind::GameCube, table);
  EXPECT_TRUE(edit.GetShareButtons());
  const auto get = [&edit](PadTarget target) {
    return edit.GetView().table[static_cast<std::size_t>(target)];
  };
  // GameCube A gets the Frame's A too, and B keeps it.
  edit.Choose(PadTarget::A);
  EXPECT_EQ(edit.Press(PadInput::A), PadEdit::Event::Changed);
  EXPECT_EQ(get(PadTarget::A), (PadBinding{{"B", "A"}, {}}));
  EXPECT_EQ(get(PadTarget::B), On("A"));
  EXPECT_EQ(edit.TakeChanges(), std::vector{PadTarget::A});
  EXPECT_EQ(DescribeBinding(PadTarget::A, get(PadTarget::A)), "B or A");
  // Every other control is as it was.
  for (const PadTarget target : GetTargets(PadKind::GameCube))
  {
    if (target != PadTarget::A)
      EXPECT_EQ(get(target), table[static_cast<std::size_t>(target)]) << GetTargetName(target);
  }
  // A third.
  edit.Choose(PadTarget::A);
  EXPECT_EQ(edit.Press(PadInput::RightBumper), PadEdit::Event::Changed);
  EXPECT_EQ(get(PadTarget::A), (PadBinding{{"B", "A", "Right Bumper"}, {}}));
  EXPECT_EQ(get(PadTarget::Z), table[static_cast<std::size_t>(PadTarget::Z)]);
  EXPECT_EQ(MakeExpression(get(PadTarget::A)), "`B` | `A` | `Right Bumper`");
}

TEST(VRFrameUI, ShareButtonsTakesBack)
{
  PadEdit edit;
  edit.SetShareButtons(true);
  PadTable table = GameCubeTable();
  table[static_cast<std::size_t>(PadTarget::A)] = {{"B", "A"}, {}};
  edit.Begin(PadKind::GameCube, table);
  const auto get = [&edit](PadTarget target) {
    return edit.GetView().table[static_cast<std::size_t>(target)];
  };
  // Pressed again: taken off.
  edit.Choose(PadTarget::A);
  EXPECT_EQ(edit.Press(PadInput::A), PadEdit::Event::Changed);
  EXPECT_EQ(get(PadTarget::A), On("B"));
  EXPECT_EQ(get(PadTarget::B), On("A"));
  // Never the last one.
  edit.Choose(PadTarget::A);
  EXPECT_EQ(edit.Press(PadInput::B), PadEdit::Event::Cancelled);
  EXPECT_EQ(get(PadTarget::A), On("B"));
  EXPECT_FALSE(edit.IsListening());
  // One without any gets its first.
  edit.Choose(PadTarget::Start);
  EXPECT_EQ(edit.Press(PadInput::Menu), PadEdit::Event::Changed);
  EXPECT_EQ(get(PadTarget::Start), On("Menu"));
  // A formula is replaced by the button: it has no list to add to.
  edit.Choose(PadTarget::Z);
  EXPECT_EQ(edit.Press(PadInput::Y), PadEdit::Event::Changed);
  EXPECT_EQ(get(PadTarget::Z), On("Y"));
  EXPECT_EQ(get(PadTarget::X), (PadBinding{{"Y", "Left Bumper"}, {}}));
}

TEST(VRFrameUI, ShareButtonsOffSwaps)
{
  PadEdit edit;
  edit.SetShareButtons(false);
  edit.Begin(PadKind::GameCube, GameCubeTable());
  edit.Choose(PadTarget::A);
  EXPECT_EQ(edit.Press(PadInput::A), PadEdit::Event::Changed);
  EXPECT_EQ(edit.GetView().table[static_cast<std::size_t>(PadTarget::A)], On("A"));
  EXPECT_EQ(edit.GetView().table[static_cast<std::size_t>(PadTarget::B)], On("B"));
}

TEST(VRFrameUI, EditControlsCancels)
{
  Editor e;
  const PadTable table = GameCubeTable();
  e.edit.Begin(PadKind::GameCube, table);
  // Choosing it again.
  e.edit.Choose(PadTarget::A);
  e.edit.Choose(PadTarget::A);
  EXPECT_FALSE(e.edit.IsListening());
  // Not a control of this controller.
  e.edit.Choose(PadTarget::One);
  EXPECT_FALSE(e.edit.IsListening());
  // The trigger on Cancel.
  e.edit.Choose(PadTarget::A);
  e.Frame(0.011f, true);
  e.raw[1].trigger_value = 1.0f;
  EXPECT_EQ(e.Frame(0.011f, true), PadEdit::Event::Cancelled);
  // Nobody presses anything.
  e.raw = {};
  e.edit.Choose(PadTarget::B);
  e.Frame();
  for (int i = 0; i < 59; ++i)
  {
    EXPECT_EQ(e.Frame(0.1f), PadEdit::Event::None);
    if (i == 20)
    {
      EXPECT_EQ(e.edit.GetView().countdown, 0);
    }
    if (i == 45)
    {
      EXPECT_EQ(e.edit.GetView().countdown, 2);
    }
  }
  EXPECT_EQ(GetPrompt(e.edit.GetView()), "Press a Button\u2026 1");
  PadEdit::Event event = PadEdit::Event::None;
  for (int i = 0; i < 3 && event == PadEdit::Event::None; ++i)
    event = e.Frame(0.1f);
  EXPECT_EQ(event, PadEdit::Event::Cancelled);
  EXPECT_EQ(e.edit.GetView().table, table);
  EXPECT_TRUE(e.edit.TakeChanges().empty());
}

TEST(VRFrameUI, EditControlsSticks)
{
  Editor e;
  e.edit.Begin(PadKind::GameCube, GameCubeTable());
  e.edit.Choose(PadTarget::Stick);
  e.Frame();
  // A button is no answer.
  e.raw[1].primary_button = true;
  EXPECT_EQ(e.Frame(), PadEdit::Event::None);
  e.raw = {};
  e.raw[1].thumbstick_y = 0.9f;
  EXPECT_EQ(e.Frame(), PadEdit::Event::Next);
  EXPECT_EQ(GetPrompt(e.edit.GetView()), "Push the Stick Right\u2026");
  EXPECT_EQ(e.Frame(), PadEdit::Event::None);
  // The other stick is not it.
  e.raw[0].thumbstick_x = 0.9f;
  EXPECT_EQ(e.Frame(), PadEdit::Event::None);
  e.raw = {};
  e.Frame();
  e.raw[1].thumbstick_x = 0.9f;
  EXPECT_EQ(e.Frame(), PadEdit::Event::Changed);
  EXPECT_EQ(DescribeBinding(PadTarget::Stick, e.Get(PadTarget::Stick)), "Right Stick");
  EXPECT_EQ(DescribeBinding(PadTarget::CStick, e.Get(PadTarget::CStick)), "Left Stick");
  EXPECT_EQ(e.Get(PadTarget::Stick).names,
            (std::vector<std::string>{"Right Stick Up", "Right Stick Down", "Right Stick Left",
                                      "Right Stick Right"}));
}

TEST(VRFrameUI, EditControlsOfTheWiiRemote)
{
  Editor e;
  e.edit.Begin(PadKind::WiiNunchuk, {});
  // Its D-Pad is in the mapping, too.
  e.edit.Choose(PadTarget::DPadUp);
  e.Frame();
  e.raw[0].dpad_up = true;
  EXPECT_EQ(e.Frame(), PadEdit::Event::Changed);
  EXPECT_EQ(e.Get(PadTarget::DPadUp), On("D-Pad Up"));
  e.raw = {};
  e.edit.Choose(PadTarget::One);
  e.Frame();
  e.raw[0].view_button = true;
  EXPECT_EQ(e.Frame(), PadEdit::Event::Changed);
  EXPECT_EQ(e.Get(PadTarget::One), On("View"));
  // The right stick is its D-Pad.
  e.raw = {};
  e.edit.Choose(PadTarget::NunchukStick);
  e.Frame();
  e.raw[1].thumbstick_y = 1.0f;
  EXPECT_EQ(e.Frame(), PadEdit::Event::None);

  // The Classic Controller has a right stick of its own.
  e = {};
  e.edit.Begin(PadKind::WiiClassic, {});
  e.edit.Choose(PadTarget::NunchukStick);
  EXPECT_FALSE(e.edit.IsListening());
  e.edit.Choose(PadTarget::RightStick);
  e.Frame();
  e.raw[1].thumbstick_y = 1.0f;
  EXPECT_EQ(e.Frame(), PadEdit::Event::Next);
}

TEST(VRFrameUI, ChipsAreApart)
{
  using FrameXr::Menu::Rect;
  for (std::size_t i = 0; i < NUM_PAD_KINDS; ++i)
  {
    const auto kind = static_cast<PadKind>(i);
    const Rect area{128.0f, 88.0f, 800.0f, 476.0f};
    const auto chips = GetPadChips(kind, area);
    EXPECT_EQ(chips.size(), GetTargets(kind).size());
    const Rect art = GetPadEditArt(kind, area);
    for (const PadChip& a : chips)
    {
      const auto apart = [&a](const Rect& b) {
        return a.rect.x1 <= b.x0 || b.x1 <= a.rect.x0 || a.rect.y1 <= b.y0 || b.y1 <= a.rect.y0;
      };
      EXPECT_TRUE(apart(art)) << GetTargetName(a.target);
      EXPECT_TRUE(a.rect.y0 >= area.y0 && a.rect.y1 <= area.y1) << GetTargetName(a.target);
      for (const PadChip& b : chips)
        EXPECT_TRUE(a.target == b.target || apart(b.rect)) << GetTargetName(a.target);
    }
  }
}

TEST(VRFrameUI, EditControlsHasAChipForEveryControl)
{
  for (const PadKind kind : {PadKind::GameCube, PadKind::WiiRemote, PadKind::WiiRemoteSideways,
                             PadKind::WiiNunchuk, PadKind::WiiClassic})
  {
    MenuState s;
    s.tab = MenuTab::Controls;
    s.page = MenuPage::EditControls;
    s.pad = kind;
    std::set<int> chips;
    for (const MenuWidget& w : VrMenu::Layout(s))
    {
      if (w.item == MenuItem::EditChip)
        chips.insert(w.index);
    }
    EXPECT_EQ(chips.size(), GetTargets(kind).size());
    for (const PadTarget target : GetTargets(kind))
      EXPECT_TRUE(chips.contains(static_cast<int>(target)));
  }
}

TEST(VRFrameUI, OnlyWiiGamesHaveAChoiceOfController)
{
  MenuState s;
  s.tab = MenuTab::Controls;
  const auto has = [&s] {
    const auto widgets = VrMenu::Layout(s);
    return std::ranges::find(widgets, MenuItem::Controller, &MenuWidget::item) != widgets.end();
  };
  EXPECT_FALSE(has());
  s.wii = true;
  EXPECT_TRUE(has());
  // A chip for each, the game's one filled, all on the page and apart.
  for (int controller = -1; controller < static_cast<int>(VRWiiController::NAMES.size());
       ++controller)
  {
    s.controller = controller;
    const auto widgets = VrMenu::Layout(s);
    std::vector<const MenuWidget*> chips;
    for (const MenuWidget& w : widgets)
    {
      if (w.item == MenuItem::Controller)
        chips.push_back(&w);
    }
    ASSERT_EQ(chips.size(), VRWiiController::NAMES.size());
    for (std::size_t i = 0; i < chips.size(); ++i)
    {
      EXPECT_EQ(chips[i]->index, static_cast<int>(i));
      EXPECT_EQ(chips[i]->active, static_cast<int>(i) == controller);
      EXPECT_FALSE(chips[i]->label.empty());
      EXPECT_LE(chips[i]->rect.x1, VrMenu::WIDTH - 16.0f);
      if (i > 0)
      {
        EXPECT_GT(chips[i]->rect.x0, chips[i - 1]->rect.x1);
      }
    }
  }
  EXPECT_EQ(static_cast<int>(VRWiiController::Choice::RemoteNunchuk), 2);
  EXPECT_EQ(GetControllerChipLabel("Wii Remote"), "Wii Remote");
  EXPECT_EQ(GetControllerChipLabel("Wii Remote + Nunchuk"), "+ Nunchuk");
  EXPECT_EQ(GetControllerChipLabel("Wii Remote (Sideways)"), "Sideways");
  EXPECT_EQ(GetControllerChipLabel("Classic Controller"), "Classic");
  EXPECT_EQ(GetControllerChipLabel("GameCube Controller"), "GameCube");
  // Every choice has its drawing, and the drawing its name.
  for (int i = 0; i < static_cast<int>(VRWiiController::NAMES.size()); ++i)
    EXPECT_STREQ(GetPadName(GetControllerPad(i)), VRWiiController::NAMES[static_cast<std::size_t>(i)]);
  EXPECT_EQ(GetControllerPad(-1), PadKind::WiiRemote);
  EXPECT_EQ(GetControllerPad(99), PadKind::WiiRemote);
}

TEST(VRFrameUI, ControlsHaveGlobalAndPerGame)
{
  MenuState s;
  s.tab = MenuTab::Controls;
  const auto find = [&s](MenuItem item) {
    const auto widgets = VrMenu::Layout(s);
    const auto it = std::ranges::find(widgets, item, &MenuWidget::item);
    return it != widgets.end() ? std::optional<MenuWidget>(*it) : std::nullopt;
  };
  ASSERT_TRUE(find(MenuItem::ControlsScope));
  EXPECT_EQ(find(MenuItem::ControlsScope)->selected, 0);
  EXPECT_TRUE(find(MenuItem::ControlsMore)->disabled);
  EXPECT_EQ(find(MenuItem::EditControls)->label, "Edit Controls");
  // The button is under the scope.
  EXPECT_GE(find(MenuItem::EditControls)->rect.y0, find(MenuItem::ControlsScope)->rect.y1);

  s.pad_scope = SettingScope::PerGame;
  EXPECT_EQ(find(MenuItem::ControlsScope)->selected, 1);
  EXPECT_FALSE(find(MenuItem::ControlsMore)->disabled);
  s.open_pad_scope = true;
  ASSERT_TRUE(find(MenuItem::PopupOption));

  s.open_pad_scope = false;
  s.pad_scope_lock = "The game's settings name a profile.";
  EXPECT_TRUE(find(MenuItem::ControlsScope)->disabled);
  EXPECT_EQ(find(MenuItem::ControlsScope)->tooltip, s.pad_scope_lock);

  // Shortcuts has neither.
  s.controls_page = 1;
  EXPECT_FALSE(find(MenuItem::ControlsScope));
  EXPECT_FALSE(find(MenuItem::EditControls));
}

TEST(VRFrameUI, EveryProfileIsOnAPage)
{
  MenuState state;
  EXPECT_EQ(GetPadProfileOptions(state), std::vector<std::string>{NO_PAD_PROFILE});
  for (int i = 0; i < 8; ++i)
    state.pad_profiles.push_back(fmt::format("Profile {}", i));
  EXPECT_EQ(GetPadProfileOptions(state).size(), 9u);
  EXPECT_EQ(GetPadProfileOptions(state).back(), "Profile 7");
  // The game's, which is nowhere else.
  state.pad_profile = "Gone";
  std::set<std::string> seen;
  for (state.pad_profile_page = 0; state.pad_profile_page < 2; ++state.pad_profile_page)
  {
    const std::vector<std::string> options = GetPadProfileOptions(state);
    EXPECT_LE(options.size(), MAX_PAD_PROFILES);
    EXPECT_EQ(options.back(), MORE_PAD_PROFILES);
    seen.insert(options.begin(), options.end() - 1);
  }
  EXPECT_EQ(seen.size(), 10u);
  EXPECT_EQ(GetPadProfileOptions(state).front(), NO_PAD_PROFILE);
  EXPECT_STREQ(NO_PAD_PROFILE, "Default");
}

// One store, two views: a row is one config key, and what the key has at first is something the
// row can show.
TEST_F(VRFrameUISettings, EveryRowIsOneConfigKey)
{
  const SettingValues values = ReadSettings();
  std::set<std::string> seen;
  for (const SettingRow& row : GetSettingRows())
  {
    if (row.kind == RowKind::Header)
      continue;
    const Config::Location& location = GetSettingLocation(row.id);
    EXPECT_FALSE(location.key.empty()) << row.label;
    EXPECT_TRUE(seen.insert(fmt::format("{}/{}/{}", static_cast<int>(location.system),
                                        location.section, location.key))
                    .second)
        << row.label;
    const float value = values.global[static_cast<std::size_t>(row.id)];
    if (!row.options.empty())
    {
      EXPECT_GE(FindOption(row.options, value), 0) << row.label << " " << value;
    }
    else if (row.kind == RowKind::Slider)
    {
      EXPECT_GE(value, row.minimum) << row.label;
      EXPECT_LE(value, row.maximum) << row.label;
    }
    // A game's value of a VR key is in its VR file, as on the game's VR page; Dolphin's own keys
    // are in its game settings.
    const bool vr_key = location.system == Config::System::GFX && location.section == "VR";
    if (row.store == SettingStore::VRFile)
    {
      EXPECT_TRUE(vr_key) << row.label;
    }
    if (row.store == SettingStore::LocalGame)
    {
      EXPECT_FALSE(vr_key) << row.label;
    }
  }
}

TEST_F(VRFrameUISettings, ControllerIsKeptPerGame)
{
  using namespace GameSettingScope;
  using VRWiiController::Choice;
  SetForGame(VRWiiController::VR_WII_CONTROLLER, Choice::RemoteSideways, Store::LocalGame);
  SetForGame(Config::WIIMOTE_1_SOURCE, WiimoteSource::None, Store::LocalGame);
  SetForGame(Config::GetInfoForSIDevice(0), SerialInterface::SIDEVICE_NONE, Store::LocalGame);
  EndGame();
  EXPECT_EQ(Config::Get(VRWiiController::VR_WII_CONTROLLER), Choice::None);
  EXPECT_NE(Config::Get(Config::WIIMOTE_1_SOURCE), WiimoteSource::None);
  SConfig::GetInstance().SetRunningGameMetadata("GTST01");
  EXPECT_EQ(Config::Get(VRWiiController::VR_WII_CONTROLLER), Choice::RemoteSideways);
  EXPECT_EQ(Config::Get(Config::WIIMOTE_1_SOURCE), WiimoteSource::None);
  EXPECT_EQ(Config::Get(Config::GetInfoForSIDevice(0)), SerialInterface::SIDEVICE_NONE);
}

TEST(VRFrameUI, ScreenCurveSteps)
{
  EXPECT_EQ(StepScreenCurve(0.0f, 1), 15.0f);
  EXPECT_EQ(StepScreenCurve(15.0f, -1), 0.0f);
  EXPECT_EQ(StepScreenCurve(0.0f, -1), 0.0f);
  EXPECT_EQ(StepScreenCurve(90.0f, 1), 90.0f);
  EXPECT_EQ(StepScreenCurve(20.0f, 1), 30.0f);
  EXPECT_EQ(StepScreenCurve(20.0f, -1), 15.0f);
  const SettingRow& row = GetSettingRow(SettingId::ScreenCurve);
  EXPECT_EQ(FormatValue(row, 45.0f), "45\u00b0");
  EXPECT_EQ(FormatValue(row, 0.0f), "Off");
  EXPECT_EQ(SliderValue(row, 1.0f), 90.0f);
}

TEST(VRFrameUI, GrabHintIsInItsRow)
{
  namespace ToastFit = FrameXr::ToastFit;
  frame_xr::ui::InitFonts();
  frame_xr::ui::Canvas canvas;
  canvas.Init(ToastFit::kAtlasW, ToastFit::kRowPx * 2);
  std::ranges::fill(canvas.px, 0u);
  const ToastFit::Box box = DrawGrabHint(&canvas, 1);
  EXPECT_LE(box.box_px, ToastFit::kAtlasW);
  const auto is_drawn = [](u32 pixel) { return pixel != 0; };
  const auto row = canvas.px.begin() + ToastFit::kAtlasW * ToastFit::kRowPx;
  EXPECT_TRUE(std::none_of(canvas.px.begin(), row, is_drawn));
  EXPECT_TRUE(std::any_of(row, canvas.px.end(), is_drawn));
}

TEST(VRFrameUI, OneDepthForEachDisplay)
{
  SettingState s;
  s.Set(SettingId::ScreenDepth, 100.0f);  // 3D Depth on (Off greys out Convergence)
  const SettingRow& screen = GetSettingRow(SettingId::ScreenDepth);
  const SettingRow& immersive = GetSettingRow(SettingId::Strength3D);
  EXPECT_EQ(screen.label, "3D Depth");
  EXPECT_EQ(screen.label, immersive.label);
  EXPECT_NE(screen.section, immersive.section);
  // Convergence is Stereoscopic 3D's; World Scale is Immersive's.
  const SettingRow& convergence = GetSettingRow(SettingId::Convergence);
  const SettingRow& world = GetSettingRow(SettingId::WorldScale);
  EXPECT_EQ(convergence.label, "Convergence");
  EXPECT_EQ(world.label, "World Scale");
  EXPECT_EQ(GetSettingRow(SettingId::HudLayerSeparation).label, "HUD Layer Separation");
  for (const bool in : {false, true})
  {
    s.immersive = in;
    EXPECT_EQ(GetLock(screen, s) == Lock::None, !in);
    EXPECT_EQ(GetLock(immersive, s) == Lock::None, in);
    EXPECT_EQ(GetLock(convergence, s) == Lock::None, !in);
    EXPECT_EQ(GetLock(world, s) == Lock::None, in);
  }
}

TEST(VRFrameUI, FlatShortcuts)
{
  using Common::VR::FlatShortcuts;
  FlatShortcuts shortcuts;
  Controllers raw{}, seen{};
  s64 now = 1'000 * MS;
  const auto run = [&](int ms) {
    for (const s64 end = now + ms * MS; now < end; now += 5 * MS)
    {
      seen = raw;
      shortcuts.Filter(&seen, now);
    }
  };
  const auto took = [] {
    const FlatShortcuts::Pressed p = FlatShortcuts::Take();
    return (p.quick_save ? 1 : 0) | (p.quick_load ? 2 : 0) | (p.fast_forward ? 4 : 0) |
           (p.stop ? 8 : 0);
  };
  FlatShortcuts::Take();

  // Without a game nothing is read and nothing is taken away.
  FlatShortcuts::SetGameRunning(false);
  raw[0].view_button = true;
  run(50);
  raw[1].bumper_button = true;
  run(50);
  EXPECT_TRUE(seen[0].view_button);
  EXPECT_TRUE(seen[1].bumper_button);
  raw = {};
  run(50);
  EXPECT_EQ(took(), 0);

  FlatShortcuts::SetGameRunning(true);
  run(50);
  raw[0].view_button = true;
  run(50);
  raw[1].bumper_button = true;
  run(100);
  EXPECT_FALSE(seen[0].view_button);
  EXPECT_FALSE(seen[1].bumper_button);
  EXPECT_EQ(took(), 0);
  raw[1].bumper_button = false;
  run(50);
  EXPECT_EQ(took(), 1);
  // Held for long with a shortcut, View does not stop the game.
  raw[0].bumper_button = true;
  run(600);
  EXPECT_EQ(took(), 2);
  raw[0].bumper_button = false;
  raw[1].trigger_value = 1.0f;
  run(100);
  EXPECT_EQ(seen[1].trigger_value, 0.0f);
  raw[1].trigger_value = 0.0f;
  run(2000);
  EXPECT_EQ(took(), 4);
  raw = {};
  run(50);
  EXPECT_FALSE(seen[0].view_button);

  // A tap is the game's; a hold stops it.
  raw[0].view_button = true;
  run(100);
  raw[0].view_button = false;
  run(20);
  EXPECT_TRUE(seen[0].view_button);
  run(200);
  EXPECT_EQ(took(), 0);
  raw[0].view_button = true;
  run(1600);
  EXPECT_EQ(took(), 8);
  raw = {};
  run(50);

  // Menu and the right stick's click are the game's as they are.
  raw[1].menu_button = raw[1].thumbstick_button = true;
  for (int i = 0; i < 40; ++i)
  {
    run(100);
    EXPECT_TRUE(seen[1].menu_button);
    EXPECT_TRUE(seen[1].thumbstick_button);
  }
  EXPECT_EQ(took(), 0);
  FlatShortcuts::SetGameRunning(false);
}

TEST(VRFrameUI, HeldMenuFollowsTheHandAndFacesTheHead)
{
  using namespace FrameXr::Input;
  const Vec3f head{0.0f, 1.6f, 0.0f};
  // Grabbed 1 m ahead of a hand at the head's height.
  Posef aim;
  aim.position = {0.2f, 1.6f, 0.0f};
  const Vec3f menu{0.2f, 1.6f, -1.0f};
  const Vec3f local = Transform(Inverse(aim), menu);

  // The hand moves half a metre to the left: so does the menu.
  aim.position = {-0.3f, 1.6f, 0.0f};
  Posef held = GrabRules::HeldMenuPose(aim, local, head);
  EXPECT_NEAR(held.position.x, -0.3f, 1e-4f);
  EXPECT_NEAR(held.position.z, -1.0f, 1e-4f);
  // Its front (+Z) faces the head.
  const Vec3f front = Rotate(held.orientation, {0.0f, 0.0f, 1.0f});
  const Vec3f to_head = Normalized(head - held.position);
  EXPECT_GT(Dot(front, to_head), 0.999f);

  // Not nearer than 0.6 m, nor farther than 3 m.
  aim.position = {0.0f, 1.6f, 0.9f};
  held = GrabRules::HeldMenuPose(aim, local, head);
  EXPECT_NEAR(Length(held.position - head), GrabRules::MENU_NEAREST, 1e-4f);
  aim.position = {0.0f, 1.6f, -4.0f};
  held = GrabRules::HeldMenuPose(aim, local, head);
  EXPECT_NEAR(Length(held.position - head), GrabRules::MENU_FARTHEST, 1e-4f);
}

TEST(VRFrameUI, MenuOpensBeforeTheScreen)
{
  using namespace VR::UI::GrabRules;
  EXPECT_FLOAT_EQ(MenuOpenDistance(std::nullopt), 1.2f);
  EXPECT_FLOAT_EQ(MenuOpenDistance(3.0f), 1.2f);
  EXPECT_FLOAT_EQ(MenuOpenDistance(1.2f), 1.0f);
  EXPECT_FLOAT_EQ(MenuOpenDistance(0.5f), 0.6f);
}

TEST(VRFrameUI, MoveScreensStickIsADpad)
{
  using GrabRules::DpadOfStick;
  EXPECT_FALSE(DpadOfStick(0.3f, -0.4f).down);
  EXPECT_TRUE(DpadOfStick(0.2f, 0.9f).up);
  EXPECT_TRUE(DpadOfStick(0.1f, -0.7f).down);
  EXPECT_TRUE(DpadOfStick(-0.8f, 0.6f).left);
  EXPECT_FALSE(DpadOfStick(-0.8f, 0.6f).up);
  EXPECT_TRUE(DpadOfStick(0.9f, -0.2f).right);
}

TEST(VRFrameUI, WorldScaleWithTheStick)
{
  using GrabRules::WorldScaleAfterStick;
  constexpr float MIN = Config::GFX_VR_UNITS_PER_METER_MIN;
  constexpr float MAX = Config::GFX_VR_UNITS_PER_METER_MAX;
  // A little push does nothing.
  EXPECT_EQ(WorldScaleAfterStick(25.0f, 0.4f, 0.1f, MIN, MAX), 25.0f);
  // Up makes the world bigger: fewer units to a metre. Down the other way.
  EXPECT_LT(WorldScaleAfterStick(25.0f, 1.0f, 0.1f, MIN, MAX), 25.0f);
  EXPECT_GT(WorldScaleAfterStick(25.0f, -1.0f, 0.1f, MIN, MAX), 25.0f);
  // Up then down for as long comes back.
  const float up = WorldScaleAfterStick(25.0f, 1.0f, 0.05f, MIN, MAX);
  EXPECT_NEAR(WorldScaleAfterStick(up, -1.0f, 0.05f, MIN, MAX), 25.0f, 1e-3f);
  // A long frame counts as a tenth of a second; the ends hold.
  EXPECT_EQ(WorldScaleAfterStick(25.0f, 1.0f, 5.0f, MIN, MAX),
            WorldScaleAfterStick(25.0f, 1.0f, 0.1f, MIN, MAX));
  EXPECT_EQ(WorldScaleAfterStick(MIN, 1.0f, 0.1f, MIN, MAX), MIN);
  EXPECT_EQ(WorldScaleAfterStick(MAX, -1.0f, 0.1f, MIN, MAX), MAX);
}

TEST(VRFrameUI, ScreenSizeToast)
{
  EXPECT_EQ(GrabRules::ScreenSizePercent(ScreenPlacement{}.height, ScreenPlacement{}.height), 100);
  EXPECT_EQ(GrabRules::ScreenSizePercent(2.055f, 1.5f), 137);

  // A new value at most every 80 ms, and only a new one.
  GrabRules::ToastGate<int> gate;
  EXPECT_TRUE(gate.Due(100, 0));
  EXPECT_FALSE(gate.Due(100, 200 * MS));
  EXPECT_FALSE(gate.Due(101, 50 * MS));
  EXPECT_TRUE(gate.Due(101, 300 * MS));
  EXPECT_FALSE(gate.Due(102, 300 * MS + 79 * MS));
  EXPECT_TRUE(gate.Due(102, 300 * MS + 80 * MS));
  gate.Reset();
  EXPECT_TRUE(gate.Due(102, 0));
}

TEST(VRFrameUI, WorldScaleHandKeepsItsGripAndStick)
{
  PadFilter filter;
  Controllers raw{};
  raw[1].squeeze_button = true;
  raw[1].squeeze_value = 1.0f;
  raw[1].thumbstick_y = 0.9f;
  raw[0].thumbstick_y = 0.9f;
  raw[1].primary_button = true;
  Controllers seen = raw;
  filter.Update(&seen, 1'000 * MS, false, -1, -1, 1);
  EXPECT_FALSE(seen[1].squeeze_button);
  EXPECT_EQ(seen[1].thumbstick_y, 0.0f);
  // The rest is the game's.
  EXPECT_EQ(seen[0].thumbstick_y, 0.9f);
  EXPECT_TRUE(seen[1].primary_button);
}

TEST_F(VRFrameUISettings, AspectRatioShapesAreCustomStretch)
{
  constexpr auto ROW = static_cast<std::size_t>(SettingId::AspectRatio);
  const std::vector<SettingOption>& options = GetSettingRow(SettingId::AspectRatio).options;
  ASSERT_EQ(options.size(), 6u);
  EXPECT_EQ(options[0].label, "Automatic");
  EXPECT_EQ(options[1].label, "Standard (4:3)");
  EXPECT_EQ(options[2].label, "Widescreen (16:9)");
  EXPECT_EQ(options[3].label, "Ultrawide (21:9)");

  WriteSetting(SettingId::AspectRatio, options[3].value, GLOBAL, true);
  EXPECT_EQ(Config::Get(Config::GFX_ASPECT_RATIO), AspectMode::CustomStretch);
  EXPECT_EQ(Config::Get(Config::GFX_CUSTOM_ASPECT_RATIO_WIDTH), 21);
  EXPECT_EQ(Config::Get(Config::GFX_CUSTOM_ASPECT_RATIO_HEIGHT), 9);
  EXPECT_EQ(ReadSettings().global[ROW], options[3].value);

  WriteSetting(SettingId::AspectRatio, options[4].value, PER_GAME, true);
  EXPECT_EQ(Config::Get(Config::GFX_CUSTOM_ASPECT_RATIO_WIDTH), 16);
  EXPECT_EQ(Config::Get(Config::GFX_CUSTOM_ASPECT_RATIO_HEIGHT), 10);
  EXPECT_EQ(ReadSettings().game[ROW], options[4].value);
  EXPECT_EQ(ReadSettings().global[ROW], options[3].value);

  WriteSetting(SettingId::AspectRatio, options[2].value, PER_GAME, true);
  EXPECT_EQ(Config::Get(Config::GFX_ASPECT_RATIO), AspectMode::ForceWide);

  // A shape from Dolphin's own page that is not one of these.
  EXPECT_EQ(AspectRatioValue(AspectMode::CustomStretch, 5, 4),
            static_cast<float>(AspectMode::CustomStretch));
  EXPECT_FALSE(AspectRatioShape(static_cast<float>(AspectMode::ForceStandard)));
  EXPECT_EQ(AspectRatioShape(options[5].value), std::make_pair(3, 2));
}

TEST_F(VRFrameUISettings, BackgroundIsPassthroughOrChromaKey)
{
  constexpr auto ROW = static_cast<std::size_t>(SettingId::Background);
  // Unset, Passthrough says.
  Config::SetBaseOrCurrent(Config::GFX_VR_PASSTHROUGH, true);
  EXPECT_EQ(ReadSettings().global[ROW], 1.0f);
  Config::SetBaseOrCurrent(Config::GFX_VR_PASSTHROUGH, false);
  EXPECT_EQ(ReadSettings().global[ROW], 0.0f);

  WriteSetting(SettingId::Background, 2.0f, GLOBAL, true);
  EXPECT_EQ(Config::Get(Config::GFX_VR_BACKGROUND), 2);
  EXPECT_FALSE(Config::Get(Config::GFX_VR_PASSTHROUGH));
  EXPECT_EQ(ReadSettings().global[ROW], 2.0f);

  WriteSetting(SettingId::Background, 1.0f, GLOBAL, true);
  EXPECT_EQ(Config::Get(Config::GFX_VR_BACKGROUND), 1);
  EXPECT_TRUE(Config::Get(Config::GFX_VR_PASSTHROUGH));
  EXPECT_EQ(ReadSettings().global[ROW], 1.0f);

  WriteSetting(SettingId::Background, 0.0f, GLOBAL, true);
  EXPECT_EQ(Config::Get(Config::GFX_VR_BACKGROUND), 0);
  EXPECT_FALSE(Config::Get(Config::GFX_VR_PASSTHROUGH));
  // Passthrough decides: turned off where it cannot run, or the only key of an old game file.
  EXPECT_EQ(Config::VRBackgroundOf(-1, true), 1);
  EXPECT_EQ(Config::VRBackgroundOf(1, false), 0);
  EXPECT_EQ(Config::VRBackgroundOf(0, true), 1);
  EXPECT_EQ(Config::VRBackgroundOf(2, false), 2);
  EXPECT_EQ(Config::VRBackgroundOf(2, true), 1);

  // Key Colour waits for Chroma Key.
  SettingState state;
  state.values = ReadSettings();
  state.scope = SettingScope::Global;
  const SettingRow& color = GetSettingRow(SettingId::KeyColor);
  EXPECT_EQ(GetLock(color, state), Lock::NoChromaKey);
  state.Set(SettingId::Background, 2.0f);
  EXPECT_NE(GetLock(color, state), Lock::NoChromaKey);
}

TEST(VRFrameUI, SharpnessWaitsForSuperResolution)
{
  SettingState state;
  state.scope = SettingScope::Global;
  const SettingRow& sharpness = GetSettingRow(SettingId::SuperResolutionSharpness);
  state.Set(SettingId::SuperResolution, 0.0f);
  EXPECT_EQ(GetLock(sharpness, state), Lock::SuperResolutionOff);
  EXPECT_FALSE(ExplainLock(Lock::SuperResolutionOff, sharpness).empty());
  state.Set(SettingId::SuperResolution, 2.0f);
  EXPECT_EQ(GetLock(sharpness, state), Lock::None);
  // Off shows the row's tooltip, the others their own.
  const auto& choices = GetSettingRow(SettingId::SuperResolution).options;
  EXPECT_TRUE(choices[0].tooltip.empty());
  for (std::size_t i = 1; i < choices.size(); ++i)
    EXPECT_FALSE(choices[i].tooltip.empty()) << choices[i].label;
}

TEST(VRFrameUI, FrameGenerationWaitsForBlackFrameInsertion)
{
  SettingState state;
  state.scope = SettingScope::Global;
  const SettingRow& frame_gen = GetSettingRow(SettingId::FrameGen);
  const SettingRow& flow = GetSettingRow(SettingId::FrameGenFlow);
  EXPECT_EQ(GetLock(frame_gen, state), Lock::None);
  EXPECT_EQ(GetLock(flow, state), Lock::FrameGenOff);
  state.Set(SettingId::FrameGen, 1.0f);
  EXPECT_EQ(GetLock(flow, state), Lock::None);
  state.Set(SettingId::MotionClarity, 1.0f);
  EXPECT_EQ(GetLock(frame_gen, state), Lock::BlackFrameInsertionOn);
  EXPECT_FALSE(ExplainLock(Lock::BlackFrameInsertionOn, frame_gen).empty());
  state.immersive = true;
  EXPECT_EQ(GetLock(frame_gen, state), Lock::ScreenOnly);
  EXPECT_EQ(frame_gen.options.size(), 6u);
  EXPECT_TRUE(frame_gen.options[0].tooltip.empty());
  for (std::size_t i = 1; i < frame_gen.options.size(); ++i)
    EXPECT_FALSE(frame_gen.options[i].tooltip.empty()) << frame_gen.options[i].label;
  EXPECT_NE(frame_gen.tooltip.find("Lossless Scaling"), std::string::npos);
  EXPECT_NE(frame_gen.tooltip.find("LSFG"), std::string::npos);
}

TEST(VRFrameUI, ImportLosslessIsUnderFrameGeneration)
{
  MenuState state;
  state.tab = MenuTab::Settings;
  state.section = MenuSection::Graphics;
  // Under Super Resolution and Sharpness in Picture (as Azahar VR's): past the 3D rows, Picture's
  // header, Internal and Dynamic Resolution and Optimize.
  state.scroll[static_cast<std::size_t>(MenuSection::Graphics)] = 9 * 64.0f;
  const std::vector<MenuWidget> widgets = VrMenu::Layout(state);
  const auto import = std::ranges::find(widgets, MenuItem::ImportLossless, &MenuWidget::item);
  ASSERT_NE(import, widgets.end());
  EXPECT_FALSE(import->tooltip.empty());
  const auto row = std::ranges::find_if(widgets, [](const MenuWidget& w) {
    return w.item == MenuItem::Setting && w.index == static_cast<int>(SettingId::FrameGen);
  });
  ASSERT_NE(row, widgets.end());
  EXPECT_GT(import->rect.y0, row->rect.y0);

  // A standalone headset makes no frames: none of the three.
  state.settings.can_frame_gen = false;
  EXPECT_FALSE(IsRowShown(GetSettingRow(SettingId::FrameGen), state.settings));
  EXPECT_FALSE(IsRowShown(GetSettingRow(SettingId::FrameGenFlow), state.settings));
  const std::vector<MenuWidget> standalone = VrMenu::Layout(state);
  EXPECT_EQ(std::ranges::find(standalone, MenuItem::ImportLossless, &MenuWidget::item),
            standalone.end());
}

TEST(VRFrameUI, RowsOfOneSystemHideOnTheOthers)
{
  SettingState state;
  EXPECT_TRUE(IsRowShown(GetSettingRow(SettingId::PinEmulationThreads), state));
  EXPECT_TRUE(IsRowShown(GetSettingRow(SettingId::WindowScale), state));
  state.can_pin_threads = false;
  state.has_window_scale = false;
  EXPECT_FALSE(IsRowShown(GetSettingRow(SettingId::PinEmulationThreads), state));
  EXPECT_FALSE(IsRowShown(GetSettingRow(SettingId::WindowScale), state));
}
