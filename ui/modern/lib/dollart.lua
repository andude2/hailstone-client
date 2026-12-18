-- The paper doll's own art, Hailstone's and not the game's: a dark plate behind the worn slots and the character's
-- class banner in the middle of them, with a slow glow, a turning halo and rising motes in the class colour. The
-- pictures are packaged PNGs named by their content (API.assets.InterfaceImageByHash, API 1.16); a client without
-- that read, or a picture that fails its check, draws nothing and costs nothing.
local T = dofile("lib/theme.lua")
local C = T.color
local D = {}

-- The banner of each class, class id 1..16 in the order of lib/social.lua's CLASSES.
D.EMBLEMS = {
  "assets/64adb2d46d30f21e6139091137a55679e342def773880d2fd619035e5a76a92b.png", -- Warrior
  "assets/7a5dd4a38f842b52f8275467cd255870934d90ab56b9bc27ed12a66fec99ac5e.png", -- Cleric
  "assets/8b68fb1c43c9b1f2968a758ae8aba337271e90e58c5da6f521180aeade2e17be.png", -- Paladin
  "assets/df90f9eda50f0b2b84d92a5f0fb2c97457146f1890ab79b5d429efbb05e6f9ce.png", -- Ranger
  "assets/b32b1e1b2396fef47fe1a70998fb32ba8a95ca7ff4b76cee6b50a1f91c4bfd38.png", -- Shadow Knight
  "assets/013a2174fd046afa967bdd4b4ab4282c7210c32693ad8d64e892191745968a33.png", -- Druid
  "assets/22de4c1650e16b9aa69f864d5314af3a2bb8a3f4d19b0339e3ab43c86b7dbe2f.png", -- Monk
  "assets/2181a5ccf1677db6da91e19a4049699d191451bfd22d0e3ea60f07ff0fcf3fda.png", -- Bard
  "assets/0e1fa95610d0b57444c2f6b964e01347c5eace6ccad273160dcf126b018c6b2d.png", -- Rogue
  "assets/be184dcb80751ada0ff33e6ab4edb9fdbd7b43d2dac4e5dd4159a1d7ebf82559.png", -- Shaman
  "assets/f4e70026e7a63f16b4c59a5002aab0809f0ea4a96cd3843abd8e55fc9754a8f5.png", -- Necromancer
  "assets/2e9d37a3ef01346b9d139011dadece25ebcff561782dff7bc76cf53f78f57cca.png", -- Wizard
  "assets/2623b0b11dfc6f5c30c0e00f5c86409af6892c0f7d804e715778a3ba209c4cc8.png", -- Magician
  "assets/613270c33d39b56524287c03d38e76fcb20a1db2f620e7d0ecff4adb434b31f3.png", -- Enchanter
  "assets/46fdaed890ae2d004712accd97d49cce242cde27cccca6f7ff91004e88912300.png", -- Beastlord
  "assets/8dfbae00231129f14d670f4d5407facd6114081f2bf8de6398e0d99cd6620296.png", -- Berserker
}
D.PLATE = "assets/633176727265e66e996bf447f0af6a3e406be05aec16b4edab880859547b1fb0.png"

-- The seconds the art stands between two draws: slow enough to cost a boxed crew little, quick enough to move.
D.INTERVAL = 0.1
local HALO, MOTES = 16, 6
local TWO_PI = math.pi * 2

-- The rectangle a picture of iw x ih takes in the box (x0, y0, x1, y1), with `margin` kept clear on every side.
function D.Fit(x0, y0, x1, y1, iw, ih, margin)
  local k = math.min((x1 - x0 - 2 * margin) / iw, (y1 - y0 - 2 * margin) / ih)
  local cx, cy, hw, hh = (x0 + x1) / 2, (y0 + y1) / 2, iw * k / 2, ih * k / 2
  return cx - hw, cy - hh, cx + hw, cy + hh
end

-- Draws the plate over (x, y, w, h) and the banner in the box (gx0, gy0, gx1, gy1) as they are at `now` seconds.
-- color: the class colour { r, g, b }, or nil for the accent. plate / emblem: texture, width, height; a nil one is
-- not drawn. Everything but the plate stays inside the banner's box, behind the slots that are drawn after it.
function D.Draw(x, y, w, h, gx0, gy0, gx1, gy1, s, now, color, plate, pw, ph, emblem, ew, eh)
  if not plate and not emblem then return end
  if ui.RedrawIn then ui.RedrawIn(D.INTERVAL) end
  local r, g, b = color and color[1] or C.accent[1], color and color[2] or C.accent[2], color and color[3] or C.accent[3]
  if plate then
    -- a dark well, the picture tinted towards the class colour, and a thin rim
    local m = 3 * s
    ui.DrawRectFilled(x - m, y - m, x + w + m, y + h + m, C.inset[1], C.inset[2], C.inset[3], 0.6, 8 * s)
    ui.DrawImage(plate, x, y, x + w, y + h, 0, 0, 1, 1, 0.7 + 0.3 * r, 0.7 + 0.3 * g, 0.7 + 0.3 * b, 0.9)
    ui.DrawRect(x - m, y - m, x + w + m, y + h + m, C.ink[1], C.ink[2], C.ink[3], 0.18, 8 * s, 1)
  end
  if not emblem then return end
  local gw, gh = gx1 - gx0, gy1 - gy0
  local cx, cy = (gx0 + gx1) / 2, (gy0 + gy1) / 2
  local breathe = 0.5 + 0.5 * math.sin(now * 1.3)
  ui.PushClipRect(gx0, gy0, gx1, gy1, true)
  -- the glow: three soft discs that swell and fade
  local radius = gw * (0.46 + 0.04 * breathe)
  for i = 1, 3 do
    ui.DrawCircleFilled(cx, cy, radius * (1 - 0.24 * i), r, g, b, 0.055 + 0.03 * breathe)
  end
  -- the halo: dashes that turn once in half a minute
  local hr = gw * 0.44
  for i = 0, HALO - 1 do
    local a = now * 0.2 + i * TWO_PI / HALO
    ui.DrawLine(cx + math.cos(a) * hr, cy + math.sin(a) * hr,
      cx + math.cos(a + 0.2) * hr, cy + math.sin(a + 0.2) * hr, r, g, b, 0.55, 1.5 * s)
  end
  -- motes rising along both sides, each fading in and out as it goes
  for i = 0, MOTES - 1 do
    local p = (now * 0.1 + i / MOTES) % 1
    local side = (i % 2 == 0) and 1 or -1
    local mx = cx + side * gw * (0.34 + 0.07 * math.sin(now * 0.7 + i * 1.7))
    ui.DrawCircleFilled(mx, gy1 - p * gh, (1.1 + 0.5 * (i % 3)) * s, r, g, b, 0.75 * math.sin(p * math.pi))
  end
  -- the banner, floating a little
  local bob = 1.5 * s * math.sin(now * 0.9)
  local x0, y0, x1, y1 = D.Fit(gx0, gy0 + bob, gx1, gy1 + bob, ew, eh, 4 * s)
  ui.DrawImage(emblem, x0, y0, x1, y1, 0, 0, 1, 1, 1, 1, 1, 0.9 + 0.1 * breathe)
  ui.PopClipRect()
end

return D
