#include "app/crew_actors.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>

#include "app/item_stat_defs.h"
#include "core/byte_io.h"
#include "core/log.h"
#include "game/eq_names.h"
#include "game/item_sort.h"
#include "game/merchant.h"
#include "game/task_window.h"
#include "game/tasks.h"
#include "game/zone_names.h"
#include "nav/nav_control.h"
#include "net/actor_bus.h"
#include "net/game_connection.h"

namespace hailstone::app {

namespace {

constexpr std::uint8_t kWireVersion = 1;

enum class MsgKind : std::uint8_t {
    Digest = 1,
    Request = 2,
    TasksSnapshot = 3,
    InventorySnapshot = 4,
    TradeRequest = 5,
    TradeResult = 6,
    StatusSnapshot = 7,
    BuffsSnapshot = 8,
};

constexpr std::uint8_t kWantTasks = 1 << 0;
constexpr std::uint8_t kWantInventory = 1 << 1;
constexpr std::uint8_t kWantStatus = 1 << 2;
constexpr std::uint8_t kWantBuffs = 1 << 3;

constexpr std::size_t kMaxTasks = 512;
constexpr std::size_t kMaxObjectives = 512;
constexpr std::size_t kMaxItems = 2048;
constexpr std::size_t kMaxStats = 128;
constexpr std::size_t kMaxBuffs = 256;
constexpr std::size_t kMaxString = 8192;

// How often the status/buffs snapshots are rebuilt and compared; a buff's tic is 6 s and the digest is
// 2 s, so half a second keeps the peer table's bars honest without a snapshot a frame.
constexpr auto kHudSnapshotInterval = std::chrono::milliseconds(500);
constexpr auto kDigestInterval = std::chrono::seconds(2);
constexpr auto kRequestCooldown = std::chrono::milliseconds(1500);
constexpr auto kTradeWalkTimeout = std::chrono::seconds(120);
constexpr auto kTradeTickInterval = std::chrono::milliseconds(250);
constexpr float kCrewTradeReach = 15.0f;

void write_str(ByteWriter& w, std::string_view s) {
    if (s.size() > kMaxString) s = s.substr(0, kMaxString);
    w.le<std::uint16_t>(static_cast<std::uint16_t>(s.size()));
    w.bytes({reinterpret_cast<const std::byte*>(s.data()), s.size()});
}

std::string read_str(ByteReader& r) {
    const std::uint16_t n = r.le<std::uint16_t>();
    if (n > kMaxString) throw std::out_of_range("crew_actors: string too long");
    const auto span = r.bytes(n);
    return std::string(reinterpret_cast<const char*>(span.data()), span.size());
}

std::string bytes_to_payload(const std::vector<std::byte>& data) {
    return std::string(reinterpret_cast<const char*>(data.data()), data.size());
}

std::span<const std::byte> payload_to_bytes(std::string_view payload) {
    return {reinterpret_cast<const std::byte*>(payload.data()), payload.size()};
}

std::vector<CrewTask> snapshot_tasks(const net::GameConnection& c) {
    const std::int64_t now = net::GameConnection::now_ms();
    const auto element_text = [&c](const game::TaskElement& e) { return c.task_element_text(e); };
    std::vector<CrewTask> out;
    const auto& ts = c.tasks();
    for (const auto type : {game::kTaskTypeTask, game::kTaskTypeShared, game::kTaskTypeQuest}) {
        const auto listed = game::collect_task_rows(ts, type, now);
        for (const auto& entry : listed) {
            const game::Task* t = ts.find(type, entry.index);
            if (!t || !t->task_id) continue;
            CrewTask task;
            task.id = t->task_id;
            task.type = static_cast<std::uint8_t>(t->type);
            task.duration = t->duration;
            task.left = t->duration ? static_cast<std::uint32_t>(std::max<std::int64_t>(0, game::task_seconds_left(*t, now))) : 0;
            task.title = t->title;
            if (type == game::kTaskTypeShared) {
                task.members = static_cast<std::uint16_t>(std::min<std::size_t>(ts.shared_members.size(), 65535u));
                task.leader = ts.shared_leader;
            }
            const auto rows = game::objective_rows(*t, c.strings(), element_text,
                                                   [](std::uint32_t id) { return game::zone_long_name(id); });
            std::size_t row_idx = 0;
            for (std::uint32_t step = 0; step < 20; ++step) {
                for (std::uint32_t slot = 0; slot < 20; ++slot) {
                    const auto it = t->elements.find(slot);
                    if (it == t->elements.end() || it->second.step != step || it->second.type == 0) continue;
                    const auto& e = it->second;
                    if (row_idx < rows.size() && rows[row_idx].separator) ++row_idx;
                    if (row_idx >= rows.size()) continue;
                    const auto& r = rows[row_idx++];
                    const bool hidden = e.hidden || e.type == -1;
                    const bool complete = !hidden && e.done();
                    CrewTaskObjective obj;
                    obj.activity_id = e.activity_id;
                    obj.group = e.step;
                    obj.hidden = hidden;
                    obj.done = complete;
                    obj.optional = e.optional;
                    obj.separator = false;
                    obj.count = hidden ? 0 : e.done_count;
                    obj.goal = hidden ? 0 : e.goal_count;
                    obj.text = r.texts[0];
                    obj.status = hidden ? std::string() : r.texts[1];
                    obj.zone = r.texts[2];
                    task.objectives.push_back(std::move(obj));
                }
            }
            out.push_back(std::move(task));
        }
    }
    return out;
}

std::string joined_augs(const net::Item& it) {
    if (it.is_bag()) return {};
    std::string augs;
    for (const auto& child : it.contents) {
        if (child.index >= 6 || child.item.name.empty()) continue;
        if (!augs.empty()) augs += ';';
        augs += child.item.name;
    }
    return augs;
}

std::vector<CrewInventoryItem> snapshot_inventory(const net::GameConnection& c) {
    std::vector<CrewInventoryItem> out;
    const game::Inventory& inv = c.inventory();
    auto push_slot = [&](const net::Item& it, const net::ItemSlot& at) {
        CrewInventoryItem row;
        row.slot = at.slot;
        row.sub = at.sub;
        row.id = it.id;
        row.icon = it.icon;
        row.count = static_cast<std::int32_t>(it.stackable() ? it.stack_count : 1);
        row.stack_size = static_cast<std::int32_t>(it.max_stack);
        row.ac = it.ac;
        row.hp = it.hp;
        row.mana = it.mana;
        row.value = it.value;
        row.tribute = it.favor;
        row.weight_tenths = static_cast<std::uint16_t>(std::clamp(it.weight, 0, 65535));
        row.bag_slots = it.bag_slots;
        row.req_level = static_cast<std::uint8_t>(std::min<std::uint32_t>(it.req_level, 255u));
        row.rec_level = static_cast<std::uint8_t>(std::min<std::uint32_t>(it.rec_level, 255u));
        row.magic = it.magic != 0;
        row.lore = it.is_lore();
        row.no_trade = it.no_trade();
        row.temporary = it.no_rent == 0;
        row.attuned = it.attuned != 0;
        row.sellable = game::sell_refusal(it) == 0;
        row.tradeskill = it.tradeskills != 0;
        row.augment = it.aug_type != 0 && it.item_type == 54;
        row.no_destroy = it.no_destroy();
        row.collectible = it.collectible();
        row.stackable = it.stackable();
        row.category = std::string(game::category_name(game::item_category(it)));
        row.name = it.name;
        row.augs = joined_augs(it);
        for (const ItemStatDef& d : item_stat_defs()) {
            const double v = d.get(it);
            if (v == 0.0) continue;
            row.stats.push_back({d.key, v});
        }
        out.push_back(std::move(row));
    };

    auto scan = [&](int first, int last, bool bags) {
        for (int s = first; s <= last; ++s) {
            const net::ItemSlot top{net::kInvPossessions, static_cast<std::int16_t>(s), -1, -1, 0, 0};
            const net::Item* it = inv.at(top);
            if (!it) continue;
            push_slot(*it, top);
            if (!bags || !it->is_bag()) continue;
            for (int sub = 0; sub < it->bag_slots; ++sub) {
                net::ItemSlot in = top;
                in.sub = static_cast<std::int16_t>(sub);
                if (const net::Item* ci = inv.at(in)) push_slot(*ci, in);
            }
        }
    };
    scan(net::kSlotCharm, net::kSlotAmmo, false);
    scan(net::kSlotGeneral1, net::kSlotGeneral10, true);
    return out;
}

CrewBuff crew_buff_of(const net::GameConnection& c, std::uint16_t slot, const game::BuffSlot& b) {
    CrewBuff out;
    out.slot = slot;
    out.spell = b.spell;
    out.tics = b.tics;
    out.hits = b.num_hits;
    out.caster = b.caster_name;
    if (const game::SpellData* s = c.spell_table().get(b.spell)) {
        out.name = s->name;
        out.detrimental = s->spell_type == 0;
    } else {
        out.name = std::format("Spell {}", b.spell);
    }
    return out;
}

// The character's occupied buff/song slots and its focused pet's, in slot order, as the peer table's
// expanded row lists them. Empty slots are left out entirely (the slot number travels with each row).
void snapshot_buffs(const net::GameConnection& c, std::vector<CrewBuff>& buffs, std::vector<CrewBuff>& pet_buffs) {
    buffs.clear();
    pet_buffs.clear();
    const auto& st = c.spell_state();
    for (int slot = 0; slot < game::kBuffSlots; ++slot) {
        const auto& b = st.buffs[static_cast<std::size_t>(slot)];
        if (b.empty()) continue;
        buffs.push_back(crew_buff_of(c, static_cast<std::uint16_t>(slot), b));
    }
    for (const auto& [slot, b] : c.pet_buffs()) {
        if (b.empty() || slot > 0xffffu) continue;
        pet_buffs.push_back(crew_buff_of(c, static_cast<std::uint16_t>(slot), b));
    }
}

CrewStatus snapshot_status(const net::GameConnection& c, const nav::NavControl* nav) {
    CrewStatus out;
    out.valid = true;
    out.zone_id = c.zone_id();
    out.zone_instance = c.zone_instance();
    out.zone = c.zone_display_name();
    out.class_id = c.visible_class();
    const auto& ps = c.player_status();
    out.level = ps.level;
    const auto hp = c.own_hp();
    out.hp = hp.cur;
    out.max_hp = hp.max;
    out.mana = ps.mana;
    out.max_mana = ps.max_mana;
    out.endurance = ps.endurance;
    out.max_endurance = ps.max_endurance;
    out.dead = c.player_down();
    out.sitting = c.sitting();
    out.invisible = c.invisible();
    out.in_combat = c.in_combat();
    out.auto_attack = c.auto_attack();
    out.moving = c.player_moving();
    const auto& world = c.world();
    if (const game::Spawn* me = world.player()) {
        // Rounded so an idle character compares equal from one rebuild to the next and stays off the wire.
        out.x = std::round(me->position.x * 10.0f) / 10.0f;
        out.y = std::round(me->position.y * 10.0f) / 10.0f;
        out.z = std::round(me->position.z * 10.0f) / 10.0f;
    }
    const auto& st = c.spell_state();
    if (st.casting.casting()) {
        out.casting_spell = st.casting.spell;
        if (const game::SpellData* s = c.spell_table().get(st.casting.spell)) out.casting_name = s->name;
        else out.casting_name = std::format("Spell {}", st.casting.spell);
    }
    if (world.target_id != 0) {
        if (auto it = world.spawns.find(world.target_id); it != world.spawns.end())
            out.target_name = game::display_name(it->second.name);
    }
    if (nav) {
        const nav::NavStatus ns = nav->status();
        out.nav_active = ns.active;
        out.nav_stuck = ns.stuck;
        out.nav_goal = ns.goal;
    }
    out.pet_id = c.pets().focused;
    if (out.pet_id != 0) {
        if (auto it = world.spawns.find(out.pet_id); it != world.spawns.end()) {
            out.pet_name = game::display_name(it->second.name);
            if (it->second.hp_known) out.pet_hp_pct = it->second.hp_percent;
        }
    }
    return out;
}

bool valid_trade_name(std::string_view s) {
    return !s.empty() && s.size() <= 32 &&
           std::all_of(s.begin(), s.end(), [](unsigned char ch) { return std::isalnum(ch) || ch == '_'; });
}

} // namespace

std::vector<std::byte> encode_crew_tasks_payload(std::string_view character, std::string_view server,
                                                 std::string_view server_profile, std::uint32_t revision,
                                                 const std::vector<CrewTask>& tasks) {
    ByteWriter w;
    w.le(kWireVersion);
    w.le(static_cast<std::uint8_t>(MsgKind::TasksSnapshot));
    write_str(w, character);
    write_str(w, server);
    write_str(w, server_profile);
    w.le(revision);
    const std::size_t n = std::min(tasks.size(), kMaxTasks);
    w.le<std::uint16_t>(static_cast<std::uint16_t>(n));
    for (std::size_t i = 0; i < n; ++i) {
        const CrewTask& t = tasks[i];
        w.le(t.id);
        w.le(t.type);
        w.le(t.duration);
        w.le(t.left);
        write_str(w, t.title);
        w.le(t.members);
        write_str(w, t.leader);
        const std::size_t m = std::min(t.objectives.size(), kMaxObjectives);
        w.le<std::uint16_t>(static_cast<std::uint16_t>(m));
        for (std::size_t j = 0; j < m; ++j) {
            const CrewTaskObjective& o = t.objectives[j];
            w.le(o.activity_id);
            w.le(o.group);
            const std::uint8_t flags = static_cast<std::uint8_t>((o.hidden ? 1 : 0) | (o.done ? 2 : 0) |
                                                                  (o.optional ? 4 : 0) | (o.separator ? 8 : 0));
            w.le(flags);
            w.le(o.count);
            w.le(o.goal);
            write_str(w, o.text);
            write_str(w, o.status);
            write_str(w, o.zone);
        }
    }
    return w.take();
}

bool decode_crew_tasks_payload(std::span<const std::byte> data, std::string& character, std::string& server,
                               std::string& server_profile, std::uint32_t& revision, std::vector<CrewTask>& tasks) {
    try {
        ByteReader r(data);
        if (r.le<std::uint8_t>() != kWireVersion) return false;
        if (r.le<std::uint8_t>() != static_cast<std::uint8_t>(MsgKind::TasksSnapshot)) return false;
        character = read_str(r);
        server = read_str(r);
        server_profile = read_str(r);
        revision = r.le<std::uint32_t>();
        const std::uint16_t count = r.le<std::uint16_t>();
        if (count > kMaxTasks) return false;
        std::vector<CrewTask> out;
        out.reserve(count);
        for (std::uint16_t i = 0; i < count; ++i) {
            CrewTask t;
            t.id = r.le<std::uint32_t>();
            t.type = r.le<std::uint8_t>();
            t.duration = r.le<std::uint32_t>();
            t.left = r.le<std::uint32_t>();
            t.title = read_str(r);
            t.members = r.le<std::uint16_t>();
            t.leader = read_str(r);
            const std::uint16_t obj_count = r.le<std::uint16_t>();
            if (obj_count > kMaxObjectives) return false;
            t.objectives.reserve(obj_count);
            for (std::uint16_t j = 0; j < obj_count; ++j) {
                CrewTaskObjective o;
                o.activity_id = r.le<std::uint32_t>();
                o.group = r.le<std::uint32_t>();
                const std::uint8_t flags = r.le<std::uint8_t>();
                o.hidden = (flags & 1) != 0;
                o.done = (flags & 2) != 0;
                o.optional = (flags & 4) != 0;
                o.separator = (flags & 8) != 0;
                o.count = r.le<std::int32_t>();
                o.goal = r.le<std::int32_t>();
                o.text = read_str(r);
                o.status = read_str(r);
                o.zone = read_str(r);
                t.objectives.push_back(std::move(o));
            }
            out.push_back(std::move(t));
        }
        if (!r.empty()) return false;
        tasks = std::move(out);
        return true;
    } catch (...) {
        return false;
    }
}

std::vector<std::byte> encode_crew_inventory_payload(std::string_view character, std::string_view server,
                                                     std::string_view server_profile, std::uint32_t revision,
                                                     const std::vector<CrewInventoryItem>& rows) {
    ByteWriter w;
    w.le(kWireVersion);
    w.le(static_cast<std::uint8_t>(MsgKind::InventorySnapshot));
    write_str(w, character);
    write_str(w, server);
    write_str(w, server_profile);
    w.le(revision);
    const std::size_t n = std::min(rows.size(), kMaxItems);
    w.le<std::uint16_t>(static_cast<std::uint16_t>(n));
    for (std::size_t i = 0; i < n; ++i) {
        const CrewInventoryItem& it = rows[i];
        w.le(it.slot);
        w.le(it.sub);
        w.le(it.id);
        w.le(it.icon);
        w.le(it.count);
        w.le(it.stack_size);
        w.le(it.ac);
        w.le(it.hp);
        w.le(it.mana);
        w.le(it.value);
        w.le(it.tribute);
        w.le(it.weight_tenths);
        w.le(it.bag_slots);
        w.le(it.req_level);
        w.le(it.rec_level);
        const std::uint16_t flags = static_cast<std::uint16_t>(
            (it.magic ? 1 : 0) | (it.lore ? 2 : 0) | (it.no_trade ? 4 : 0) | (it.temporary ? 8 : 0) |
            (it.attuned ? 16 : 0) | (it.sellable ? 32 : 0) | (it.tradeskill ? 64 : 0) | (it.augment ? 128 : 0) |
            (it.no_destroy ? 256 : 0) | (it.collectible ? 512 : 0) | (it.stackable ? 1024 : 0));
        w.le(flags);
        write_str(w, it.category);
        write_str(w, it.name);
        write_str(w, it.augs);
        const std::size_t sc = std::min(it.stats.size(), kMaxStats);
        w.le<std::uint8_t>(static_cast<std::uint8_t>(sc));
        for (std::size_t k = 0; k < sc; ++k) {
            write_str(w, it.stats[k].key);
            w.f64(it.stats[k].value);
        }
    }
    return w.take();
}

bool decode_crew_inventory_payload(std::span<const std::byte> data, std::string& character, std::string& server,
                                   std::string& server_profile, std::uint32_t& revision,
                                   std::vector<CrewInventoryItem>& rows) {
    try {
        ByteReader r(data);
        if (r.le<std::uint8_t>() != kWireVersion) return false;
        if (r.le<std::uint8_t>() != static_cast<std::uint8_t>(MsgKind::InventorySnapshot)) return false;
        character = read_str(r);
        server = read_str(r);
        server_profile = read_str(r);
        revision = r.le<std::uint32_t>();
        const std::uint16_t count = r.le<std::uint16_t>();
        if (count > kMaxItems) return false;
        std::vector<CrewInventoryItem> out;
        out.reserve(count);
        for (std::uint16_t i = 0; i < count; ++i) {
            CrewInventoryItem it;
            it.slot = r.le<std::int16_t>();
            it.sub = r.le<std::int16_t>();
            it.id = r.le<std::uint32_t>();
            it.icon = r.le<std::uint32_t>();
            it.count = r.le<std::int32_t>();
            it.stack_size = r.le<std::int32_t>();
            it.ac = r.le<std::int32_t>();
            it.hp = r.le<std::int32_t>();
            it.mana = r.le<std::int32_t>();
            it.value = r.le<std::uint32_t>();
            it.tribute = r.le<std::uint32_t>();
            it.weight_tenths = r.le<std::uint16_t>();
            it.bag_slots = r.le<std::uint8_t>();
            it.req_level = r.le<std::uint8_t>();
            it.rec_level = r.le<std::uint8_t>();
            const std::uint16_t flags = r.le<std::uint16_t>();
            it.magic = (flags & 1) != 0;
            it.lore = (flags & 2) != 0;
            it.no_trade = (flags & 4) != 0;
            it.temporary = (flags & 8) != 0;
            it.attuned = (flags & 16) != 0;
            it.sellable = (flags & 32) != 0;
            it.tradeskill = (flags & 64) != 0;
            it.augment = (flags & 128) != 0;
            it.no_destroy = (flags & 256) != 0;
            it.collectible = (flags & 512) != 0;
            it.stackable = (flags & 1024) != 0;
            it.category = read_str(r);
            it.name = read_str(r);
            it.augs = read_str(r);
            const std::uint8_t sc = r.le<std::uint8_t>();
            if (sc > kMaxStats) return false;
            it.stats.reserve(sc);
            for (std::uint8_t k = 0; k < sc; ++k) {
                CrewInventoryStat st;
                st.key = read_str(r);
                st.value = r.f64();
                it.stats.push_back(std::move(st));
            }
            out.push_back(std::move(it));
        }
        if (!r.empty()) return false;
        rows = std::move(out);
        return true;
    } catch (...) {
        return false;
    }
}

std::vector<std::byte> encode_crew_status_payload(std::string_view character, std::string_view server,
                                                  std::string_view server_profile, std::uint32_t revision,
                                                  const CrewStatus& status) {
    ByteWriter w;
    w.le(kWireVersion);
    w.le(static_cast<std::uint8_t>(MsgKind::StatusSnapshot));
    write_str(w, character);
    write_str(w, server);
    write_str(w, server_profile);
    w.le(revision);
    w.le(status.zone_id);
    w.le(status.zone_instance);
    write_str(w, status.zone);
    w.le(status.class_id);
    w.le(status.level);
    w.le(status.hp);
    w.le(status.max_hp);
    w.le(status.mana);
    w.le(status.max_mana);
    w.le(status.endurance);
    w.le(status.max_endurance);
    w.f32(status.x);
    w.f32(status.y);
    w.f32(status.z);
    const std::uint8_t flags = static_cast<std::uint8_t>((status.dead ? 1 : 0) | (status.sitting ? 2 : 0) |
                                                          (status.invisible ? 4 : 0) | (status.in_combat ? 8 : 0) |
                                                          (status.auto_attack ? 16 : 0) | (status.moving ? 32 : 0) |
                                                          (status.nav_active ? 64 : 0) | (status.nav_stuck ? 128 : 0));
    w.le(flags);
    w.le(status.casting_spell);
    write_str(w, status.casting_name);
    write_str(w, status.target_name);
    write_str(w, status.nav_goal);
    w.le(status.pet_id);
    write_str(w, status.pet_name);
    w.le(status.pet_hp_pct);
    return w.take();
}

bool decode_crew_status_payload(std::span<const std::byte> data, std::string& character, std::string& server,
                                std::string& server_profile, std::uint32_t& revision, CrewStatus& status) {
    try {
        ByteReader r(data);
        if (r.le<std::uint8_t>() != kWireVersion) return false;
        if (r.le<std::uint8_t>() != static_cast<std::uint8_t>(MsgKind::StatusSnapshot)) return false;
        character = read_str(r);
        server = read_str(r);
        server_profile = read_str(r);
        revision = r.le<std::uint32_t>();
        CrewStatus out;
        out.valid = true;
        out.zone_id = r.le<std::uint16_t>();
        out.zone_instance = r.le<std::uint16_t>();
        out.zone = read_str(r);
        out.class_id = r.le<std::uint8_t>();
        out.level = r.le<std::uint8_t>();
        out.hp = r.le<std::int64_t>();
        out.max_hp = r.le<std::int64_t>();
        out.mana = r.le<std::uint32_t>();
        out.max_mana = r.le<std::uint32_t>();
        out.endurance = r.le<std::uint32_t>();
        out.max_endurance = r.le<std::uint32_t>();
        out.x = r.f32();
        out.y = r.f32();
        out.z = r.f32();
        const std::uint8_t flags = r.le<std::uint8_t>();
        out.dead = (flags & 1) != 0;
        out.sitting = (flags & 2) != 0;
        out.invisible = (flags & 4) != 0;
        out.in_combat = (flags & 8) != 0;
        out.auto_attack = (flags & 16) != 0;
        out.moving = (flags & 32) != 0;
        out.nav_active = (flags & 64) != 0;
        out.nav_stuck = (flags & 128) != 0;
        out.casting_spell = r.le<std::uint32_t>();
        out.casting_name = read_str(r);
        out.target_name = read_str(r);
        out.nav_goal = read_str(r);
        out.pet_id = r.le<std::uint32_t>();
        out.pet_name = read_str(r);
        out.pet_hp_pct = r.le<std::int32_t>();
        if (!r.empty()) return false;
        status = std::move(out);
        return true;
    } catch (...) {
        return false;
    }
}

namespace {

void write_crew_buffs(ByteWriter& w, const std::vector<CrewBuff>& buffs) {
    const std::size_t n = std::min(buffs.size(), kMaxBuffs);
    w.le<std::uint16_t>(static_cast<std::uint16_t>(n));
    for (std::size_t i = 0; i < n; ++i) {
        const CrewBuff& b = buffs[i];
        w.le(b.slot);
        w.le(b.spell);
        w.le(b.tics);
        w.le(b.hits);
        w.le(static_cast<std::uint8_t>(b.detrimental ? 1 : 0));
        write_str(w, b.name);
        write_str(w, b.caster);
    }
}

bool read_crew_buffs(ByteReader& r, std::vector<CrewBuff>& buffs) {
    const std::uint16_t count = r.le<std::uint16_t>();
    if (count > kMaxBuffs) return false;
    std::vector<CrewBuff> out;
    out.reserve(count);
    for (std::uint16_t i = 0; i < count; ++i) {
        CrewBuff b;
        b.slot = r.le<std::uint16_t>();
        b.spell = r.le<std::uint32_t>();
        b.tics = r.le<std::int32_t>();
        b.hits = r.le<std::uint32_t>();
        b.detrimental = (r.le<std::uint8_t>() & 1) != 0;
        b.name = read_str(r);
        b.caster = read_str(r);
        out.push_back(std::move(b));
    }
    buffs = std::move(out);
    return true;
}

} // namespace

std::vector<std::byte> encode_crew_buffs_payload(std::string_view character, std::string_view server,
                                                 std::string_view server_profile, std::uint32_t revision,
                                                 const std::vector<CrewBuff>& buffs,
                                                 const std::vector<CrewBuff>& pet_buffs) {
    ByteWriter w;
    w.le(kWireVersion);
    w.le(static_cast<std::uint8_t>(MsgKind::BuffsSnapshot));
    write_str(w, character);
    write_str(w, server);
    write_str(w, server_profile);
    w.le(revision);
    write_crew_buffs(w, buffs);
    write_crew_buffs(w, pet_buffs);
    return w.take();
}

bool decode_crew_buffs_payload(std::span<const std::byte> data, std::string& character, std::string& server,
                               std::string& server_profile, std::uint32_t& revision, std::vector<CrewBuff>& buffs,
                               std::vector<CrewBuff>& pet_buffs) {
    try {
        ByteReader r(data);
        if (r.le<std::uint8_t>() != kWireVersion) return false;
        if (r.le<std::uint8_t>() != static_cast<std::uint8_t>(MsgKind::BuffsSnapshot)) return false;
        character = read_str(r);
        server = read_str(r);
        server_profile = read_str(r);
        revision = r.le<std::uint32_t>();
        std::vector<CrewBuff> mine, pet;
        if (!read_crew_buffs(r, mine)) return false;
        if (!read_crew_buffs(r, pet)) return false;
        if (!r.empty()) return false;
        buffs = std::move(mine);
        pet_buffs = std::move(pet);
        return true;
    } catch (...) {
        return false;
    }
}

CrewActors::CrewActors(net::actors::Bus& bus, Hooks hooks) : bus_(bus), hooks_(std::move(hooks)) {
    bus_.add_mailbox(std::string(kMailbox), [this](const net::actors::Envelope& e) { on_message(e); });
}

CrewActors::~CrewActors() { bus_.remove_mailbox(std::string(kMailbox)); }

bool CrewActors::supported() const { return bus_.networked(); }

bool CrewActors::ci_equals(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](unsigned char x, unsigned char y) {
               return std::tolower(x) == std::tolower(y);
           });
}

