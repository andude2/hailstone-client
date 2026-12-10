// OP_RequestClientZoneChange goes to DoTeleportB (CEverQuest::HandleWorldMessage @0x4d13cd) when the app gives the
// connection a teleport handler: a #goto in the player's own zone moves the player instead of zoning.
#include <doctest/doctest.h>

#include "app/parked_teleport.h"
#include "core/byte_io.h"
#include "net/movement_packets.h"
#include "net/packet_io.h"
#include "net/zone_packets.h"
#include "mq_test_world.h"

using namespace hailstone;

TEST_CASE("OP_RequestClientZoneChange hands DoTeleportB the zone dword, world x / y, z, heading, type and +4") {
    mq_test::World w("hailstone_zone_change_request_test");
    net::GameConnection& c = *w.conn;
    std::optional<game::TeleportBArgs> got;
    c.set_teleport_handler([&](const game::TeleportBArgs& a) { got = a; });

    ByteWriter b;
    b.le<std::uint16_t>(1);            // zone
    b.le<std::uint16_t>(2);            // instance
    b.le<std::uint32_t>(0xffffffffu);  // +4
    b.f32(-186.0f);                    // y (the server's)
    b.f32(-371.0f);                    // x
    b.f32(4.0f);
    b.f32(128.0f);
    b.le<std::uint32_t>(1);            // type
    for (int i = 0; i < 144 / 4 + 1; ++i) b.le<std::uint32_t>(0);
    c.receive_zone_packet_for_test(net::make_packet(net::Op::RequestClientZoneChange, std::move(b)));

    REQUIRE(got);
    CHECK(got->zone == (1 | (2 << 16)));
    CHECK(got->x == doctest::Approx(-186.0f)); // world x is the server's y
    CHECK(got->y == doctest::Approx(-371.0f));
    CHECK(got->z == doctest::Approx(4.0f));
    CHECK(got->heading == doctest::Approx(128.0f));
    CHECK(got->reason == 1);
    CHECK(got->arg8 == -1);
}

TEST_CASE("The zone dword carries the player profile's instance: a summon inside an instance moves, not zones") {
    mq_test::World w("hailstone_zone_change_instance_test");
    net::GameConnection& c = *w.conn;
    // OP_NewZone as stock EQEmu sends it: the zone id, the instance left at 0.
    ByteWriter nz;
    for (std::size_t i = 0; i < 852; ++i) nz.le<std::uint8_t>(0);
    nz.le<std::uint16_t>(89); // zone id
    nz.le<std::uint16_t>(0);  // instance
    while (nz.data().size() < net::kNewZoneSize) nz.le<std::uint8_t>(0);
    c.receive_zone_packet_for_test(net::make_packet(net::Op::NewZone, std::move(nz)));
    REQUIRE(c.zone_id() == 89);
    CHECK(c.current_zone_dword() == 89u);
    // The profile says which instance (PlayerProfile zoneInstance).
    net::PlayerProfile pp;
    pp.zone_id = 89;
    pp.zone_instance = 968;
    c.set_profile_for_test(pp);
    CHECK(c.zone_instance() == 968);
    CHECK(c.current_zone_dword() == (89u | (968u << 16)));
    // A profile for another zone (left from before) does not count.
    pp.zone_id = 22;
    c.set_profile_for_test(pp);
    CHECK(c.current_zone_dword() == 89u);
}

TEST_CASE("OP_NewZone's suspend_buffs (+876) says whether the zone holds the suspendable buffs") {
    mq_test::World w("hailstone_zone_suspend_buffs_test");
    net::GameConnection& c = *w.conn;
    auto new_zone = [](std::uint32_t suspend) {
        ByteWriter nz;
        for (std::size_t i = 0; i < 852; ++i) nz.le<std::uint8_t>(0);
        nz.le<std::uint16_t>(202); // zone id
        nz.le<std::uint16_t>(0);
        while (nz.data().size() < 876) nz.le<std::uint8_t>(0);
        nz.le<std::uint32_t>(suspend);
        while (nz.data().size() < net::kNewZoneSize) nz.le<std::uint8_t>(0);
        return net::make_packet(net::Op::NewZone, std::move(nz));
    };
    CHECK_FALSE(c.spell_state().zone_suspends_buffs);
    c.receive_zone_packet_for_test(new_zone(1));
    CHECK(c.spell_state().zone_suspends_buffs);
    c.receive_zone_packet_for_test(new_zone(0));
    CHECK_FALSE(c.spell_state().zone_suspends_buffs);
}

