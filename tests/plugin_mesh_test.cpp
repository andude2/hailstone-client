#include <doctest/doctest.h>

#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include "net/plugin_message.h"
#include "plugin/plugin_mesh.h"

using namespace hailstone::net::plugin_mesh;
using namespace hailstone::plugin;

TEST_CASE("plugin_message: round trip and rejects corrupt input") {
    Message m;
    m.kind = MessageKind::Ask;
    m.id = 42;
    m.from_uuid = "0123456789abcdef";
    m.plugin = "sentinel";
    m.server = "EZ (Linux) x4 Exp";
    m.character = "Wedyin";
    m.name = "inventory";
    const std::string text = "Food";
    m.data.assign(reinterpret_cast<const std::byte*>(text.data()),
                  reinterpret_cast<const std::byte*>(text.data() + text.size()));

    auto encoded = encode_plugin_message(m);
    REQUIRE(!encoded.empty());
    auto decoded = decode_plugin_message(encoded);
    REQUIRE(decoded.has_value());
    CHECK(decoded->kind == m.kind);
    CHECK(decoded->id == 42);
    CHECK(decoded->from_uuid == m.from_uuid);
    CHECK(decoded->plugin == m.plugin);
    CHECK(decoded->server == m.server);
    CHECK(decoded->character == m.character);
    CHECK(decoded->name == m.name);
    CHECK(decoded->data == m.data);

    // Every truncation is rejected.
    for (std::size_t len = 0; len < encoded.size(); ++len) {
        CHECK_FALSE(decode_plugin_message(std::span(encoded.data(), len)).has_value());
    }
    // Trailing junk is rejected.
    encoded.push_back(std::byte{0});
    CHECK_FALSE(decode_plugin_message(encoded).has_value());
}

TEST_CASE("PluginMesh: valid_name and HailstoneMeshCopy overflow check") {
    CHECK(PluginMesh::valid_name("me/mana"));
    CHECK(PluginMesh::valid_name("a_b-c.d/"));
    CHECK_FALSE(PluginMesh::valid_name(""));
    CHECK_FALSE(PluginMesh::valid_name("bad space"));
    CHECK_FALSE(PluginMesh::valid_name(std::string(65, 'a')));

    char raw[8]{};
    HailstoneMeshBuffer b{};
    b.data = raw;
    b.size = 4;
    b.capacity = 8;
    b.grow = nullptr;
    CHECK(HailstoneMeshCopy(&b, "abcd", 4) == 1);
    CHECK(b.size == 8);
    CHECK(HailstoneMeshCopy(&b, "x", std::numeric_limits<uint32_t>::max()) == 0);
}

TEST_CASE("PluginMesh: provide, update, grow, exact/prefix subs, version, and age") {
    struct FillCtx {
        std::string text;
        bool active = true;
        int calls = 0;
    } fill_ctx;

    auto fill_fn = [](void* user, HailstoneMeshBuffer* out) -> int {
        auto* ctx = static_cast<FillCtx*>(user);
        ++ctx->calls;
        if (!ctx->active) return 0;
        return HailstoneMeshCopy(out, ctx->text.data(), static_cast<uint32_t>(ctx->text.size()));
    };

    std::vector<std::string> exact_seen;
    std::vector<std::string> prefix_seen;
    auto exact_cb = [](void* user, const HailstoneMeshMessage* m) {
        static_cast<std::vector<std::string>*>(user)->emplace_back(static_cast<const char*>(m->data), m->data_size);
    };
    auto prefix_cb = [](void* user, const HailstoneMeshMessage* m) {
        static_cast<std::vector<std::string>*>(user)->push_back(std::string(m->name) + "=" +
                                                               std::string(static_cast<const char*>(m->data), m->data_size));
    };

    PluginMesh mesh;
    CHECK(mesh.provide("Sentinel", "me/mana", 250, fill_fn, &fill_ctx));
    CHECK(mesh.subscribe("Watch", "sentinel", "me/mana", exact_cb, &exact_seen) > 0);
    CHECK(mesh.subscribe("Watch", "sentinel", "me/", prefix_cb, &prefix_seen) > 0);

    fill_ctx.text = "80";
    mesh.frame(1000, "EZ (Linux) x4 Exp", "Wedyin");
    REQUIRE(fill_ctx.calls == 1);
    REQUIRE(exact_seen.size() == 1);
    CHECK(exact_seen[0] == "80");
    REQUIRE(prefix_seen.size() == 1);
    CHECK(prefix_seen[0] == "me/mana=80");

    // Exact subscription must not match me/manaregen.
    CHECK(mesh.publish("Sentinel", "me/manaregen", "12", 2));
    CHECK(exact_seen.size() == 1);
    CHECK(prefix_seen.size() == 2);

    // Same value again: interval runs fill, no callback, version unchanged, age resets.
    uint32_t age = 999;
    uint64_t v1 = 0, v2 = 0;
    char buf[64]{};
    CHECK(mesh.latest("Watch", "sentinel", "Wedyin", "me/mana", buf, sizeof(buf), &age, &v1) == 2);
    CHECK(age == 0);
    mesh.frame(1200, "EZ (Linux) x4 Exp", "Wedyin");
    CHECK(fill_ctx.calls == 1); // not due yet
    mesh.frame(1260, "EZ (Linux) x4 Exp", "Wedyin");
    CHECK(fill_ctx.calls == 2);
    CHECK(exact_seen.size() == 1);
    CHECK(mesh.latest("Watch", "sentinel", "Wedyin", "me/mana", buf, sizeof(buf), &age, &v2) == 2);
    CHECK(v1 == v2);
    CHECK(age == 0);

    // Returning false lets age climb.
    fill_ctx.active = false;
    mesh.frame(1600, "EZ (Linux) x4 Exp", "Wedyin");
    CHECK(mesh.latest("Watch", "sentinel", "Wedyin", "me/mana", buf, sizeof(buf), &age, &v2) == 2);
    CHECK(age == 340);

    // Grow past initial 256-byte buffer and update immediately.
    fill_ctx.active = true;
    fill_ctx.text = std::string(1024, 'Z');
    CHECK(mesh.update("Sentinel", "me/mana"));
    CHECK(exact_seen.size() == 2);
    CHECK(exact_seen[1].size() == 1024);

    // forget_owner removes values and provides.
    mesh.forget_owner("Sentinel");
    CHECK(mesh.latest("Watch", "sentinel", "Wedyin", "me/mana", buf, sizeof(buf), nullptr, nullptr) == -1);
}