std::string CrewActors::lower_ascii(std::string_view s) {
    std::string out(s);
    for (char& ch : out) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return out;
}

bool CrewActors::server_matches(std::string_view a_srv, std::string_view a_prof, std::string_view b_srv,
                                std::string_view b_prof) {
    if (!a_srv.empty() && !b_srv.empty() && ci_equals(a_srv, b_srv)) return true;
    if (!a_prof.empty() && !b_prof.empty() && ci_equals(a_prof, b_prof)) return true;
    // Viewer connections initialized from a DriveObserveFile put `profile` into `char_view_.server_name`.
    if (!a_srv.empty() && !b_prof.empty() && ci_equals(a_srv, b_prof)) return true;
    if (!a_prof.empty() && !b_srv.empty() && ci_equals(a_prof, b_srv)) return true;
    return false;
}

void CrewActors::tick(net::GameConnection* conn, std::string_view server, std::string_view server_profile,
                      std::chrono::steady_clock::time_point now) {
    last_conn_ = conn;
    const bool publish = conn && conn->in_zone() && !conn->observing() && !conn->character_name().empty();
    bool tasks_changed = false;
    bool inv_changed = false;
    bool status_changed = false;
    bool buffs_changed = false;
    bool identity_changed = false;

    if (!publish) {
        if (self_.active) {
            self_ = {};
            identity_changed = true;
            ++ui_tasks_rev_;
            ++ui_inventory_rev_;
            ++ui_status_rev_;
            ++ui_buffs_rev_;
        }
    } else {
        const std::string& ch = conn->character_name();
        const std::uint64_t raw_t = conn->tasks().revision;
        const std::uint64_t raw_i = conn->inventory().revision();
        const bool same_char = self_.active && ci_equals(self_.character, ch) && ci_equals(self_.server, server) &&
                               ci_equals(self_.server_profile, server_profile);
        if (!same_char) {
            self_.active = true;
            self_.character = ch;
            self_.server = std::string(server);
            self_.server_profile = std::string(server_profile);
            self_.raw_tasks_rev = raw_t;
            self_.raw_inv_rev = raw_i;
            self_.tasks_rev = std::max<std::uint32_t>(self_.tasks_rev + 1, 1);
            self_.inv_rev = std::max<std::uint32_t>(self_.inv_rev + 1, 1);
            self_.status_rev = std::max<std::uint32_t>(self_.status_rev + 1, 1);
            self_.buffs_rev = std::max<std::uint32_t>(self_.buffs_rev + 1, 1);
            self_.tasks = snapshot_tasks(*conn);
            self_.inventory = snapshot_inventory(*conn);
            self_.status = snapshot_status(*conn, hooks_.nav ? hooks_.nav() : nullptr);
            snapshot_buffs(*conn, self_.buffs, self_.pet_buffs);
            self_.last_hud_snapshot = now;
            tasks_changed = true;
            inv_changed = true;
            status_changed = true;
            buffs_changed = true;
            identity_changed = true;
            ++ui_tasks_rev_;
            ++ui_inventory_rev_;
            ++ui_status_rev_;
            ++ui_buffs_rev_;
        } else {
            if (raw_t != self_.raw_tasks_rev) {
                self_.raw_tasks_rev = raw_t;
                ++self_.tasks_rev;
                if (self_.tasks_rev == 0) self_.tasks_rev = 1;
                self_.tasks = snapshot_tasks(*conn);
                tasks_changed = true;
                ++ui_tasks_rev_;
            }
            if (raw_i != self_.raw_inv_rev) {
                self_.raw_inv_rev = raw_i;
                ++self_.inv_rev;
                if (self_.inv_rev == 0) self_.inv_rev = 1;
                self_.inventory = snapshot_inventory(*conn);
                inv_changed = true;
                ++ui_inventory_rev_;
            }
            // Vitals, position and buff tics have no revision of their own to ride: rebuild on the
            // throttle and push only when the snapshot actually differs.
            if (now - self_.last_hud_snapshot >= kHudSnapshotInterval) {
                self_.last_hud_snapshot = now;
                CrewStatus status = snapshot_status(*conn, hooks_.nav ? hooks_.nav() : nullptr);
                if (status != self_.status) {
                    self_.status = std::move(status);
                    ++self_.status_rev;
                    if (self_.status_rev == 0) self_.status_rev = 1;
                    status_changed = true;
                    ++ui_status_rev_;
                }
                std::vector<CrewBuff> buffs, pet_buffs;
                snapshot_buffs(*conn, buffs, pet_buffs);
                if (buffs != self_.buffs || pet_buffs != self_.pet_buffs) {
                    self_.buffs = std::move(buffs);
                    self_.pet_buffs = std::move(pet_buffs);
                    ++self_.buffs_rev;
                    if (self_.buffs_rev == 0) self_.buffs_rev = 1;
                    buffs_changed = true;
                    ++ui_buffs_rev_;
                }
            }
        }
    }

    const auto live_peers = bus_.peers();
    std::map<std::string, net::actors::Identity> live_by_uuid;
    for (const auto& p : live_peers)
        if (!p.uuid.empty()) live_by_uuid[p.uuid] = p;

    for (auto it = peers_.begin(); it != peers_.end();) {
        if (!live_by_uuid.contains(it->first)) {
            if (!it->second.tasks.empty() || it->second.have_tasks_rev > 0) ++ui_tasks_rev_;
            if (!it->second.character.empty() || !it->second.inventory.empty() || it->second.have_inv_rev > 0)
                ++ui_inventory_rev_;
            if (it->second.status.valid || it->second.have_status_rev > 0) ++ui_status_rev_;
            if (!it->second.buffs.empty() || !it->second.pet_buffs.empty() || it->second.have_buffs_rev > 0)
                ++ui_buffs_rev_;
            it = peers_.erase(it);
        } else {
            ++it;
        }
    }

    bool any_digest_needed = identity_changed;
    for (const auto& [uuid, id] : live_by_uuid) {
        auto [it, inserted] = peers_.try_emplace(uuid);
        PeerState& p = it->second;
        if (inserted) {
            p.uuid = uuid;
            p.character = id.character;
            p.key = lower_ascii(id.character);
            p.server = id.server;
            any_digest_needed = true;
            if (!p.character.empty()) {
                ++ui_inventory_rev_;
                ++ui_status_rev_;
                ++ui_buffs_rev_;
            }
        } else {
            if (p.character.empty() && !id.character.empty()) {
                p.character = id.character;
                p.key = lower_ascii(id.character);
                ++ui_inventory_rev_;
                ++ui_status_rev_;
                ++ui_buffs_rev_;
            }
            if (p.server.empty() && !id.server.empty()) p.server = id.server;
        }

        const bool same_srv = server_matches(server, server_profile, p.server, p.server_profile);
        if (same_srv && self_.active) {
            if (tasks_changed) send_tasks_snapshot(uuid);
            if (inv_changed) send_inventory_snapshot(uuid);
            if (status_changed) send_status_snapshot(uuid);
            if (buffs_changed) send_buffs_snapshot(uuid);
        }

        if (same_srv && !p.character.empty()) {
            const bool need_tasks =
                (p.announced_tasks_rev > 0 && p.have_tasks_rev != p.announced_tasks_rev) || p.have_tasks_rev == 0;
            const bool need_inv =
                (p.announced_inv_rev > 0 && p.have_inv_rev != p.announced_inv_rev) || p.have_inv_rev == 0;
            const bool need_status = (p.announced_status_rev > 0 && p.have_status_rev != p.announced_status_rev) ||
                                     p.have_status_rev == 0;
            const bool need_buffs =
                (p.announced_buffs_rev > 0 && p.have_buffs_rev != p.announced_buffs_rev) || p.have_buffs_rev == 0;
            const std::uint8_t want = static_cast<std::uint8_t>(
                (need_tasks ? kWantTasks : 0) | (need_inv ? kWantInventory : 0) | (need_status ? kWantStatus : 0) |
                (need_buffs ? kWantBuffs : 0));
            if (want != 0 && (p.last_request_sent.time_since_epoch().count() == 0 ||
                              now - p.last_request_sent >= kRequestCooldown)) {
                p.last_request_sent = now;
                send_request(uuid, want);
            }
        }
    }

    if (!live_by_uuid.empty() && (any_digest_needed || last_digest_broadcast_.time_since_epoch().count() == 0 ||
                                  now - last_digest_broadcast_ >= kDigestInterval)) {
        last_digest_broadcast_ = now;
        for (const auto& [uuid, _] : live_by_uuid) send_digest(uuid);
    }

    tick_pending_trade(publish ? conn : nullptr, now);
}