TEST_CASE("A new connection has none of the app's hooks, even where the freed one was allocated") {
    // The app gives each connection its line of sight, teleport and slash-command hooks once, when the connection
    // has none (client_app_player.cpp): a test on the connection's address skipped a new one put where the old was.
    // This checks only the condition the app tests; the installation in ClientApp::update_player is not unit-tested
    // (ClientApp needs a window).
    mq_test::World w("hailstone_zone_change_request_hooks_test");
    CHECK_FALSE(w.conn->has_line_of_sight());
    w.conn->set_line_of_sight([](const glm::vec3&, const glm::vec3&) { return true; });
    CHECK(w.conn->has_line_of_sight());
    w.conn.reset();
    w.conn = std::make_unique<net::GameConnection>(*w.game, net::ConnectionOptions{});
    CHECK_FALSE(w.conn->has_line_of_sight());
}

TEST_CASE("OP_NewZone: a short name that is a path is not used for the zone's files") {
    // It names the zone's archives, map layers and navmesh cache (core/zone_name.h).
    mq_test::World w("hailstone_new_zone_name_test");
    net::GameConnection& c = *w.conn;
    net::NewZone nz;
    nz.zone_long_name = "Nowhere";
    for (const char* bad : {"../../../EverQuest/spells_us", "/home/user/notes", "C:\\EQ\\spells_us", "nul"}) {
        nz.zone_short_name = bad;
        c.receive_zone_packet_for_test(net::encode(nz));
        CHECK(c.world().zone_short_name.empty());
        CHECK(c.take_zone_to_load() == std::optional<std::string>(""));
    }
    nz.zone_short_name = "qeynos2";
    c.receive_zone_packet_for_test(net::encode(nz));
    CHECK(c.world().zone_short_name == "qeynos2");
    CHECK(c.take_zone_to_load() == std::optional<std::string>("qeynos2"));
}

namespace {

net::AppPacket make_zone_change_request(std::uint16_t zone, std::uint16_t instance, std::uint32_t arg8,
                                        float server_y, float server_x, float server_z, float heading,
                                        std::uint32_t reason) {
    ByteWriter b;
    b.le<std::uint16_t>(zone);
    b.le<std::uint16_t>(instance);
    b.le<std::uint32_t>(arg8);
    b.f32(server_y);
    b.f32(server_x);
    b.f32(server_z);
    b.f32(heading);
    b.le<std::uint32_t>(reason);
    for (int i = 0; i < 144 / 4 + 1; ++i) b.le<std::uint32_t>(0);
    return net::make_packet(net::Op::RequestClientZoneChange, std::move(b));
}

void set_zone_and_instance(net::GameConnection& c, std::uint16_t zone_id, std::uint16_t instance_id,
                           float safe_x = 0.0f, float safe_y = 0.0f, float safe_z = 0.0f) {
    net::NewZone nz;
    nz.zone_short_name = "sebilis";
    nz.zone_long_name = "The Ruins of Sebilis";
    nz.zone_id = zone_id;
    nz.safe_x = safe_x;
    nz.safe_y = safe_y;
    nz.safe_z = safe_z;
    c.receive_zone_packet_for_test(net::encode(nz));
    net::PlayerProfile pp;
    pp.zone_id = zone_id;
    pp.zone_instance = instance_id;
    c.set_profile_for_test(pp);
}

} // namespace

TEST_CASE("Parked connection honours same-zone OP_RequestClientZoneChange (Call of the Hero) independently") {
    mq_test::World parked_world("hailstone_parked_same_zone_test");
    mq_test::World active_world("hailstone_active_view_same_zone_test");
    net::GameConnection& parked = *parked_world.conn;
    net::GameConnection& active = *active_world.conn;
    set_zone_and_instance(parked, 89, 968);
    active.set_player_motion({50.0f, 60.0f, 7.0f}, 40.0f, glm::vec3(0.0f), false);

    app::ParkedTeleportResult res;
    parked.set_teleport_handler([&](const game::TeleportBArgs& a) {
        res = app::apply_parked_teleport(
            parked, a, [](const glm::vec3&) -> std::optional<float> { return std::nullopt; }, "zone change request");
    });

    parked.receive_zone_packet_for_test(make_zone_change_request(89, 968, 0xffffffffu, -186.0f, -371.0f, 4.0f, 128.0f, 1));
    CHECK(res.handled);
    CHECK(res.local);
    CHECK_FALSE(res.move_to_zone);
    CHECK(parked.player_position().x == doctest::Approx(-186.0f));
    CHECK(parked.player_position().y == doctest::Approx(-371.0f));
    CHECK(parked.player_position().z == doctest::Approx(4.0f));
    CHECK(parked.player_heading() == doctest::Approx(128.0f));
    REQUIRE(parked.world().player() != nullptr);
    CHECK(parked.world().player()->position.x == doctest::Approx(-186.0f));
    CHECK(parked.world().player()->position.y == doctest::Approx(-371.0f));
    CHECK(parked.world().player()->position.z == doctest::Approx(4.0f));
    CHECK(active.player_position().x == doctest::Approx(50.0f));
    CHECK(active.player_position().y == doctest::Approx(60.0f));
    CHECK(active.player_position().z == doctest::Approx(7.0f));

    // Sentinel coordinates (>= 999999 / heading 513) preserve the parked player's existing pose.
    res = {};
    parked.receive_zone_packet_for_test(
        make_zone_change_request(89, 968, 0xffffffffu, 1000000.0f, 1000000.0f, 12.5f, 513.0f, 1));
    CHECK(res.handled);
    CHECK(res.local);
    CHECK(parked.player_position().x == doctest::Approx(-186.0f));
    CHECK(parked.player_position().y == doctest::Approx(-371.0f));
    CHECK(parked.player_position().z == doctest::Approx(12.5f));
    CHECK(parked.player_heading() == doctest::Approx(128.0f));
}

