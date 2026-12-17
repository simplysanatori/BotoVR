// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// SPDX-License-Identifier: GPL-3.0-or-later

#include <cmath>
#include <limits>

#include <gtest/gtest.h>

#include "Common/VR/HomePanelLayout.h"

using namespace Common::VR::HomePanelLayout;

TEST(HomePanelLayout, WindowScaleIsOneToTwo)
{
  EXPECT_DOUBLE_EQ(WindowScale(0.8), 1.0);
  EXPECT_DOUBLE_EQ(WindowScale(1.5), 1.5);
  EXPECT_DOUBLE_EQ(WindowScale(3.0), 2.0);
  EXPECT_DOUBLE_EQ(WindowScale(std::numeric_limits<double>::quiet_NaN()), 1.0);
}

TEST(HomePanelLayout, PanelGrowsWithWindowScale)
{
  EXPECT_DOUBLE_EQ(Growth(1.0), 1.0);
  EXPECT_DOUBLE_EQ(Growth(0.5), 1.0);
  EXPECT_NEAR(Growth(1.5), 1.3, 1e-9);
  EXPECT_NEAR(Growth(2.0), 1.5, 1e-9);  // 1.6, held at MAX_PANEL_SCALE
}

TEST(HomePanelLayout, PanelScale)
{
  // The Frame's 1280x800 screen at 150 %: the whole window, 30 % wider.
  EXPECT_NEAR(PanelScale({853, 533}, {853, 533}, 1.5), 1.3f, 1e-6);
  // A dialog that does not fit the window grows the panel with it.
  EXPECT_NEAR(PanelScale({1000, 600}, {800, 500}, 1.0), 1.25f, 1e-6);
  // At most MAX_PANEL_SCALE.
  EXPECT_NEAR(PanelScale({1600, 500}, {800, 500}, 1.5), 1.5f, 1e-6);
  // Not taller than MAX_PANEL_HEIGHT times the placed width, never below 1.
  EXPECT_NEAR(PanelScale({800, 900}, {800, 500}, 1.0), 1.0f, 1e-6);
  EXPECT_NEAR(PanelScale({0, 0}, {800, 500}, 1.0), 1.0f, 1e-6);
}

TEST(HomePanelLayout, PixelScaleKeepsTheImageUnderTheLimit)
{
  // About BASE_PIXELS across at 100 %.
  const double s = PixelScale({1056, 704}, 1.0f);
  EXPECT_NEAR(s, 2.75, 1e-9);
  EXPECT_EQ(ImageSize({1056, 704}, s).width, 2904);
  EXPECT_EQ(ImageSize({1056, 704}, s).height, 1936);
  // Grown panel: more pixels, up to MAX_PIXELS.
  const double grown = PixelScale({1056, 704}, 1.5f);
  EXPECT_EQ(ImageSize({1056, 704}, grown).width, MAX_PIXELS);
  // A tall canvas is held by its height.
  const double tall = PixelScale({500, 1500}, 1.0f);
  EXPECT_EQ(ImageSize({500, 1500}, tall).height, MAX_PIXELS);
  EXPECT_LE(ImageSize({500, 1500}, tall).width, MAX_PIXELS);
  // A forced scale is kept when it fits.
  EXPECT_DOUBLE_EQ(PixelScale({1056, 704}, 1.0f, 2.0), 2.0);
  EXPECT_DOUBLE_EQ(PixelScale({1056, 704}, 1.0f, 8.0), 3400.0 / 1056);
}

TEST(HomePanelLayout, UvToGlobal)
{
  const Rect canvas{100, 50, 800, 600};
  const Point p = ToGlobal(canvas, 0.5f, 0.25f);
  EXPECT_DOUBLE_EQ(p.x, 500.0);
  EXPECT_DOUBLE_EQ(p.y, 200.0);
  const Point corner = ToGlobal(canvas, 0.0f, 0.0f);
  EXPECT_DOUBLE_EQ(corner.x, 100.0);
  EXPECT_DOUBLE_EQ(corner.y, 50.0);
}

TEST(HomePanelLayout, CanvasHoldsADialogWithItsTitle)
{
  const Rect main{0, 0, 800, 600};
  const Rect dialog{200, 100, 300, 200};
  EXPECT_EQ(WithTitle(dialog), (Rect{199, 72, 302, 229}));
  // Inside the window: the canvas is the window.
  EXPECT_EQ(Unite(main, WithTitle(dialog)), main);
  // Larger than the window and above it: the canvas grows.
  const Rect big{-50, 10, 900, 700};
  EXPECT_EQ(Unite(main, WithTitle(big)), (Rect{-51, -18, 902, 729}));
  EXPECT_EQ(Unite(Rect{}, main), main);
  EXPECT_TRUE(Near(main).Contains(Rect{-700, -500, 100, 100}));
  EXPECT_FALSE(Near(main).Intersects(Rect{1700, 0, 100, 100}));
}

TEST(HomePanelLayout, TitleStripAndCloseButton)
{
  const Rect strip = TitleStrip({200, 100, 300, 200});
  EXPECT_EQ(strip, (Rect{199, 72, 302, TITLE_HEIGHT}));
  const Rect close = CloseBox(strip);
  EXPECT_EQ(close, (Rect{461, 72, CLOSE_WIDTH, TITLE_HEIGHT}));
  EXPECT_TRUE(strip.Contains(close));
  EXPECT_TRUE(close.Contains(500, 99));
  EXPECT_FALSE(close.Contains(501, 99));
  EXPECT_TRUE(CloseBox(Rect{}).Empty());
}

TEST(HomePanelLayout, PopupMovedOntoThePanel)
{
  const Rect area{0, 0, 800, 600};
  // Inside: as it is.
  EXPECT_EQ(FitPopup({100, 100, 200, 300}, area), (Rect{100, 100, 200, 300}));
  // Too low with room above: opens upwards; too far right: moved left.
  EXPECT_EQ(FitPopup({700, 550, 200, 300}, area), (Rect{600, 250, 200, 300}));
  // Too low without room above: moved up to the bottom edge.
  EXPECT_EQ(FitPopup({10, 100, 100, 550}, area), (Rect{10, 50, 100, 550}));
  // Left of and above the panel.
  EXPECT_EQ(FitPopup({-20, -10, 100, 100}, area), (Rect{0, 0, 100, 100}));
}

TEST(HomePanelLayout, DialogCentredOverTheWindow)
{
  const Rect area{0, 0, 800, 600};
  // Larger than the room: held to it, centred under its title strip.
  EXPECT_EQ(FitDialog(area, {1000, 900}, {0, 0}), (Rect{8, 36, 784, 556}));
  // Small: kept, centred.
  EXPECT_EQ(FitDialog(area, {400, 200}, {0, 0}), (Rect{200, 214, 400, 200}));
  // A minimum larger than the window wins (the panel grows for it).
  EXPECT_EQ(FitDialog(area, {400, 200}, {900, 100}), (Rect{-50, 214, 900, 200}));
}