void CrewActors::send_digest(const std::string& target_uuid) {
    ByteWriter w;
    w.le(kWireVersion);
    w.le(static_cast<std::uint8_t>(MsgKind::Digest));
    write_str(w, self_.active ? self_.character : std::string_view{});
    write_str(w, self_.server);
    write_str(w, self_.server_profile);
    w.le(self_.active ? self_.tasks_rev : std::uint32_t{0});
    w.le(self_.active ? self_.inv_rev : std::uint32_t{0});
    // Appended after the original fields: a reader from before the status/buffs snapshots rejects the
    // longer digest (its trailing-bytes check) and still gets its snapshots by push and by request.
    w.le(self_.active ? self_.status_rev : std::uint32_t{0});
    w.le(self_.active ? self_.buffs_rev : std::uint32_t{0});
    net::actors::Address to;
    to.mailbox = std::string(kMailbox);
    to.uuid = target_uuid;
    bus_.post(std::string(kMailbox), to, bytes_to_payload(w.data()));
}

void CrewActors::send_request(const std::string& target_uuid, std::uint8_t want_flags) const {
    ByteWriter w;
    w.le(kWireVersion);
    w.le(static_cast<std::uint8_t>(MsgKind::Request));
    w.le(want_flags);
    net::actors::Address to;
    to.mailbox = std::string(kMailbox);
    to.uuid = target_uuid;
    bus_.post(std::string(kMailbox), to, bytes_to_payload(w.data()));
}

