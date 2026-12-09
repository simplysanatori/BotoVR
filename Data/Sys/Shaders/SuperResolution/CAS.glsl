// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Super Resolution: AMD CAS, from Azahar VR (video_core/renderer_vulkan/vk_post_process.cpp):
// AMD FidelityFX Contrast Adaptive Sharpening (CAS, MIT License: Copyright (c) 2020 Advanced Micro
// Devices, Inc. All rights reserved). 9-tap soft-min/soft-max local
// contrast adaptive sharpening, drawn at the output's size (spatial upscaling). Boto VR draws the VR
// picture with it when Super Resolution is AMD CAS (VideoConfig.cpp); Sharpness comes from that
// setting. Not listed with the post-processing shaders: it is in its own folder.

/*
[configuration]

[OptionRangeFloat]
GUIName = Sharpness
OptionName = SHARPNESS
MinValue = 0
MaxValue = 1
StepAmount = 0.05
DefaultValue = 0.5

[/configuration]
*/

float3 Tap(float2 uv, float2 lo, float2 hi)
{
  return SampleLocation(clamp(uv, lo, hi)).rgb;
}

void main()
{
  float2 inv = GetInvResolution();
  // The source's part (one eye of a side-by-side picture, too), half a texel in.
  float2 lo = src_rect.xy + 0.5 * inv;
  float2 hi = src_rect.xy + src_rect.zw - 0.5 * inv;
  float2 uv = GetCoordinates();

  float4 center = SampleLocation(clamp(uv, lo, hi));
  float3 c = center.rgb;
  float3 n = Tap(uv + float2(0.0, -inv.y), lo, hi);
  float3 s = Tap(uv + float2(0.0, inv.y), lo, hi);
  float3 w = Tap(uv + float2(-inv.x, 0.0), lo, hi);
  float3 e = Tap(uv + float2(inv.x, 0.0), lo, hi);
  float3 nw = Tap(uv + float2(-inv.x, -inv.y), lo, hi);
  float3 ne = Tap(uv + float2(inv.x, -inv.y), lo, hi);
  float3 sw = Tap(uv + float2(-inv.x, inv.y), lo, hi);
  float3 se = Tap(uv + float2(inv.x, inv.y), lo, hi);

  float3 mn = min(min(min(n, s), min(e, w)), c);
  float3 mn2 = min(mn, min(min(nw, ne), min(sw, se)));
  mn += mn2;

  float3 mx = max(max(max(n, s), max(e, w)), c);
  float3 mx2 = max(mx, max(max(nw, ne), max(sw, se)));
  mx += mx2;

  float3 rcp_mx = 1.0 / max(mx, float3(1e-5, 1e-5, 1e-5));
  float3 amp = sqrt(clamp(min(mn, 2.0 - mx) * rcp_mx, 0.0, 1.0));
  float peak = -1.0 / mix(8.0, 5.0, clamp(GetOption(SHARPNESS), 0.0, 1.0));
  float3 w_rgb = amp * peak;
  float3 rcp_w = 1.0 / (1.0 + 4.0 * w_rgb);
  float3 out_rgb = clamp((c + w_rgb * (n + s + e + w)) * rcp_w, 0.0, 1.0);
  SetOutput(float4(out_rgb, center.a));
}
