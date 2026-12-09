// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// CRT: scanlines and a light shadow mask, in one pass and a single sample. The lines and the mask
// follow the game's picture, not the pixels of the screen, and both are soft, so they stay steady
// when the picture is scaled (in a headset it always is). Bright parts fill more of each line,
// as on a TV. No curvature.

/*
[configuration]

[OptionRangeFloat]
GUIName = Lines
OptionName = LINES
MinValue = 120.0
MaxValue = 480.0
StepAmount = 8.0
DefaultValue = 240.0

[OptionRangeFloat]
GUIName = Scanline Strength
OptionName = SCANLINE_STRENGTH
MinValue = 0.0
MaxValue = 1.0
StepAmount = 0.05
DefaultValue = 0.5

[OptionRangeFloat]
GUIName = Mask Strength
OptionName = MASK_STRENGTH
MinValue = 0.0
MaxValue = 0.5
StepAmount = 0.05
DefaultValue = 0.15

[/configuration]
*/

void main()
{
  float4 color = Sample();

  // Where this is in the game's picture, 0 to 1.
  float2 at = (GetCoordinates() - src_rect.xy) / src_rect.zw;
  float lines = GetOption(LINES);

  // Scanlines: 1 in the middle of a line, 0 between two, darker for dark colours.
  float across = cos(6.2831853 * (fract(at.y * lines) - 0.5)) * 0.5 + 0.5;
  float luma = dot(color.rgb, float3(0.299, 0.587, 0.114));
  float dark = GetOption(SCANLINE_STRENGTH) * (1.0 - 0.6 * luma);
  float scanline = 1.0 - dark * (1.0 - across);

  // Shadow mask: red, green and blue stripes, a set for each pixel of a picture `lines` high.
  float columns = lines * (src_rect.z * GetResolution().x) / (src_rect.w * GetResolution().y);
  float phase = 6.2831853 * at.x * columns;
  float3 stripes = cos(phase - float3(0.0, 2.0943951, 4.1887902)) * 0.5 + 0.5;
  float3 mask = 1.0 - GetOption(MASK_STRENGTH) * (1.0 - stripes);

  // Back to the brightness the picture had, on average.
  float lost = (1.0 - 0.5 * dark) * (1.0 - 0.5 * GetOption(MASK_STRENGTH));
  SetOutput(float4(clamp(color.rgb * scanline * mask / lost, 0.0, 1.0), color.a));
}