void CrewActors::send_tasks_snapshot(const std::string& target_uuid) const {
    if (!self_.active) return;
    const auto bytes =
        encode_crew_tasks_payload(self_.character, self_.server, self_.server_profile, self_.tasks_rev, self_.tasks);
    net::actors::Address to;
    to.mailbox = std::string(kMailbox);
    to.uuid = target_uuid;
    bus_.post(std::string(kMailbox), to, bytes_to_payload(bytes));
}

void CrewActors::send_inventory_snapshot(const std::string& target_uuid) const {
    if (!self_.active) return;
    const auto bytes = encode_crew_inventory_payload(self_.character, self_.server, self_.server_profile, self_.inv_rev,
                                                     self_.inventory);
    net::actors::Address to;
    to.mailbox = std::string(kMailbox);
    to.uuid = target_uuid;
    bus_.post(std::string(kMailbox), to, bytes_to_payload(bytes));
}

void CrewActors::send_status_snapshot(const std::string& target_uuid) const {
    if (!self_.active) return;
    const auto bytes = encode_crew_status_payload(self_.character, self_.server, self_.server_profile,
                                                  self_.status_rev, self_.status);
    net::actors::Address to;
    to.mailbox = std::string(kMailbox);
    to.uuid = target_uuid;
    bus_.post(std::string(kMailbox), to, bytes_to_payload(bytes));
}

