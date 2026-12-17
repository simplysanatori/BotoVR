// Copyright 2026 AzaharFrame contributors
// Licensed under GPLv3 or any later version
// SPDX-License-Identifier: GPL-3.0-or-later

// Where things are on the VR home's panel (DolphinQt/VRMirror), as Azahar VR's frame_mirror.cpp
// has it. Pure arithmetic, no Qt. Rectangles are in Qt's global logical pixels (x, y, width,
// height), the canvas is the part of the desktop the panel shows: the main window, grown to hold a
// dialog over it that does not fit, with the title strip drawn above the dialog.
//
// Window Scale: Boto VR applies it as Qt's scale factor at start (DolphinQt/Main.cpp), so the
// window is already 1/scale of the screen in logical pixels and its text that much larger. Here it
// only makes the panel a little wider (PANEL_GROWTH), as Azahar VR's panel grows; the image keeps
// about BASE_PIXELS across, so the text stays sharp.

#pragma once

#include <algorithm>
#include <cmath>

namespace Common::VR::HomePanelLayout
{
struct Size
{
  int width = 0;
  int height = 0;
};

struct Rect
{
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;

  int Right() const { return x + width; }    // one past the last column
  int Bottom() const { return y + height; }  // one past the last row
  bool Empty() const { return width <= 0 || height <= 0; }
  bool Contains(int px, int py) const
  {
    return !Empty() && px >= x && px < Right() && py >= y && py < Bottom();
  }
  bool Contains(const Rect& r) const
  {
    return !Empty() && !r.Empty() && r.x >= x && r.y >= y && r.Right() <= Right() &&
           r.Bottom() <= Bottom();
  }
  bool Intersects(const Rect& r) const
  {
    return !Empty() && !r.Empty() && r.x < Right() && x < r.Right() && r.y < Bottom() &&
           y < r.Bottom();
  }
  bool operator==(const Rect&) const = default;
};

struct Point
{
  double x = 0.0;
  double y = 0.0;
};

// The image stays under the size SteamVR on the Frame shows unscaled.
constexpr int MAX_PIXELS = 3400;
// The title strip drawn above a dialog (there is no window manager's in the image).
constexpr int TITLE_HEIGHT = 28;
// The close button at the right end of that strip.
constexpr int CLOSE_WIDTH = 40;
// At most 30 captures a second.
constexpr int CAPTURE_MS = 33;
// Window Scale: the panel grows by this much of the scale's excess over 100 % (at 150 %: 30 %
// wider, at 200 %: 50 %). A dialog that does not fit the window grows it further, up to
// MAX_PANEL_SCALE times the placed width and not taller than MAX_PANEL_HEIGHT times it.
constexpr double PANEL_GROWTH = 0.6;
constexpr double MAX_PANEL_SCALE = 1.5;
constexpr double MAX_PANEL_HEIGHT = 1.1;
// The image is about this wide at 100 %, more with the square root of the panel's growth.
constexpr double BASE_PIXELS = 2904.0;
// In VR, Qt's start-drag distance grows to this share of the window's width, so a shaking beam
// does not start a drag.
constexpr double DRAG_FRACTION = 0.025;

// Window Scale as a factor (1 to 2) from Qt's scale factor; anything else is 1.
inline double WindowScale(double qt_scale_factor)
{
  if (!std::isfinite(qt_scale_factor))
    return 1.0;
  return std::clamp(qt_scale_factor, 1.0, 2.0);
}

// How much wider than its placed width the panel is for a Window Scale.
inline double Growth(double window_scale)
{
  return std::min(1.0 + PANEL_GROWTH * (std::max(1.0, window_scale) - 1.0), MAX_PANEL_SCALE);
}

// The panel's width over its placed width: the growth for the Window Scale, and more when the
// canvas is larger than the main window (a dialog that does not fit it), within the limits.
inline float PanelScale(Size canvas, Size window, double window_scale)
{
  if (canvas.width <= 0 || canvas.height <= 0)
    return 1.0f;
  const double extra = std::max({1.0, static_cast<double>(canvas.width) / std::max(1, window.width),
                                 static_cast<double>(canvas.height) / std::max(1, window.height)});
  double scale = std::min(Growth(window_scale) * extra, MAX_PANEL_SCALE);
  scale = std::min(scale, MAX_PANEL_HEIGHT * canvas.width / canvas.height);
  return static_cast<float>(std::max(scale, 1.0));
}

// Image pixels per logical pixel of the canvas. `forced` > 0 is used as is (within the limit).
inline double PixelScale(Size canvas, float panel_scale, double forced = 0.0)
{
  const int w = std::max(1, canvas.width);
  const int h = std::max(1, canvas.height);
  double s =
      forced > 0.0 ?
          forced :
          std::min<double>(MAX_PIXELS, BASE_PIXELS * std::sqrt(std::max(1.0f, panel_scale))) / w;
  s = std::min(s, static_cast<double>(MAX_PIXELS) / w);
  s = std::min(s, static_cast<double>(MAX_PIXELS) / h);
  return s;
}

// The image's size for a canvas at `pixel_scale`.
inline Size ImageSize(Size canvas, double pixel_scale)
{
  return {static_cast<int>(std::lround(canvas.width * pixel_scale)),
          static_cast<int>(std::lround(canvas.height * pixel_scale))};
}

// u, v (0..1 across the image, v down) as a global position.
inline Point ToGlobal(const Rect& canvas, float u, float v)
{
  return {canvas.x + static_cast<double>(u) * canvas.width,
          canvas.y + static_cast<double>(v) * canvas.height};
}

// A dialog with its title strip and border.
inline Rect WithTitle(const Rect& window)
{
  return {window.x - 1, window.y - TITLE_HEIGHT, window.width + 2,
          window.height + TITLE_HEIGHT + 1};
}

// The smallest rectangle holding both (an empty one adds nothing).
inline Rect Unite(const Rect& a, const Rect& b)
{
  if (a.Empty())
    return b;
  if (b.Empty())
    return a;
  const int x = std::min(a.x, b.x);
  const int y = std::min(a.y, b.y);
  return {x, y, std::max(a.Right(), b.Right()) - x, std::max(a.Bottom(), b.Bottom()) - y};
}

// Around the main window: top-level windows here belong on the panel.
inline Rect Near(const Rect& main)
{
  return {main.x - main.width, main.y - main.height, main.width * 3, main.height * 3};
}

// The title strip above a dialog.
inline Rect TitleStrip(const Rect& window)
{
  return {window.x - 1, window.y - TITLE_HEIGHT, window.width + 2, TITLE_HEIGHT};
}

// The close button at the right end of a title strip.
inline Rect CloseBox(const Rect& strip)
{
  if (strip.Empty())
    return {};
  return {strip.Right() - CLOSE_WIDTH, strip.y, CLOSE_WIDTH, strip.height};
}

// A popup (a menu, a combo box's list) reaching past the panel, moved onto it. Moved, not resized,
// as Qt keeps a menu on its screen: one too low opens upwards from where it would have opened (a
// context menu then ends at the beam, not under it), else it is moved up or left by what is past
// the edge.
inline Rect FitPopup(Rect popup, const Rect& area)
{
  if (area.Empty() || area.Contains(popup))
    return popup;
  if (popup.Bottom() > area.Bottom())
  {
    if (popup.y - popup.height >= area.y)
      popup.y -= popup.height;
    else
      popup.y = area.Bottom() - popup.height;
  }
  if (popup.Right() > area.Right())
    popup.x = area.Right() - popup.width;
  if (popup.y < area.y)
    popup.y = area.y;
  if (popup.x < area.x)
    popup.x = area.x;
  return popup;
}

// A dialog over the main window `area`: centred and, where its minimum size allows, no larger than
// the window (title strip included). A larger one grows the panel (PanelScale).
inline Rect FitDialog(const Rect& area, Size dialog, Size minimum)
{
  const int room_w = area.width - 16;
  const int room_h = area.height - TITLE_HEIGHT - 16;
  const int w = std::max(std::min(dialog.width, room_w), minimum.width);
  const int h = std::max(std::min(dialog.height, room_h), minimum.height);
  return {area.x + (area.width - w) / 2, area.y + (area.height - h + TITLE_HEIGHT) / 2, w, h};
}
}  // namespace Common::VR::HomePanelLayout
