#pragma once

// Native crew task, inventory, and trade-request coordination over net::actors::Bus (docs/plugins.md "Actors").
// Both hailstone and hailstone_headless run this inside app::Automation whenever actors.network is enabled, so
// connected clients on this machine share live journals and worn/carried inventories without extra plugins or scripts.

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hailstone::game {
struct Task;
struct TaskWindowRow;
}

namespace hailstone::nav {
class NavControl;
}

namespace hailstone::net {
class GameConnection;
struct Item;
struct ItemSlot;
namespace actors {
class Bus;
struct Envelope;
struct Identity;
} // namespace actors
} // namespace hailstone::net

namespace hailstone::app {

struct CrewTaskObjective {
    std::uint32_t activity_id = 0;
    std::uint32_t group = 0;
    bool hidden = false;
    bool done = false;
    bool optional = false;
    bool separator = false;
    std::int32_t count = 0;
    std::int32_t goal = 0;
    std::string text;
    std::string status;
    std::string zone;
};

struct CrewTask {
    std::uint32_t id = 0;
    std::uint8_t type = 0;
    std::uint32_t duration = 0;
    std::uint32_t left = 0;
    std::string title;
    std::uint16_t members = 0;
    std::string leader;
    std::vector<CrewTaskObjective> objectives;
};

struct CrewTaskPeer {
    std::string key;  // lowercase character name
    std::string name; // display character name
    std::uint32_t revision = 0;
    std::vector<CrewTask> tasks;
};

struct CrewInventoryStat {
    std::string key;
    double value = 0.0;
};

struct CrewInventoryItem {
    std::int16_t slot = 0;
    std::int16_t sub = -1;
    std::uint32_t id = 0;
    std::uint32_t icon = 0;
    std::int32_t count = 1;
    std::int32_t stack_size = 1;
    std::int32_t ac = 0;
    std::int32_t hp = 0;
    std::int32_t mana = 0;
    std::uint32_t value = 0;
    std::uint32_t tribute = 0;
    std::uint16_t weight_tenths = 0;
    std::uint8_t bag_slots = 0;
    std::uint8_t req_level = 0;
    std::uint8_t rec_level = 0;
    bool magic = false;
    bool lore = false;
    bool no_trade = false;
    bool temporary = false;
    bool attuned = false;
    bool sellable = false;
    bool tradeskill = false;
    bool augment = false;
    bool no_destroy = false;
    bool collectible = false;
    bool stackable = false;
    std::string category;
    std::string name;
    std::string augs;
    std::vector<CrewInventoryStat> stats;
};

struct CrewInventoryPeer {
    std::string key;  // lowercase character name
    std::string name; // display character name
    std::uint32_t revision = 0; // 0 when peer is live on the mesh without a snapshot yet
    std::vector<CrewInventoryItem> rows;
};

// Binary wire codecs for the "hs:crew" actor mailbox (bounds-checked with core::ByteReader).
std::vector<std::byte> encode_crew_tasks_payload(std::string_view character, std::string_view server,
                                                 std::string_view server_profile, std::uint32_t revision,
                                                 const std::vector<CrewTask>& tasks);
bool decode_crew_tasks_payload(std::span<const std::byte> data, std::string& character, std::string& server,
                               std::string& server_profile, std::uint32_t& revision, std::vector<CrewTask>& tasks);

std::vector<std::byte> encode_crew_inventory_payload(std::string_view character, std::string_view server,
                                                     std::string_view server_profile, std::uint32_t revision,
                                                     const std::vector<CrewInventoryItem>& rows);
bool decode_crew_inventory_payload(std::span<const std::byte> data, std::string& character, std::string& server,
                                   std::string& server_profile, std::uint32_t& revision,
                                   std::vector<CrewInventoryItem>& rows);

class CrewActors {
public:
    static constexpr std::string_view kMailbox = "hs:crew";

    struct Hooks {
        std::function<bool(std::string_view line)> run_command;
        std::function<nav::NavControl*()> nav;
        std::function<void(std::string_view text)> relay_chat;
    };

    explicit CrewActors(net::actors::Bus& bus, Hooks hooks = {});
    ~CrewActors();