void CrewActors::send_buffs_snapshot(const std::string& target_uuid) const {
    if (!self_.active) return;
    const auto bytes = encode_crew_buffs_payload(self_.character, self_.server, self_.server_profile, self_.buffs_rev,
                                                 self_.buffs, self_.pet_buffs);
    net::actors::Address to;
    to.mailbox = std::string(kMailbox);
    to.uuid = target_uuid;
    bus_.post(std::string(kMailbox), to, bytes_to_payload(bytes));
}

void CrewActors::send_trade_result(const std::string& target_uuid, std::string_view owner,
                                   std::string_view text) const {
    if (target_uuid.empty() || text.empty()) return;
    ByteWriter w;
    w.le(kWireVersion);
    w.le(static_cast<std::uint8_t>(MsgKind::TradeResult));
    write_str(w, owner);
    write_str(w, text);
    net::actors::Address to;
    to.mailbox = std::string(kMailbox);
    to.uuid = target_uuid;
    bus_.post(std::string(kMailbox), to, bytes_to_payload(w.data()));
}

void CrewActors::on_message(const net::actors::Envelope& e) {
    const std::string from_uuid = e.from.uuid.value_or("");
    if (from_uuid.empty() || e.from.uuid == bus_.self().uuid || !e.payload) return;
    const auto span = payload_to_bytes(*e.payload);
    try {
        ByteReader r(span);
        if (r.le<std::uint8_t>() != kWireVersion) return;
        const auto kind = static_cast<MsgKind>(r.le<std::uint8_t>());
        switch (kind) {
        case MsgKind::Digest: {
            const std::string ch = read_str(r);
            const std::string srv = read_str(r);
            const std::string prof = read_str(r);
            const std::uint32_t t_rev = r.le<std::uint32_t>();
            const std::uint32_t i_rev = r.le<std::uint32_t>();
            // The status/buffs revisions are appended; a digest from before them ends here.
            std::uint32_t s_rev = 0, b_rev = 0;
            if (!r.empty()) {
                s_rev = r.le<std::uint32_t>();
                b_rev = r.le<std::uint32_t>();
            }
            if (!r.empty()) return;
            PeerState& p = peers_[from_uuid];
            p.uuid = from_uuid;
            const bool char_changed = !ci_equals(p.character, ch);
            p.character = ch;
            p.key = lower_ascii(ch);
            p.server = srv;
            p.server_profile = prof;
            p.announced_tasks_rev = t_rev;
            p.announced_inv_rev = i_rev;
            p.announced_status_rev = s_rev;
            p.announced_buffs_rev = b_rev;
            if (ch.empty() || char_changed) {
                p.have_tasks_rev = 0;
                p.have_inv_rev = 0;
                p.have_status_rev = 0;
                p.have_buffs_rev = 0;
                p.tasks.clear();
                p.inventory.clear();
                p.status = {};
                p.buffs.clear();
                p.pet_buffs.clear();
                ++ui_tasks_rev_;
                ++ui_inventory_rev_;
                ++ui_status_rev_;
                ++ui_buffs_rev_;
            }
            break;
        }
        case MsgKind::Request: {
            const std::uint8_t want = r.le<std::uint8_t>();
            if (!r.empty() || !self_.active) return;
            if ((want & kWantTasks) != 0) send_tasks_snapshot(from_uuid);
            if ((want & kWantInventory) != 0) send_inventory_snapshot(from_uuid);
            if ((want & kWantStatus) != 0) send_status_snapshot(from_uuid);
            if ((want & kWantBuffs) != 0) send_buffs_snapshot(from_uuid);
            break;
        }
        case MsgKind::TasksSnapshot: {
            std::string ch, srv, prof;
            std::uint32_t rev = 0;
            std::vector<CrewTask> tasks;
            if (!decode_crew_tasks_payload(span, ch, srv, prof, rev, tasks)) return;
            PeerState& p = peers_[from_uuid];
            p.uuid = from_uuid;
            if (!ch.empty()) {
                p.character = std::move(ch);
                p.key = lower_ascii(p.character);
            }
            if (!srv.empty()) p.server = std::move(srv);
            if (!prof.empty()) p.server_profile = std::move(prof);
            p.announced_tasks_rev = rev;
            p.have_tasks_rev = rev;
            p.tasks = std::move(tasks);
            ++ui_tasks_rev_;
            break;
        }
        case MsgKind::InventorySnapshot: {
            std::string ch, srv, prof;
            std::uint32_t rev = 0;
            std::vector<CrewInventoryItem> rows;
            if (!decode_crew_inventory_payload(span, ch, srv, prof, rev, rows)) return;
            PeerState& p = peers_[from_uuid];
            p.uuid = from_uuid;
            if (!ch.empty()) {
                p.character = std::move(ch);
                p.key = lower_ascii(p.character);
            }
            if (!srv.empty()) p.server = std::move(srv);
            if (!prof.empty()) p.server_profile = std::move(prof);
            p.announced_inv_rev = rev;
            p.have_inv_rev = rev;
            p.inventory = std::move(rows);
            ++ui_inventory_rev_;
            break;
        }
        case MsgKind::StatusSnapshot: {
            std::string ch, srv, prof;
            std::uint32_t rev = 0;
            CrewStatus status;
            if (!decode_crew_status_payload(span, ch, srv, prof, rev, status)) return;
            PeerState& p = peers_[from_uuid];
            p.uuid = from_uuid;
            if (!ch.empty()) {
                p.character = std::move(ch);
                p.key = lower_ascii(p.character);
            }
            if (!srv.empty()) p.server = std::move(srv);
            if (!prof.empty()) p.server_profile = std::move(prof);
            p.announced_status_rev = rev;
            p.have_status_rev = rev;
            p.status = std::move(status);
            ++ui_status_rev_;
            break;
        }
        case MsgKind::BuffsSnapshot: {
            std::string ch, srv, prof;
            std::uint32_t rev = 0;
            std::vector<CrewBuff> buffs, pet_buffs;
            if (!decode_crew_buffs_payload(span, ch, srv, prof, rev, buffs, pet_buffs)) return;
            PeerState& p = peers_[from_uuid];
            p.uuid = from_uuid;
            if (!ch.empty()) {
                p.character = std::move(ch);
                p.key = lower_ascii(p.character);
            }
            if (!srv.empty()) p.server = std::move(srv);
            if (!prof.empty()) p.server_profile = std::move(prof);
            p.announced_buffs_rev = rev;
            p.have_buffs_rev = rev;
            p.buffs = std::move(buffs);
            p.pet_buffs = std::move(pet_buffs);
            ++ui_buffs_rev_;
            break;
        }
        case MsgKind::TradeRequest: {
            const std::string owner = read_str(r);
            const std::int32_t slot = r.le<std::int32_t>();
            const std::int32_t sub = r.le<std::int32_t>();
            const std::uint32_t item_id = r.le<std::uint32_t>();
            const std::string target = read_str(r);
            const std::string item_name = read_str(r);
            if (!r.empty()) return;
            if (!self_.active || !last_conn_ || !ci_equals(self_.character, owner)) {
                send_trade_result(from_uuid, owner, "character not online here");
                return;
            }
            start_local_trade(last_conn_, slot, sub, item_id, target, item_name, from_uuid,
                              std::chrono::steady_clock::now());
            break;
        }
        case MsgKind::TradeResult: {
            const std::string owner = read_str(r);
            const std::string text = read_str(r);
            if (!r.empty() || text.empty()) return;
            const std::string msg = owner.empty() ? text : std::format("[{}] {}", owner, text);
            if (hooks_.relay_chat) hooks_.relay_chat(msg);
            else if (last_conn_ && !last_conn_->observing()) last_conn_->ui_tell_message(msg);
            break;
        }
        }
    } catch (...) {
    }
}

