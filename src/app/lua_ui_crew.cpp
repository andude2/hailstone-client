// Crew actors mesh bindings for the modern UI pack (Tasks Advanced + Crew Inventory + Compare + Trade to).
//   on = hs.CrewSupported()      -- true while the actors mesh is active for crew sharing
//   rev = hs.CrewTasksRevision() -- revision counter that increments when crew task snapshots change
//   peers = hs.CrewTasks()       -- { { key, name, revision, tasks = { ... } }, ... } active crew tasks from the mesh
//   rev = hs.CrewInventoryRevision() -- revision counter that increments when crew inventory snapshots change
//   peers = hs.CrewInventory()   -- { { key, name, revision, rows = { ... } }, ... } worn and carried crew items
//   ok = hs.CrewTradeRequest(owner, slot, sub, itemId, target, itemName)
//                                -- ask `owner` over the actors mesh to trade that item to `target`

#include <cmath>
#include <cstdint>
#include <vector>

#include <lua.hpp>

#include "app/crew_actors.h"
#include "app/lua_ui.h"
#include "plugin/lua_keep.h"

namespace hailstone::app {

namespace {

UiHost& host(lua_State* L) { return *static_cast<UiHost*>(lua_touserdata(L, lua_upvalueindex(1))); }

void set_str(lua_State* L, const char* key, std::string_view value) {
    lua_pushlstring(L, value.data(), value.size());
    lua_setfield(L, -2, key);
}

void set_int(lua_State* L, const char* key, lua_Integer value) {
    lua_pushinteger(L, value);
    lua_setfield(L, -2, key);
}

void set_bool(lua_State* L, const char* key, bool value) {
    lua_pushboolean(L, value);
    lua_setfield(L, -2, key);
}

// on = hs.CrewSupported() -- true while the actors mesh is active for crew sharing
int CrewSupported(lua_State* L) {
    const auto& h = host(L);
    lua_pushboolean(L, h.crew_supported && h.crew_supported());
    return 1;
}

// rev = hs.CrewTasksRevision() -- revision counter that increments when crew task snapshots change
int CrewTasksRevision(lua_State* L) {
    const auto& h = host(L);
    lua_pushinteger(L, h.crew_tasks_revision ? static_cast<lua_Integer>(h.crew_tasks_revision()) : 0);
    return 1;
}

// peers = hs.CrewTasks() -- { { key, name, revision, tasks = { ... } }, ... } active crew tasks from the mesh
int CrewTasks(lua_State* L) {
    const auto& h = host(L);
    lua_newtable(L);
    if (!h.in_game || !h.crew_tasks) return 1;
    auto& peers = plugin::lua_keep<std::vector<CrewTaskPeer>>(L);
    lua_insert(L, -2);
    plugin::cxx_guard(L, [&] { peers = h.crew_tasks(); });
    lua_Integer p_idx = 0;
    for (const CrewTaskPeer& peer : peers) {
        lua_createtable(L, 0, 4);
        set_str(L, "key", peer.key);
        set_str(L, "name", peer.name);
        set_int(L, "revision", peer.revision);
        lua_createtable(L, static_cast<int>(peer.tasks.size()), 0);
        lua_Integer t_idx = 0;
        for (const CrewTask& t : peer.tasks) {
            lua_createtable(L, 0, 8);
            set_int(L, "id", t.id);
            set_int(L, "type", t.type);
            set_int(L, "duration", t.duration);
            set_int(L, "left", t.left);
            set_str(L, "title", t.title);
            set_int(L, "members", t.members);
            set_str(L, "leader", t.leader);
            lua_createtable(L, static_cast<int>(t.objectives.size()), 0);
            lua_Integer o_idx = 0;
            for (const CrewTaskObjective& o : t.objectives) {
                lua_createtable(L, 0, 11);
                set_int(L, "id", o.activity_id);
                set_int(L, "group", o.group);
                set_bool(L, "hidden", o.hidden);
                set_bool(L, "done", o.done);
                set_bool(L, "optional", o.optional);
                if (o.separator) set_bool(L, "separator", true);
                set_int(L, "count", o.count);
                set_int(L, "goal", o.goal);
                set_str(L, "text", o.text);
                set_str(L, "status", o.status);
                set_str(L, "zone", o.zone);
                lua_rawseti(L, -2, ++o_idx);
            }
            lua_setfield(L, -2, "objectives");
            lua_rawseti(L, -2, ++t_idx);
        }
        lua_setfield(L, -2, "tasks");
        lua_rawseti(L, -2, ++p_idx);
    }
    peers.clear();
    return 1;
}

// rev = hs.CrewInventoryRevision() -- revision counter that increments when crew inventory snapshots change
int CrewInventoryRevision(lua_State* L) {
    const auto& h = host(L);
    lua_pushinteger(L, h.crew_inventory_revision ? static_cast<lua_Integer>(h.crew_inventory_revision()) : 0);
    return 1;
}

// peers = hs.CrewInventory() -- { { key, name, revision, rows = { ... } }, ... } worn and carried crew items
int CrewInventory(lua_State* L) {
    const auto& h = host(L);
    lua_newtable(L);
    if (!h.in_game || !h.crew_inventory) return 1;
    auto& peers = plugin::lua_keep<std::vector<CrewInventoryPeer>>(L);
    lua_insert(L, -2);
    plugin::cxx_guard(L, [&] { peers = h.crew_inventory(); });
    lua_Integer p_idx = 0;
    for (const CrewInventoryPeer& peer : peers) {
        lua_createtable(L, 0, 4);
        set_str(L, "key", peer.key);
        set_str(L, "name", peer.name);
        set_int(L, "revision", peer.revision);
        if (peer.revision > 0) {
            lua_createtable(L, static_cast<int>(peer.rows.size()), 0);
            lua_Integer r_idx = 0;
            for (const CrewInventoryItem& it : peer.rows) {
                lua_createtable(L, 0, 28);
                set_int(L, "slot", it.slot);
                set_int(L, "sub", it.sub);
                set_int(L, "id", it.id);
                set_int(L, "icon", it.icon);
                set_int(L, "count", it.count);
                set_int(L, "stackSize", it.stack_size);
                set_int(L, "ac", it.ac);
                set_int(L, "hp", it.hp);
                set_int(L, "mana", it.mana);
                set_int(L, "value", it.value);
                set_int(L, "tribute", it.tribute);
                set_int(L, "weight", it.weight_tenths);
                set_int(L, "bagSlots", it.bag_slots);
                set_int(L, "reqLevel", it.req_level);
                set_int(L, "recLevel", it.rec_level);
                set_bool(L, "magic", it.magic);
                set_bool(L, "lore", it.lore);
                set_bool(L, "noTrade", it.no_trade);
                set_bool(L, "temporary", it.temporary);
                set_bool(L, "attuned", it.attuned);
                set_bool(L, "sellable", it.sellable);
                set_bool(L, "tradeskill", it.tradeskill);
                set_bool(L, "augment", it.augment);
                set_bool(L, "noDestroy", it.no_destroy);
                set_bool(L, "collectible", it.collectible);
                set_bool(L, "stackable", it.stackable);
                set_str(L, "category", it.category);
                set_str(L, "name", it.name);
                set_str(L, "augs", it.augs);
                lua_createtable(L, 0, static_cast<int>(it.stats.size()));
                for (const CrewInventoryStat& st : it.stats) {
                    if (st.value == std::floor(st.value)) lua_pushinteger(L, static_cast<lua_Integer>(st.value));
                    else lua_pushnumber(L, st.value);
                    lua_setfield(L, -2, st.key.c_str());
                }
                lua_setfield(L, -2, "stats");
                lua_rawseti(L, -2, ++r_idx);
            }
            lua_setfield(L, -2, "rows");
        }
        lua_rawseti(L, -2, ++p_idx);
    }
    peers.clear();
    return 1;
}

// ok = hs.CrewTradeRequest(owner, slot, sub, itemId, target, itemName) -- ask owner over the actors mesh to trade item to target
int CrewTradeRequest(lua_State* L) {
    const auto& h = host(L);
    std::size_t owner_len = 0, target_len = 0, item_len = 0;
    const char* owner = luaL_checklstring(L, 1, &owner_len);
    const lua_Integer slot = luaL_checkinteger(L, 2);
    const lua_Integer sub = luaL_checkinteger(L, 3);
    const lua_Integer item_id = luaL_checkinteger(L, 4);
    const char* target = luaL_checklstring(L, 5, &target_len);
    const char* item_name = lua_isnoneornil(L, 6) ? "" : luaL_checklstring(L, 6, &item_len);
    bool ok = false;
    if (h.in_game && h.crew_trade_request && slot >= 0 && slot <= 33 && sub >= -1 && sub <= 255 && item_id > 0 &&
        item_id <= 0xffffffff) {
        ok = h.crew_trade_request(std::string_view(owner, owner_len), static_cast<int>(slot), static_cast<int>(sub),
                                  static_cast<std::uint32_t>(item_id), std::string_view(target, target_len),
                                  std::string_view(item_name, item_len));
    }
    lua_pushboolean(L, ok);
    return 1;
}

} // namespace

void register_crew_api(lua_State* L, UiHost& h) {
    static const luaL_Reg fns[] = {
        {"CrewSupported", CrewSupported},
        {"CrewTasksRevision", CrewTasksRevision},
        {"CrewTasks", CrewTasks},
        {"CrewInventoryRevision", CrewInventoryRevision},
        {"CrewInventory", CrewInventory},
        {"CrewTradeRequest", CrewTradeRequest},
        {nullptr, nullptr},
    };
    lua_pushlightuserdata(L, &h);
    luaL_setfuncs(L, fns, 1);
}

} // namespace hailstone::app
