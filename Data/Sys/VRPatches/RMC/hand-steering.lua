-- Mario Kart Wii (PAL and NTSC-U): steer by holding the wheel or the handlebar, throw items by
-- swinging your arm.
--
-- In the first-person cockpit (first-person.lua, Camera Anchor on):
-- - Squeeze a grip near the wheel to take it, with one hand or both, and turn it. It plays the
--   left stick's left and right; the stick's up and down still aim items. Let go and the stick
--   steers again.
-- - A quick swing of the left hand forward or back, off the wheel, throws the item that way.
-- Both play on the Nunchuk's stick and Z and on the GameCube controller's stick and L: the game
-- reads the one the race was started with.
--
-- The wheel is where a seated player reaches for it: 30 cm under your eyes, 42 cm ahead.
--
-- Ported from KartFrame: the wheel is heurazy's (mario-kart-wii-VR-port, steering_wheel.h), the
-- throw is iChris4's (Wiicompiled VR, openxr_item_throw.h).
--
-- SPDX-License-Identifier: GPL-3.0-or-later

patch = {
  title = "Hand steering",
  author = "heurazy, iChris4, simplysanatori",
  version = "1.0",
  description = "In the first-person cockpit, hold the wheel or the handlebar with the grips to "
    .. "steer, and swing your left hand forward or back to throw an item. Needs First-person "
    .. "cockpit. For Mario Kart Wii PAL and NTSC-U.",
  games = {"RMCP01", "RMCE01"},
  settings = {
    {name = "steer", label = "Hand steering", type = "bool", default = true,
     description = "Squeeze a grip near the wheel to hold it."},
    {name = "kart", label = "Full turn, kart", unit = "deg", default = 90, min = 30, max = 180,
     step = 5, description = "How far the wheel turns for the sharpest turn."},
    {name = "bike", label = "Full turn, bike", unit = "deg", default = 45, min = 20, max = 90,
     step = 5, description = "How far the handlebar turns for the sharpest turn."},
    {name = "throw", label = "Swing to throw", type = "bool", default = true,
     description = "Swing your left hand forward or back to throw an item."},
  },
}

local REGIONS = {
  RMCP01 = {race_config = 0x809BD728, race_manager = 0x809BD730, karts = 0x809C18F8},
  RMCE01 = {race_config = 0x809B8F68, race_manager = 0x809B8F70, karts = 0x809BD110},
}

local TAU = 2 * math.pi
local HANDS = {"left", "right"}
local region

local function clamp(v, lo, hi) return math.max(lo, math.min(hi, v)) end
-- An angle in -pi..pi.
local function wrap(a) return a - TAU * math.floor(a / TAU + 0.5) end

-- q * v
local function rotate(x, y, z, w, vx, vy, vz)
  local tx, ty, tz = 2 * (y * vz - z * vy), 2 * (z * vx - x * vz), 2 * (x * vy - y * vx)
  return vx + w * tx + y * tz - z * ty, vy + w * ty + z * tx - x * tz, vz + w * tz + x * ty - y * tx
end

-- A hand's grip in the seat's frame (meters, +X right, +Y up, -Z ahead): the "rig" pose is the
-- aim's, the grip hangs from it the way it does in the headset's own space.
local function grip(hand)
  local ok, x, y, z, qx, qy, qz, qw = vr.raw_pose(hand, "rig")
  if not ok then return nil end
  local aim, ax, ay, az, aqx, aqy, aqz, aqw = vr.raw_pose(hand, "aim")
  local held, gx, gy, gz = vr.raw_pose(hand, "grip")
  if aim and held then
    local ox, oy, oz = rotate(-aqx, -aqy, -aqz, aqw, gx - ax, gy - ay, gz - az)
    ox, oy, oz = rotate(qx, qy, qz, qw, ox, oy, oz)
    x, y, z = x + ox, y + oy, z + oz
  end
  if x ~= x or y ~= y or z ~= z then return nil end
  return x, y, z
end

-- ---- The wheel ----

local RADIUS, HEIGHT, DEPTH = 0.18, -0.30, -0.42
local REACH, GRACE = 0.35, 0.2
local wheel

local function reset_wheel()
  wheel = {angle = 0, target = 0, pair = nil}
  for h = 1, 2 do wheel[h] = {held = false, down = false, hub = false, last = 0, lost = 0} end
end
reset_wheel()

local function holding() return wheel[1].held or wheel[2].held end