std::vector<CrewTaskPeer> CrewActors::tasks_for(std::string_view self_character, std::string_view server,
                                                std::string_view server_profile) const {
    std::map<std::string, CrewTaskPeer> dedup;
    auto consider = [&](const std::string& key, const std::string& name, std::uint32_t rev,
                        const std::vector<CrewTask>& tasks) {
        if (key.empty() || rev == 0 || ci_equals(name, self_character)) return;
        auto it = dedup.find(key);
        if (it == dedup.end() || rev > it->second.revision) {
            dedup[key] = CrewTaskPeer{key, name, rev, tasks};
        }
    };
    if (self_.active && server_matches(server, server_profile, self_.server, self_.server_profile)) {
        consider(lower_ascii(self_.character), self_.character, self_.tasks_rev, self_.tasks);
    }
    for (const auto& [_, p] : peers_) {
        if (!server_matches(server, server_profile, p.server, p.server_profile)) continue;
        consider(p.key, p.character, p.have_tasks_rev, p.tasks);
    }
    std::vector<CrewTaskPeer> out;
    out.reserve(dedup.size());
    for (auto& [_, peer] : dedup) out.push_back(std::move(peer));
    std::sort(out.begin(), out.end(), [](const CrewTaskPeer& a, const CrewTaskPeer& b) { return a.name < b.name; });
    return out;
}

