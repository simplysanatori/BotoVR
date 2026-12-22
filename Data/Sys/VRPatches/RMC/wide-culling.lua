-- Mario Kart Wii (PAL and NTSC-U): the race is drawn all around you, not only in front of the
-- game's camera.
--
-- The game skips the course pieces and the objects outside its camera's view. In VR you see more
-- than that camera and you look around with your head: pieces of the course are missing at the
-- edges and behind you. Two places change, during a one-player race in Immersive only:
-- - nw4r::math::FRUSTUM::IntersectAABB_Ex (r3 the frustum: its bounds at + 0x78, its planes at
--   + 0x90; r4 the box, min then max; returns 0 outside, 1 inside, 2 across): a box it rejects
--   counts as "across" when it is no farther from the camera than the frustum reaches.
-- - ClipInfoMgr::Update: the two spots that skip an object for being outside the camera's planes.
--   Its distance and area checks stay, so nothing is drawn farther than the game would.
--
-- The rules are KartFrame's (runtime/src/vr/mkw_vr_culling.cpp), as a patch for the disc's code.
--
-- SPDX-License-Identifier: GPL-3.0-or-later

patch = {
  title = "Wide culling",
  author = "simplysanatori",
  version = "1.0",
  description = "Draws the course and its objects all around you during a race, instead of only "
    .. "what the game's camera sees. More work for the GPU. For Mario Kart Wii PAL and NTSC-U.",
  games = {"RMCP01", "RMCE01"},
  scratch = 0x10,
}

local REGIONS = {
  RMCP01 = {race_config = 0x809BD728, race_manager = 0x809BD730, camera = 0x802BBAB4,
            box = 0x80086610, clip = {0x80787A14, 0x80787A74}},
  RMCE01 = {race_config = 0x809B8F68, race_manager = 0x809B8F70, camera = 0x802B7734,
            box = 0x80086570, clip = {0x807835E4, 0x80783644}},
}

local CAMERA = mem.scratch   -- the game camera's position (3 floats), then the reach's margin

local REJECT = 0x60000001 -- ori r0, r0, 1: the object is out of view
local KEEP = 0x60000000   -- nop

-- The start of the box test, which the patch's own takes the place of (the same on both discs).
local BOX_TEST = {
  0xC0240000, 0xC0030084, 0x9421FFE0, 0xFC010040, 0x41810054, 0xC0230078,
  0xC004000C, 0xFC010040, 0x41810044, 0xC0240004, 0xC0030088, 0xFC010040,
  0x41810034, 0xC023007C, 0xC0040010, 0xFC010040, 0x41810024, 0xC0240008,
  0xC003008C, 0xFC010040, 0x41810014, 0xC0230080, 0xC0040014, 0xFC010040,
  0x4081000C, 0x38000000, 0x48000008, 0x38000001, 0x2C000000, 0x4082000C,
  0x38600000, 0x48000128, 0x38000006, 0x7C671B78, 0x39030090, 0x38A10014}

local region
local wide_test