    CrewActors(const CrewActors&) = delete;
    CrewActors& operator=(const CrewActors&) = delete;

    // Called once per frame after bus.process() with the Automation's real (non-mirror) connection.
    void tick(net::GameConnection* conn, std::string_view server, std::string_view server_profile,
              std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());

    bool supported() const;
    std::uint32_t tasks_revision() const { return ui_tasks_rev_; }
    std::uint32_t inventory_revision() const { return ui_inventory_rev_; }

    // Crew snapshots visible to the currently viewed character (filtering out `self_character` and matching server).
    // Note: when viewing a headless character while another character is parked on this host, the parked character
    // appears as a crew peer here alongside remote mesh peers.
    std::vector<CrewTaskPeer> tasks_for(std::string_view self_character, std::string_view server,
                                        std::string_view server_profile) const;
    std::vector<CrewInventoryPeer> inventory_for(std::string_view self_character, std::string_view server,
                                                 std::string_view server_profile) const;

    // Asks `owner` (locally if `owner` matches the Automation connection, else via the mesh) to trade `(slot, sub)`
    // with `item_id` to `target`.
    bool request_trade(std::string_view owner, int slot, int sub, std::uint32_t item_id, std::string_view target,
                       std::string_view item_name, std::string_view self_server, std::string_view self_profile);

private:
    struct SelfState {
        bool active = false;
        std::string character;
        std::string server;
        std::string server_profile;
        std::uint64_t raw_tasks_rev = 0;
        std::uint64_t raw_inv_rev = 0;
        std::uint32_t tasks_rev = 0;
        std::uint32_t inv_rev = 0;
        std::vector<CrewTask> tasks;
        std::vector<CrewInventoryItem> inventory;
    };

    struct PeerState {
        std::string uuid;
        std::string character;
        std::string key;
        std::string server;
        std::string server_profile;
        std::uint32_t announced_tasks_rev = 0;
        std::uint32_t announced_inv_rev = 0;
        std::uint32_t have_tasks_rev = 0;
        std::uint32_t have_inv_rev = 0;
        std::chrono::steady_clock::time_point last_digest_sent{};
        std::chrono::steady_clock::time_point last_request_sent{};
        std::vector<CrewTask> tasks;
        std::vector<CrewInventoryItem> inventory;
    };

    struct PendingTrade {
        bool active = false;
        int state = 0; // 1 walking to target, 2 waiting on GameConnection::crew_trade
        int slot = -1;
        int sub = -1;
        std::uint32_t item_id = 0;
        std::string target;
        std::string item_name;
        std::string requester_uuid;
        bool nav_issued = false;
        std::chrono::steady_clock::time_point started{};
        std::chrono::steady_clock::time_point last_tick{};
    };

    void on_message(const net::actors::Envelope& e);
    void send_digest(const std::string& target_uuid);
    void send_tasks_snapshot(const std::string& target_uuid) const;
    void send_inventory_snapshot(const std::string& target_uuid) const;
    void send_request(const std::string& target_uuid, std::uint8_t want_flags) const;
    void send_trade_result(const std::string& target_uuid, std::string_view owner, std::string_view text) const;
    void start_local_trade(net::GameConnection* conn, int slot, int sub, std::uint32_t item_id,
                           std::string_view target, std::string_view item_name, const std::string& requester_uuid,
                           std::chrono::steady_clock::time_point now);
    void tick_pending_trade(net::GameConnection* conn, std::chrono::steady_clock::time_point now);

    static bool server_matches(std::string_view a_srv, std::string_view a_prof, std::string_view b_srv,
                               std::string_view b_prof);
    static bool ci_equals(std::string_view a, std::string_view b);
    static std::string lower_ascii(std::string_view s);

    net::actors::Bus& bus_;
    Hooks hooks_;
    net::GameConnection* last_conn_ = nullptr;
    SelfState self_;
    std::map<std::string, PeerState> peers_; // keyed by mesh peer uuid
    std::chrono::steady_clock::time_point last_digest_broadcast_{};
    std::uint32_t ui_tasks_rev_ = 1;
    std::uint32_t ui_inventory_rev_ = 1;
    PendingTrade trade_;
};

} // namespace hailstone::app