-- One field: hands[h] = {x, y, z} or nil, squeeze[h]. Returns the steering, -1 (left) to 1.
local function turn_wheel(hands, squeeze, active, dt, bike, degrees)
  local before = holding()
  local sum, weights = 0, 0
  for h = 1, 2 do
    local w, p = wheel[h], hands[h]
    local down = squeeze[h] > (w.down and 0.15 or 0.55)
    if not p then
      -- A hand the headset lost for a moment keeps the wheel.
      w.lost = w.lost + dt
      if down and active and w.held and w.lost < GRACE then
        w.hub = true
      else
        w.held, w.down = false, down
      end
    else
      w.lost = 0
      local x, y, z = p[1], p[2] - HEIGHT, p[3] - DEPTH
      local radial = math.sqrt(x * x + y * y)
      local angle = -math.atan(y, x)
      if not active or not down then
        w.held = false
      elseif not w.down then
        local near
        if bike then
          local gx, gy = RADIUS * math.cos(wheel.angle), -RADIUS * math.sin(wheel.angle)
          near = math.min(math.sqrt((x - gx) ^ 2 + (y - gy) ^ 2),
                          math.sqrt((x + gx) ^ 2 + (y + gy) ^ 2)) < 0.22
        else
          near = radial < math.max(RADIUS + 0.16, 0.32)
        end
        if near and math.abs(z) < REACH then
          w.held, w.last, w.hub = true, angle, false
        end
      end
      if w.held then
        -- The angle means nothing at the hub: keep the steering, take a new start on leaving it.
        if radial < (w.hub and 0.065 or 0.045) then
          w.hub = true
        else
          if not w.hub then
            local weight = clamp(radial / 0.18, 0.15, 1)
            sum, weights = sum + wrap(angle - w.last) * weight, weights + weight
          end
          w.last, w.hub = angle, false
        end
      end
      w.down = down
    end
  end
  -- Two hands: the line between them turns, wherever both arms go.
  local change = weights > 0 and sum / weights or 0
  local pair
  if wheel[1].held and wheel[2].held then
    change = 0
    if hands[1] and hands[2] then
      local sx, sy = hands[2][1] - hands[1][1], hands[2][2] - hands[1][2]
      if math.sqrt(sx * sx + sy * sy) > (wheel.pair and 0.10 or 0.14) then
        pair = -math.atan(sy, sx)
        if wheel.pair then change = wrap(pair - wheel.pair) end
      end
    end
  end
  wheel.pair = pair
  if math.abs(change) > 0.25 + 8 * dt then change = 0 end
  local held = holding()
  if held and not before then wheel.target = wheel.angle end
  wheel.target = held and wheel.target + change or 0
  local off = wheel.target - wheel.angle
  local response = held and clamp(18 + 80 * math.abs(off), 9, 90) or 12
  wheel.angle = wheel.angle + off * (1 - math.exp(-dt * response))
  if not active then
    reset_wheel()
    return 0
  end
  return clamp(wheel.angle / math.rad(degrees), -1, 1)
end

-- ---- The throw ----

local WINDOW, FORWARD, BACK = 0.12, 0.18, 0.15
local AIM, PRESS, RELEASE = 0.05, 0.10, 0.10
local swing, play

local function reset_throw()
  swing = {track = {}, time = 0, free = 1, cooldown = 0, going = 0}
  play = {way = 0, time = 0, ignore = false}
end
reset_throw()