-- The box test while racing, in the game's registers: 2 ("across") for a box no farther from the
-- camera than the frustum reaches, else 0. What the game's test keeps is always in reach.
local function wide_words()
  local hi = (CAMERA >> 16) & 0xFFFF
  if hi >= 0x8000 then hi = hi - 0x10000 end
  local text = string.format("lis r12, %d\nori r12, r12, 0x%X\n", hi, (CAMERA - 4) & 0xFFFF) ..
    "li r0, 3\nmtctr r0\nlfs f0, 4(r12)\nfsubs f0, f0, f0\nfmr f12, f0\nfmr f13, f0\n" ..
    "axis:\nlfsu f1, 4(r12)\n" ..
    -- f12: how far the frustum's bounds reach from the camera, squared.
    "lfs f2, 0x78(r3)\nlfs f3, 0x84(r3)\nfsubs f2, f2, f1\nfsubs f3, f3, f1\n" ..
    "fabs f2, f2\nfabs f3, f3\nfsubs f4, f2, f3\nfsel f2, f4, f2, f3\nfmadds f12, f2, f2, f12\n" ..
    -- f13: how far the box is from the camera, squared.
    "lfs f2, 0(r4)\nlfs f3, 12(r4)\nfsubs f2, f2, f1\nfsubs f3, f1, f3\nfsubs f4, f2, f3\n" ..
    "fsel f2, f4, f2, f3\nfsel f2, f2, f2, f0\nfmadds f13, f2, f2, f13\n" ..
    "addi r3, r3, 4\naddi r4, r4, 4\nbdnz axis\n" ..
    "lfs f1, 4(r12)\nfmuls f12, f12, f1\nfcmpo cr0, f13, f12\n" ..
    "li r3, 0\nbgtlr\nli r3, 2\nblr\n"
  local words, err = asm.assemble(text, region.box)
  if not words then error("assembling the box test: " .. err) end
  assert(#words <= #BOX_TEST, "the box test does not fit")
  return words
end

local function holds(address, words)
  for i, word in ipairs(words) do
    if mem.u32(address + (i - 1) * 4) ~= word then return false end
  end
  return true
end

-- The box test, the game's or the patch's; false when neither is there.
local function set_box(wide)
  if not holds(region.box, BOX_TEST) and not holds(region.box, wide_test) then return false end
  mem.ensure_code(region.box, BOX_TEST)
  if wide then mem.ensure_code(region.box, wide_test) end
  return true
end

-- The objects' code is in the race module, which comes and goes: "lbz r0, 0x20(r3)", the word,
-- "stb r0, 0x20(r3)".
local function clip_present()
  for _, at in ipairs(region.clip) do
    local word = mem.u32(at)
    if mem.u32(at - 4) ~= 0x88030020 or mem.u32(at + 4) ~= 0x98030020 or
        (word ~= REJECT and word ~= KEEP) then
      return false
    end
  end
  return true
end

-- The objects' planes, on or off.
local function set_clip(wide)
  if not clip_present() then return false end
  for _, at in ipairs(region.clip) do
    mem.ensure_code(at, wide and KEEP or REJECT)
  end
  return true
end

local armed = false
local waiting_logged = false
local function disarm()
  set_box(false)
  set_clip(false)
  armed = false
end

-- A race with one screen, seen in the headset.
local function racing()
  if not vr.raw_pose("head", "view") then return false end
  local config = mem.ptr(region.race_config)
  return config ~= nil and mem.ptr(region.race_manager) ~= nil and mem.u8(config + 0x26) == 1
end

-- The game camera's position, from its world to view matrix.
local function write_camera()
  local m = region.camera + (mem.u16(region.camera + 2) or 0) + 0x34
  if not mem.valid(m, 48) then return false end
  local a, b, c, tx, d, e, f, ty, g, h, i, tz = mem.f32s(m, 12)
  local x = -(a * tx + d * ty + g * tz)
  local y = -(b * tx + e * ty + h * tz)
  local z = -(c * tx + f * ty + i * tz)
  if x ~= x or y ~= y or z ~= z or math.abs(x) + math.abs(y) + math.abs(z) > 1e7 then
    return false
  end
  mem.write_f32s(CAMERA, x, y, z, 1.05 * 1.05)
  return true
end

function on_load()
  region = REGIONS[game.id()]
  if not region then
    warn("no addresses for", game.id())
    return
  end
  wide_test = wide_words()
  disarm()
end

function on_state_loaded()
  if region then disarm() end
end

function on_frame()
  if not region then return end
  if not racing() or not write_camera() then
    if armed then disarm() end
    return
  end
  -- The race module can be loaded again between two races.
  if armed and game.field() % 60 ~= 0 then return end
  if not clip_present() or not set_box(true) then
    if not waiting_logged then warn("the game's code is not the one expected") end
    waiting_logged = true
    return
  end
  set_clip(true)
  if not armed then log("drawing all around") end
  armed = true
end

function on_unload()
  if region then disarm() end
end
