/* Copyright 2026 Boto VR
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * For the test driver: a Vulkan device with no window, in place of Boto VR's, that keeps pictures. */

#pragma once

#include <memory>
#include <string>

#include "boto_n64.h"

class TestVulkan
{
public:
  /* Null, with a line on stderr, when there is no GPU. */
  static std::unique_ptr<TestVulkan> Create(bool stereo);
  virtual ~TestVulkan() = default;

  virtual const BotoN64Vulkan* Vulkan() const = 0;
  virtual const BotoN64Video* Video() const = 0;
  /* Before a game: forgets the last one's images. */
  virtual void Start() = 0;
  /* The next picture is written to PATH_0.png, and in stereo PATH_1.png and PATH_hud.png too. */
  virtual void Keep(const std::string& path) = 0;
  virtual int Pictures() const = 0;
};
