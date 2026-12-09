// Copyright 2026 AzaharVR contributors
// Licensed under GPLv3 or any later version
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Super Resolution: SGSR 1, from Azahar VR (video_core/renderer_vulkan/vk_post_process.cpp):
// Qualcomm Snapdragon Game Super Resolution 1.0 (SGSR 1, BSD-3-Clause: Copyright (c) 2023, Qualcomm
// Innovation Center, Inc. All rights reserved). Single-pass edge-directed
// Lanczos-2 spatial upscaling with anti-ringing and adaptive sharpening. Boto VR draws the VR picture
// with it when Super Resolution is SGSR 1 (VideoConfig.cpp); Sharpness comes from that setting. Not
// listed with the post-processing shaders: it is in its own folder.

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

float SgsrLuma(float3 c)
{
  return dot(c, float3(0.299, 0.587, 0.114));
}

float FastLanczos2(float x)
{
  float wa = x - 4.0;
  float wb = x * wa - wa;
  wa *= wa;
  return wb * wa;
}

void main()
{
  float2 src = max(GetResolution(), float2(1.0, 1.0));
  float2 inv = GetInvResolution();
  // The source's part (one eye of a side-by-side picture, too), half a texel in.
  float2 lo = src_rect.xy + 0.5 * inv;
  float2 hi = src_rect.xy + src_rect.zw - 0.5 * inv;
  float2 uv = GetCoordinates();

  float2 grid = uv * src - 0.5;
  float2 base_px = floor(grid);
  float2 f = clamp(grid - base_px, 0.0, 1.0);
  float2 uv00 = (base_px + 0.5) * inv;

  float4 s00 = SampleLocation(clamp(uv00, lo, hi));
  float4 s10 = SampleLocation(clamp(uv00 + float2(inv.x, 0.0), lo, hi));
  float4 s01 = SampleLocation(clamp(uv00 + float2(0.0, inv.y), lo, hi));
  float4 s11 = SampleLocation(clamp(uv00 + inv, lo, hi));

  // Outer cross neighbours for the edge direction and sharpening
  float3 s_n = SampleLocation(clamp(uv + float2(0.0, -inv.y), lo, hi)).rgb;
  float3 s_s = SampleLocation(clamp(uv + float2(0.0, inv.y), lo, hi)).rgb;
  float3 s_w = SampleLocation(clamp(uv + float2(-inv.x, 0.0), lo, hi)).rgb;
  float3 s_e = SampleLocation(clamp(uv + float2(inv.x, 0.0), lo, hi)).rgb;

  float l00 = SgsrLuma(s00.rgb);
  float l10 = SgsrLuma(s10.rgb);
  float l01 = SgsrLuma(s01.rgb);
  float l11 = SgsrLuma(s11.rgb);

  // Local gradient direction (across the edge)
  float gx = (l10 - l00) + (l11 - l01);
  float gy = (l01 - l00) + (l11 - l10);
  float grad_len = length(float2(gx, gy));
  float edge_factor = smoothstep(0.02, 0.16, grad_len);
  float2 dir = grad_len > 1e-4 ? float2(gx, gy) / grad_len : float2(0.0, 0.0);

  float2 d00 = float2(0.0, 0.0) - f;
  float2 d10 = float2(1.0, 0.0) - f;
  float2 d01 = float2(0.0, 1.0) - f;
  float2 d11 = float2(1.0, 1.0) - f;

  float aniso = mix(1.0, 1.32, edge_factor);
  float2 tang = float2(-dir.y, dir.x);
  float2 p00 = float2(dot(d00, dir) * aniso, dot(d00, tang));
  float2 p10 = float2(dot(d10, dir) * aniso, dot(d10, tang));
  float2 p01 = float2(dot(d01, dir) * aniso, dot(d01, tang));
  float2 p11 = float2(dot(d11, dir) * aniso, dot(d11, tang));

  float w00 = max(FastLanczos2(clamp(dot(p00, p00) * 0.5, 0.0, 0.99)), 1e-4);
  float w10 = max(FastLanczos2(clamp(dot(p10, p10) * 0.5, 0.0, 0.99)), 1e-4);
  float w01 = max(FastLanczos2(clamp(dot(p01, p01) * 0.5, 0.0, 0.99)), 1e-4);
  float w11 = max(FastLanczos2(clamp(dot(p11, p11) * 0.5, 0.0, 0.99)), 1e-4);
  float wsum = w00 + w10 + w01 + w11;

  float out_a = mix(mix(s00.a, s10.a, f.x), mix(s01.a, s11.a, f.x), f.y);
  float3 recon = (s00.rgb * w00 + s10.rgb * w10 + s01.rgb * w01 + s11.rgb * w11) / wsum;

  // Anti-ringing clamp to the 2x2 neighbourhood
  float3 mn_q = min(min(s00.rgb, s10.rgb), min(s01.rgb, s11.rgb));
  float3 mx_q = max(max(s00.rgb, s10.rgb), max(s01.rgb, s11.rgb));
  recon = clamp(recon, mn_q, mx_q);

  // Contrast-adaptive sharpening, weaker in dark and bright parts
  float sharp = clamp(GetOption(SHARPNESS), 0.0, 1.0);
  float3 avg_cross = 0.25 * (s_n + s_s + s_w + s_e);
  float3 detail = recon - avg_cross;
  float3 mn_all = min(mn_q, min(min(s_n, s_s), min(s_w, s_e)));
  float3 mx_all = max(mx_q, max(max(s_n, s_s), max(s_w, s_e)));
  float3 amp = sqrt(clamp(min(mn_all, 1.0 - mx_all) / max(mx_all, float3(1e-4, 1e-4, 1e-4)),
                          0.0, 1.0));
  float gain = sharp * mix(0.25, 0.55, edge_factor);
  float3 out_rgb = clamp(recon + detail * amp * gain, mn_all, mx_all);
  SetOutput(float4(out_rgb, out_a));
}
