-- Cast bar: replaces the game's CastingWindow (shown while casting a spell or clicking an item with a cast time).
-- A small borderless frame like the air meter: the spell's name over a bar that fills as the cast completes (the
-- casting gauge, EQType 7, counts the time left down from 1). Moves by dragging; its right-click menu can keep the
-- empty bar visible between casts, and Layout mode shows it so it can be placed while idle. A bard song that keeps
-- repeating stays in the frame with its name and "Pulsing" (player.showPulsingSongs), as the stock frame does not.
local API = hs.UI
local hud = dofile("lib/hud.lua")
local T = hud.T
local C = T.color
local WINDOW = "CastingWindow"
local ALWAYS_SETTING = "casting.alwaysShow"
local LEGACY_SETTING = "player.alwaysShowCastBar"
local SHOW_PULSING_SONGS = "player.showPulsingSongs"
local HAS_PULSING_SONG = API.Supports and API.Supports("character", "PulsingSong") == true

local NO_TRAIL = { noTrail = true }
local state = { casting = false, pulsingSong = nil }

local function alwaysShow()
  local v = T.Setting(ALWAYS_SETTING)
  if v ~= "" then return v == "1" end
  return T.Setting(LEGACY_SETTING) == "1"
end

local WINDOW_OPTS = {
  size = function() return 240, 38 end,
  shown = function(casting)
    state.casting = casting
    state.pulsingSong = nil
    if HAS_PULSING_SONG and T.Setting(SHOW_PULSING_SONGS) == "1" then
      local _, name = API.character.PulsingSong()
      state.pulsingSong = name
    end
    return casting or state.pulsingSong ~= nil or hud.Unlocked() or alwaysShow()
  end,
  menu = function()
    local always = alwaysShow()
    if ui.MenuItem("Always show cast bar", always) then
      local nextVal = always and "0" or "1"
      ui.SetSetting(ALWAYS_SETTING, nextVal)
      ui.SetSetting(LEGACY_SETTING, nextVal)
    end
    if HAS_PULSING_SONG then
      local show = T.Setting(SHOW_PULSING_SONGS) == "1"
      if ui.MenuItem("Show pulsing bard songs", show) then ui.SetSetting(SHOW_PULSING_SONGS, show and "0" or "1") end
    end
  end,
}

local function drawWindow(x, y, w, h, s)
  local pad = 8 * s
  local _, th = T.TextSize("Ag", T.font.small)
  local done, text, textRight = nil, nil, x + w - pad
  if state.pulsingSong then
    done, text = 1, state.pulsingSong
    local status = "Pulsing"
    local statusWidth = T.TextSize(status, T.font.small)
    T.Text(x + w - pad - statusWidth, y + 4 * s, status, C.text, T.font.small)
    textRight = x + w - pad - statusWidth - 8 * s
  elseif state.casting then
    local left, _, raw = API.character.Gauge(7)
    done = (left and raw ~= -1) and (1 - left) or 0
    text = API.character.Label(134) or ""
  elseif hud.Unlocked() then
    T.Text(x + pad, y + 4 * s, "Cast Bar", C.muted, T.font.small)
  end
  if text then T.Text(x + pad, y + 4 * s, T.Fit(text, textRight - x - pad, T.font.small), C.text, T.font.small) end
  local by = y + 4 * s + th + 3 * s
  T.Bar("casting.bar", x + pad, by, x + w - pad, math.min(by + 9 * s, y + h - 5 * s), s, done, C.cast, NO_TRAIL)
end

ui.window("Casting", function()
  if not API.session.InGame() then return end
  hud.Window(WINDOW, "Cast Bar", WINDOW_OPTS, drawWindow)
end)
