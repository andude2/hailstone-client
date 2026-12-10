#pragma once

// Same-zone moves, cross-zone teleports, and server motion corrections for a parked connection when the graphical
// client is viewing or driving another character in the crew. No physics body or zone scene is attached while parked.

#include <cstdint>
#include <functional>
#include <optional>

#include <glm/vec3.hpp>

#include "core/log.h"
#include "game/zoning.h"
#include "net/game_connection.h"

namespace hailstone::app {

struct ParkedTeleportResult {
    bool handled = false;
    bool local = false;
    std::optional<game::MoveToZoneCall> move_to_zone;
};

inline ParkedTeleportResult apply_parked_teleport(
    net::GameConnection& conn, const game::TeleportBArgs& args,
    const std::function<std::optional<float>(const glm::vec3&)>& floor_below, const char* what) {
    game::TeleportBPlayer p;
    const glm::vec3 pos = conn.player_position();
    p.x = pos.x;
    p.y = pos.y;
    p.z = pos.z;
    p.heading = conn.player_heading();
    p.stand_state = conn.player_status().stand_state;
    p.zone = static_cast<std::int32_t>(conn.current_zone_dword());
    if (const game::Spawn* me = conn.world().player()) p.race = static_cast<std::int32_t>(me->race);

    ParkedTeleportResult out;
    game::TeleportBHooks b;
    b.send_client_update = [&] { conn.send_position_now(); };
    b.position_sample = [&](int kind) {
        if (kind != game::kPositionUpdate) conn.record_position_sample(static_cast<std::uint32_t>(kind));
    };
    b.save_physics = [] {};
    b.floor_height = [&](float fx, float fy, float fz, int) -> double {
        out.local = true;
        auto f = floor_below ? floor_below({fx, fy, fz}) : std::nullopt;
        return f ? static_cast<double>(*f) : static_cast<double>(game::kNoFloor);
    };
    b.update_actor = [] {};
    b.find_person_request = [&] { conn.find_person_request(); };
    b.rewind_reset = [] {};
    b.move_to_zone = [&](const game::MoveToZoneCall& m) {
        out.move_to_zone = m;
        conn.move_to_zone(m);
    };

    out.handled = game::do_teleport_b(p, args, 5, b);
    if (out.handled && out.local) {
        conn.set_player_motion({p.x, p.y, p.z}, p.heading, glm::vec3(0.0f), false);
        log::info("crew: parked {} {}: moved within the zone to ({:.1f}, {:.1f}, {:.1f})", conn.character_name(), what,
                  p.x, p.y, p.z);
    } else if (out.handled && out.move_to_zone) {
        log::info("crew: parked {} {}: zoning to {:#x} ({:.1f}, {:.1f}, {:.1f})", conn.character_name(), what,
                  static_cast<std::uint32_t>(out.move_to_zone->zone), out.move_to_zone->x, out.move_to_zone->y,
                  out.move_to_zone->z);
    }
    return out;
}

inline bool apply_parked_motion_correction(
    net::GameConnection& conn, const std::function<std::optional<float>(const glm::vec3&)>& floor_below) {
    auto correction = conn.take_server_motion_correction();
    if (!correction) return false;
    glm::vec3 center = correction->position.value_or(conn.player_position());
    if (correction->position && correction->settle_on_ground && floor_below) {
        if (auto floor = floor_below(center)) {
            const game::Spawn* me = conn.world().player();
            const float eye = me ? me->heights.avatar_height : 0.0f;
            center.z = *floor + eye;
        }
    }
    const float heading = correction->heading.value_or(conn.player_heading());
    conn.set_player_motion(center, heading, glm::vec3(0.0f), false);
    if (correction->position && correction->settle_on_ground)
        conn.record_position_sample(game::kPositionTeleport, &center);
    return true;
}

} // namespace hailstone::app
