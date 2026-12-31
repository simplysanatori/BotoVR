/* Copyright 2026 Boto VR
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * For the test driver: a Vulkan device with no window, in place of Boto VR's, that keeps pictures. */

#pragma once

#include <memory>
#include <string>

#include "boto_wiiu.h"

class TestVulkan
{
public:
  /* Null, with a line on stderr, when there is no GPU. */
  static std::unique_ptr<TestVulkan> Create();
  virtual ~TestVulkan() = default;

  virtual const BotoWiiUVulkan* Vulkan() const = 0;
  virtual const BotoWiiUVideo* Video() const = 0;
  /* Before a game. */
  virtual void Start(const BotoWiiU3D& stereo) = 0;
  /* The next picture of each screen is written to PATH_tv.png and PATH_gamepad.png, the right eye's, where it has
   * one of its own, to PATH_tv_right.png and PATH_gamepad_right.png. */
  virtual void Keep(const std::string& path) = 0;
  /* From now on every picture of the TV is put into one sheet, small, which is written when this is
   * called again: with another path, or an empty one. */
  virtual void Film(const std::string& path) = 0;
  virtual int Pictures(int screen) const = 0;
};

/* A square RGBA one, as PNG. */
bool WritePicture(const std::string& path, int side, const uint8_t* rgba);