TEST_CASE("Parked connection routes cross-zone OP_RequestClientZoneChange (instance entry) to move_to_zone") {
    mq_test::World parked_world("hailstone_parked_cross_zone_test");
    net::GameConnection& parked = *parked_world.conn;
    set_zone_and_instance(parked, 89, 968);
    parked.set_player_motion({5.0f, 6.0f, 7.0f}, 32.0f, glm::vec3(0.0f), false);

    app::ParkedTeleportResult res;
    parked.set_teleport_handler([&](const game::TeleportBArgs& a) {
        res = app::apply_parked_teleport(
            parked, a, [](const glm::vec3&) -> std::optional<float> { return std::nullopt; }, "zone change request");
    });

    parked.receive_zone_packet_for_test(make_zone_change_request(108, 42, 0xffffffffu, 10.0f, 20.0f, 3.0f, 64.0f, 0));
    CHECK(res.handled);
    CHECK_FALSE(res.local);
    REQUIRE(res.move_to_zone);
    CHECK(res.move_to_zone->zone == static_cast<std::int32_t>(108u | (42u << 16)));
    CHECK(res.move_to_zone->x == doctest::Approx(10.0f));
    CHECK(res.move_to_zone->y == doctest::Approx(20.0f));
    CHECK(res.move_to_zone->z == doctest::Approx(3.0f));
    CHECK(res.move_to_zone->heading == 64);
    CHECK(parked.player_position().x == doctest::Approx(5.0f));
    CHECK(parked.player_position().y == doctest::Approx(6.0f));
    CHECK(parked.player_position().z == doctest::Approx(7.0f));
}

TEST_CASE("apply_parked_motion_correction drains pending rubberband and floor-settle corrections") {
    mq_test::World w("hailstone_parked_motion_correction_test");
    net::GameConnection& c = *w.conn;
    set_zone_and_instance(c, 89, 0, 200.0f, 100.0f, 50.0f);
    {
        auto& world = net::GameConnectionTestAccess::world(c);
        auto it = world.spawns.find(world.player_id);
        REQUIRE(it != world.spawns.end());
        it->second.heights.avatar_height = 5.0f;
    }

    ByteWriter rubber;
    rubber.le<std::uint32_t>(1);
    rubber.f32(78.5f);
    rubber.f32(-54.25f);
    rubber.f32(12.0f);
    rubber.f32(128.0f);
    rubber.le<std::uint64_t>(0);
    rubber.le<std::uint32_t>(0);
    c.receive_zone_packet_for_test(net::AppPacket(net::kOpRubberbandPlayer, rubber.take()));

    CHECK(app::apply_parked_motion_correction(c, [](const glm::vec3&) { return std::optional<float>(999.0f); }));
    CHECK_FALSE(c.take_server_motion_correction().has_value());
    CHECK(c.player_position().x == doctest::Approx(78.5f));
    CHECK(c.player_position().y == doctest::Approx(-54.25f));
    CHECK(c.player_position().z == doctest::Approx(12.0f));
    CHECK(c.player_heading() == doctest::Approx(128.0f));
    CHECK(c.world().player()->position.x == doctest::Approx(78.5f));
    CHECK_FALSE(app::apply_parked_motion_correction(c, [](const glm::vec3&) { return std::nullopt; }));

    // kOpRestoreLocalPosition settles onto floor + avatar_height.
    c.receive_zone_packet_for_test(net::AppPacket(net::kOpRestoreLocalPosition));
    CHECK(app::apply_parked_motion_correction(c, [](const glm::vec3&) { return std::optional<float>(40.0f); }));
    CHECK_FALSE(c.take_server_motion_correction().has_value());
    CHECK(c.player_position().x == doctest::Approx(100.0f)); // NewZone safe_y -> world x
    CHECK(c.player_position().y == doctest::Approx(200.0f)); // NewZone safe_x -> world y
    CHECK(c.player_position().z == doctest::Approx(45.0f));  // floor 40 + avatar_height 5
}