std::vector<CrewInventoryPeer> CrewActors::inventory_for(std::string_view self_character, std::string_view server,
                                                         std::string_view server_profile) const {
    std::map<std::string, CrewInventoryPeer> dedup;
    auto consider = [&](const std::string& key, const std::string& name, std::uint32_t rev,
                        const std::vector<CrewInventoryItem>& rows) {
        if (key.empty() || ci_equals(name, self_character)) return;
        auto it = dedup.find(key);
        if (it == dedup.end() || (rev > 0 && (it->second.revision == 0 || rev > it->second.revision))) {
            dedup[key] = CrewInventoryPeer{key, name, rev, rows};
        }
    };
    if (self_.active && server_matches(server, server_profile, self_.server, self_.server_profile)) {
        consider(lower_ascii(self_.character), self_.character, self_.inv_rev, self_.inventory);
    }
    for (const auto& [_, p] : peers_) {
        if (!server_matches(server, server_profile, p.server, p.server_profile)) continue;
        consider(p.key, p.character, p.have_inv_rev, p.inventory);
    }
    std::vector<CrewInventoryPeer> out;
    out.reserve(dedup.size());
    for (auto& [_, peer] : dedup) out.push_back(std::move(peer));
    std::sort(out.begin(), out.end(),
              [](const CrewInventoryPeer& a, const CrewInventoryPeer& b) { return a.name < b.name; });
    return out;
}

std::vector<CrewStatusPeer> CrewActors::status_for(std::string_view self_character, std::string_view server,
                                                   std::string_view server_profile) const {
    std::map<std::string, CrewStatusPeer> dedup;
    auto consider = [&](const std::string& key, const std::string& name, std::uint32_t rev,
                        const CrewStatus& status) {
        if (key.empty() || ci_equals(name, self_character)) return;
        auto it = dedup.find(key);
        if (it == dedup.end() || (rev > 0 && (it->second.revision == 0 || rev > it->second.revision))) {
            dedup[key] = CrewStatusPeer{key, name, rev, status};
        }
    };
    if (self_.active && server_matches(server, server_profile, self_.server, self_.server_profile)) {
        consider(lower_ascii(self_.character), self_.character, self_.status_rev, self_.status);
    }
    for (const auto& [_, p] : peers_) {
        if (!server_matches(server, server_profile, p.server, p.server_profile)) continue;
        consider(p.key, p.character, p.have_status_rev, p.status);
    }
    std::vector<CrewStatusPeer> out;
    out.reserve(dedup.size());
    for (auto& [_, peer] : dedup) out.push_back(std::move(peer));
    std::sort(out.begin(), out.end(),
              [](const CrewStatusPeer& a, const CrewStatusPeer& b) { return a.name < b.name; });
    return out;
}

