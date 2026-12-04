-- Shared, read-only crew inventory snapshots from Hailstone's actors mesh (API.crew) for
-- Compare and Advanced Inventory.
local API = hs.UI
local M = {}
local roster = {}
local polled = -1
local cacheKey = ""

function M.Provider()
  local c = API.crew
  return c and c.Supported and c.Supported() and c or nil
end

-- One peer row as the Advanced Inventory draws it: {slot, sub, item} with item in hs.Item's shape
-- (plus value, tribute, reqLevel, recLevel, flags and stats), from either snapshot form.
local function record(row, legacy)
  if row.slot == nil then
    return { slot = row[1], sub = row[2], legacy = true,
      item = { id = row[3], icon = row[4], count = row[5], name = row[9], stackable = (row[5] or 1) > 1,
        stats = { ac = row[6], hp = row[7], mana = row[8] } } }
  end
  local it = row
  local st = it.stats or {}
  return { slot = it.slot, sub = it.sub, legacy = legacy == true,
    item = { name = it.name, id = it.id, icon = it.icon, count = it.count, stackSize = it.stackSize,
      ac = st.ac, hp = st.hp, mana = st.mana,
      stackable = it.stackable, category = it.category, value = it.value, tribute = it.tribute,
      weight = (it.weight or 0) / 10, bagSlots = it.bagSlots, reqLevel = it.reqLevel, recLevel = it.recLevel,
      magic = it.magic, lore = it.lore, noTrade = it.noTrade, temporary = it.temporary, attuned = it.attuned,
      sellable = it.sellable, tradeskill = it.tradeskill, augment = it.augment, noDestroy = it.noDestroy,
      collectible = it.collectible, stats = it.stats or {}, augs = it.augs } }
end
M.Record = record

function M.Peers()
  local p = M.Provider()
  if not p then
    roster, cacheKey = {}, ""
    return roster
  end
  local me = (API.character and API.character.Label(1) or ""):lower()
  local rev = p.InventoryRevision and p.InventoryRevision() or nil
  local keyNow = rev and (tostring(rev) .. "|" .. me) or nil
  if keyNow and keyNow == cacheKey then return roster end
  local now = ui.GetTime()
  if not keyNow and now - polled < 0.25 and now >= polled then return roster end
  polled = now
  cacheKey = keyNow or ""
  roster = {}
  local me = (API.character and API.character.Label(1) or ""):lower()
  for _, peer in ipairs(p.Inventory and p.Inventory() or {}) do
    local key = (peer.key or peer.name or ""):lower()
    if key ~= "" and key ~= me then
      local name = peer.name and peer.name ~= "" and peer.name or (key:sub(1, 1):upper() .. key:sub(2))
      local entry = { key = key, name = name }
      if peer.rows then
        local legacy = peer.legacy == true
        local rows, worn = {}, {}
        for _, row in ipairs(peer.rows) do
          local rec = record(row, legacy)
          rows[#rows + 1] = rec
          if rec.slot and rec.slot < 23 then worn[rec.slot] = rec end
        end
        entry.snapshot = { character = name, rows = rows, legacy = legacy, worn = worn }
      end
      roster[#roster + 1] = entry
    end
  end
  table.sort(roster, function(a, b) return a.key < b.key end)
  return roster
end

return M
