#pragma once

// Keeps the client's continuous SkyClock aligned with the active GameConnection's advancing time of day,
// across new OP_TimeOfDay packets and connection switches (e.g. observing/controlling a crew member and returning).

#include <cstdint>

#include "game/sky_clock.h"
#include "net/game_connection.h"

namespace hailstone::app {

class SkyClockSync {
public:
    // Updates `clock` from `conn->current_time_of_day()` whenever `conn` changes or receives a new OP_TimeOfDay
    // packet. Returns true when `clock` was seeded from a valid time.
    bool update(const net::GameConnection* conn, game::SkyClock& clock, double now_seconds) {
        if (!conn) {
            if (conn_id_ != 0 || time_serial_ != 0) {
                conn_id_ = 0;
                time_serial_ = 0;
                clock = {};
            }
            return false;
        }
        const std::uint64_t id = conn->connection_id();
        const std::uint64_t serial = conn->time_of_day_serial();
        if (id == conn_id_ && serial == time_serial_) return false;
        double subminute_s = 0.0;
        const auto tod = conn->current_time_of_day(&subminute_s);
        conn_id_ = id;
        time_serial_ = tod ? serial : 0;
        if (!tod) {
            clock = {};
            return false;
        }
        clock.set(tod->hour, tod->minute, now_seconds - subminute_s, tod->day, tod->month);
        return true;
    }

private:
    std::uint64_t conn_id_ = 0;
    std::uint64_t time_serial_ = 0;
};

} // namespace hailstone::app