TEST_CASE("PluginMesh: two clients exchange values and ask/answer/refuse/timeout") {
    struct WireBus {
        std::vector<std::pair<std::string, std::vector<std::byte>>> q_a, q_b;
    } bus;

    PluginMeshTransport ta;
    ta.self_uuid = "aaaa";
    ta.send = [&](std::string topic, std::vector<std::byte> bytes) {
        if (topic == "qbbbb" || topic.starts_with("p/")) bus.q_b.emplace_back(std::move(topic), std::move(bytes));
    };
    ta.receive = [&] {
        auto out = std::move(bus.q_a);
        bus.q_a.clear();
        return out;
    };
    ta.peers = [] { return std::vector<PluginMeshPeer>{{"bbbb", "Srv", "ToonB"}}; };

    PluginMeshTransport tb;
    tb.self_uuid = "bbbb";
    tb.send = [&](std::string topic, std::vector<std::byte> bytes) {
        if (topic == "qaaaa" || topic.starts_with("p/")) bus.q_a.emplace_back(std::move(topic), std::move(bytes));
    };
    tb.receive = [&] {
        auto out = std::move(bus.q_b);
        bus.q_b.clear();
        return out;
    };
    tb.peers = [] { return std::vector<PluginMeshPeer>{{"aaaa", "Srv", "ToonA"}}; };

    PluginMesh a(std::move(ta));
    PluginMesh b(std::move(tb));
    a.frame(100, "Srv", "ToonA");
    b.frame(100, "Srv", "ToonB");

    struct AnsCtx {
        PluginMesh* mesh = nullptr;
    } ans_ctx{&b};
    CHECK(b.handle("sentinel", "ping",
                   [](void* u, const HailstoneMeshMessage* m) {
                       auto* ctx = static_cast<AnsCtx*>(u);
                       const std::string q(static_cast<const char*>(m->data), m->data_size);
                       if (q == "ok") ctx->mesh->answer(m->plugin, m->id, "pong", 4);
                       else ctx->mesh->refuse(m->plugin, m->id, "nope");
                   },
                   &ans_ctx));

    struct Got {
        int calls = 0;
        uint32_t result = 99;
        std::string data, reason;
    } got_ok, got_refuse, got_nf, got_to;
    auto cb = [](void* u, const HailstoneMeshMessage* m) {
        auto* g = static_cast<Got*>(u);
        ++g->calls;
        g->result = m->result;
        g->data.assign(static_cast<const char*>(m->data), m->data_size);
        g->reason = m->reason ? m->reason : "";
    };

    CHECK(a.ask("sentinel", "sentinel", "ToonB", "ping", "ok", 2, 1000, cb, &got_ok) > 0);
    b.frame(110, "Srv", "ToonB");
    a.frame(120, "Srv", "ToonA");
    CHECK(got_ok.calls == 1);
    CHECK(got_ok.result == HS_MESH_ANSWERED);
    CHECK(got_ok.data == "pong");

    CHECK(a.ask("sentinel", "sentinel", "ToonB", "ping", "bad", 3, 1000, cb, &got_refuse) > 0);
    b.frame(130, "Srv", "ToonB");
    a.frame(140, "Srv", "ToonA");
    CHECK(got_refuse.calls == 1);
    CHECK(got_refuse.result == HS_MESH_REFUSED);
    CHECK(got_refuse.reason == "nope");

    CHECK(a.ask("sentinel", "sentinel", "Nobody", "ping", "x", 1, 1000, cb, &got_nf) > 0);
    CHECK(got_nf.calls == 1);
    CHECK(got_nf.result == HS_MESH_NOT_FOUND);

    // Timeout when B never frames.
    CHECK(a.ask("sentinel", "sentinel", "ToonB", "ping", "ok", 2, 100, cb, &got_to) > 0);
    a.frame(300, "Srv", "ToonA");
    CHECK(got_to.calls == 1);
    CHECK(got_to.result == HS_MESH_TIMED_OUT);
}