-- One field: 1 a throw ahead, -1 behind, 0 none.
local function detect_throw(p, held, dt)
  local s = swing
  s.time = s.time + dt
  s.cooldown, s.free = math.max(s.cooldown - dt, 0), math.min(s.free + dt, 1)
  if held then s.free = 0 end
  local last = s.track[#s.track]
  if not p or held then
    if held or last and s.time - last[4] > 0.1 then s.track, s.going = {}, 0 end
    return 0
  end
  if last then
    local step = math.sqrt((p[1] - last[1]) ^ 2 + (p[2] - last[2]) ^ 2 + (p[3] - last[3]) ^ 2)
    if step / (s.time - last[4]) > 8 then s.track, s.going, last = {}, 0, nil end
  end
  s.track[#s.track + 1] = {p[1], p[2], p[3], s.time}
  while s.time - s.track[1][4] > WINDOW + 1e-4 do table.remove(s.track, 1) end
  if #s.track < 3 or not last then return 0 end
  local speed = (last[3] - p[3]) / (s.time - last[4])
  if s.going ~= 0 and speed * s.going < 0.5 then s.going = 0 end
  local first = s.track[1]
  local dx, dy, ahead = p[1] - first[1], p[2] - first[2], first[3] - p[3]
  local way = ahead >= FORWARD and 1 or ahead <= -BACK and -1 or 0
  if way == 0 or speed * way < 0.5 or
      math.abs(ahead) < 0.7 * math.sqrt(dx * dx + dy * dy + ahead * ahead) then
    return 0
  end
  local fires = s.free >= 0.25 and s.cooldown <= 0 and s.going ~= way
  s.going = way
  if not fires then return 0 end
  s.cooldown = 0.6
  return way
end

-- The throw being played: the stick's up and down (nil: the player's), the item button (nil: the
-- player's). The stick goes first and stays until the button is let go, so an item used on the
-- press and one thrown on the release both see the aim.
local function play_throw(item_down, dt)
  local y, item
  if play.ignore then
    -- The button that trailed the item: it must not use the next one.
    if item_down then item = false else play.ignore = false end
  end
  if play.way ~= 0 then
    y = play.way
    if play.time >= AIM + PRESS then
      play.ignore = play.ignore or item_down
      item = false
    elseif play.time >= AIM then
      item = true
    end
    play.time = play.time + dt
    if play.time >= AIM + PRESS + RELEASE then play.way = 0 end
  end
  return y, item
end

-- ---- The controllers ----

local stick_held, item_held = false, false

local function set_stick(x, y)
  if x then
    nunchuk.set_stick(1, "Stick", x, y)
    pad.set_stick(1, "Main Stick", x, y)
  elseif stick_held then
    nunchuk.release(1, "Stick")
    pad.release(1, "Main Stick")
  end
  stick_held = x ~= nil
end

local function set_item(down)
  if down ~= nil then
    nunchuk.set_value(1, "Z", down and 1 or 0)
    pad.set_value(1, "L", down and 1 or 0)
  elseif item_held then
    nunchuk.release(1, "Z")
    pad.release(1, "L")
  end
  item_held = down ~= nil
end

local function let_go()
  reset_wheel()
  reset_throw()
  set_stick(nil)
  set_item(nil)
end

-- Your vehicle in a race: nil, or whether it is a bike.
local function vehicle()
  local config = mem.ptr(region.race_config)
  local manager = mem.ptr(region.race_manager)
  local stage = manager and mem.u32(manager + 0x28)
  if not config or not stage or stage == 0 or mem.u8(config + 0x26) ~= 1 then return nil end
  local index = mem.u8(config + 0xB84)
  if not index or index >= 12 then return nil end
  local settings_ptr = mem.ptr(region.karts, 0x20, index * 4, 0, 0)
  return settings_ptr and mem.u32(settings_ptr) ~= 0
end

function on_load()
  region = REGIONS[game.id()]
  if not region then warn("no addresses for", game.id()) end
end

function on_frame()
  if not region then return end
  local bike = nil
  if vr.flag("mkw.first-person") and not vr.menu_open() then bike = vehicle() end
  if bike == nil then
    if stick_held or item_held or holding() then let_go() end
    return
  end
  local dt = 1 / 60
  local hands, squeeze, had = {}, {}, {}
  for h, name in ipairs(HANDS) do
    local x, y, z = grip(name)
    hands[h] = x and {x, y, z} or nil
    squeeze[h] = vr.axis(name, "squeeze")
    had[h] = wheel[h].held
  end
  local steering = turn_wheel(hands, squeeze, settings.steer, dt, bike,
                              bike and settings.bike or settings.kart)
  for h, name in ipairs(HANDS) do
    if wheel[h].held ~= had[h] then vr.haptic(name, wheel[h].held and 0.35 or 0.15, 0.04) end
  end
  if settings.throw then
    local way = detect_throw(hands[1], wheel[1].held, dt)
    if way ~= 0 then
      play.way, play.time = way, 0
      vr.haptic("left", 0.5, 0.05)
      log(way > 0 and "item thrown ahead" or "item thrown behind")
    end
  end
  local y, item = play_throw(vr.axis("left", "trigger") > 0.5, dt)
  if holding() or y then
    set_stick(holding() and steering or vr.axis("left", "thumbstick_x"),
              y or vr.axis("left", "thumbstick_y"))
  else
    set_stick(nil)
  end
  set_item(item)
end

function on_state_loaded() let_go() end
function on_unload() let_go() end