std::vector<CrewBuffPeer> CrewActors::buffs_for(std::string_view self_character, std::string_view server,
                                                std::string_view server_profile) const {
    std::map<std::string, CrewBuffPeer> dedup;
    auto consider = [&](const std::string& key, const std::string& name, std::uint32_t rev,
                        const std::vector<CrewBuff>& buffs, const std::vector<CrewBuff>& pet_buffs) {
        if (key.empty() || ci_equals(name, self_character)) return;
        auto it = dedup.find(key);
        if (it == dedup.end() || (rev > 0 && (it->second.revision == 0 || rev > it->second.revision))) {
            dedup[key] = CrewBuffPeer{key, name, rev, buffs, pet_buffs};
        }
    };
    if (self_.active && server_matches(server, server_profile, self_.server, self_.server_profile)) {
        consider(lower_ascii(self_.character), self_.character, self_.buffs_rev, self_.buffs, self_.pet_buffs);
    }
    for (const auto& [_, p] : peers_) {
        if (!server_matches(server, server_profile, p.server, p.server_profile)) continue;
        consider(p.key, p.character, p.have_buffs_rev, p.buffs, p.pet_buffs);
    }
    std::vector<CrewBuffPeer> out;
    out.reserve(dedup.size());
    for (auto& [_, peer] : dedup) out.push_back(std::move(peer));
    std::sort(out.begin(), out.end(), [](const CrewBuffPeer& a, const CrewBuffPeer& b) { return a.name < b.name; });
    return out;
}

bool CrewActors::request_trade(std::string_view owner, int slot, int sub, std::uint32_t item_id, std::string_view target,
                               std::string_view item_name, std::string_view self_server, std::string_view self_profile) {
    if (!valid_trade_name(owner) || !valid_trade_name(target) || slot < 0 || slot > 33 || sub < -1 || sub > 255 ||
        item_id == 0 || item_name.size() > 63 || item_name.find_first_of("\r\n") != std::string_view::npos)
        return false;

    if (self_.active && last_conn_ && ci_equals(self_.character, owner)) {
        start_local_trade(last_conn_, slot, sub, item_id, target, item_name, "", std::chrono::steady_clock::now());
        return true;
    }

    std::string target_uuid;
    for (const auto& [uuid, p] : peers_) {
        if (ci_equals(p.character, owner) && server_matches(self_server, self_profile, p.server, p.server_profile)) {
            target_uuid = uuid;
            break;
        }
    }
    if (target_uuid.empty()) return false;

    ByteWriter w;
    w.le(kWireVersion);
    w.le(static_cast<std::uint8_t>(MsgKind::TradeRequest));
    write_str(w, owner);
    w.le<std::int32_t>(slot);
    w.le<std::int32_t>(sub);
    w.le(item_id);
    write_str(w, target);
    write_str(w, item_name);
    net::actors::Address to;
    to.mailbox = std::string(kMailbox);
    to.uuid = target_uuid;
    bus_.post(std::string(kMailbox), to, bytes_to_payload(w.data()));
    return true;
}

void CrewActors::start_local_trade(net::GameConnection* conn, int slot, int sub, std::uint32_t item_id,
                                   std::string_view target, std::string_view item_name,
                                   const std::string& requester_uuid, std::chrono::steady_clock::time_point now) {
    if (!conn || !conn->in_zone()) {
        send_trade_result(requester_uuid, self_.character, "failed: not in a zone");
        return;
    }
    // If an add-on plugin (e.g. Sentinel's TradeGiver) registered /crewtradeask, let it walk and coordinate AutoAccept.
    if (hooks_.run_command) {
        std::string line = std::format("/crewtradeask {} {} {} {} {} {}", conn->character_name(), slot, sub, item_id,
                                       target, item_name);
        if (hooks_.run_command(line)) return;
    }
    if (trade_.active || conn->crew_trade_active()) {
        send_trade_result(requester_uuid, conn->character_name(), "already trading; try again in a moment");
        return;
    }
    trade_ = PendingTrade{};
    trade_.active = true;
    trade_.state = 1;
    trade_.slot = slot;
    trade_.sub = sub;
    trade_.item_id = item_id;
    trade_.target = std::string(target);
    trade_.item_name = std::string(item_name);
    trade_.requester_uuid = requester_uuid;
    trade_.started = now;
    tick_pending_trade(conn, now);
}

void CrewActors::tick_pending_trade(net::GameConnection* conn, std::chrono::steady_clock::time_point now) {
    if (!trade_.active) return;
    if (!conn || !conn->in_zone()) {
        send_trade_result(trade_.requester_uuid, self_.character, "failed: left the zone");
        trade_ = {};
        return;
    }
    auto finish = [&](std::string_view result) {
        const std::string owner = conn->character_name();
        const std::string req = trade_.requester_uuid;
        trade_ = {};
        if (!req.empty()) send_trade_result(req, owner, result);
        else if (hooks_.relay_chat) hooks_.relay_chat(std::format("[{}] {}", owner, result));
    };

    if (trade_.last_tick.time_since_epoch().count() != 0 && now - trade_.last_tick < kTradeTickInterval) return;
    trade_.last_tick = now;
    if (now - trade_.started > kTradeWalkTimeout) {
        if (trade_.nav_issued)
            if (nav::NavControl* nav = hooks_.nav ? hooks_.nav() : nullptr) nav->stop("crew trade timed out");
        finish("timed out");
        return;
    }
    if (trade_.state == 1) {
        const game::Spawn* target_sp = nullptr;
        for (const auto& [id, sp] : conn->world().spawns) {
            if (id == conn->world().player_id || sp.is_npc || sp.is_corpse) continue;
            if (ci_equals(game::display_name(sp.name), trade_.target)) {
                target_sp = &sp;
                break;
            }
        }
        if (!target_sp) {
            finish(trade_.target + " is not in this zone");
            return;
        }
        const game::Spawn* me = conn->world().player();
        const float dist = me ? glm::distance(me->position, target_sp->position) : 9999.0f;
        if (dist < target_sp->heights.avatar_height + kCrewTradeReach) {
            if (trade_.nav_issued)
                if (nav::NavControl* nav = hooks_.nav ? hooks_.nav() : nullptr) nav->stop("crew trade arrived");
            const std::string err = conn->start_crew_trade(
                net::ItemSlot::possessions(static_cast<std::int16_t>(trade_.slot),
                                           static_cast<std::int16_t>(trade_.sub)),
                trade_.target);
            if (!err.empty()) {
                finish(err);
                return;
            }
            trade_.state = 2;
            return;
        }
        if (!trade_.nav_issued) {
            nav::NavControl* nav = hooks_.nav ? hooks_.nav() : nullptr;
            if (!nav) {
                finish("too far from " + trade_.target + " to trade (navigation unavailable)");
                return;
            }
            const std::string err = nav->go_to_spawn(target_sp->id, 12.0f);
            if (!err.empty()) {
                finish(err);
                return;
            }
            trade_.nav_issued = true;
        }
        return;
    }
    if (trade_.state == 2 && !conn->crew_trade_active()) {
        finish(conn->crew_trade_result().empty() ? "trade finished" : conn->crew_trade_result());
    }
}

} // namespace hailstone::app
