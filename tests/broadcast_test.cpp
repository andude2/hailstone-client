// The broadcast commands (/hsbc ..., docs/commands.md "Broadcast commands"): their filters (game/broadcast_filter.h),
// their message (net/broadcast_message.h), what each client sends, takes and runs (app/broadcast_commands.h) and, when
// this build has ZeroMQ, their topic on the clients' mesh (net/actor_mesh.h).
#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "app/broadcast_commands.h"
#include "core/ini_file.h"
#include "game/broadcast_filter.h"
#include "game/mq_colors.h"
#include "mq/commands.h"
#include "mq/tlo.h"
#include "mq_test_world.h"
#include "net/actor_mesh.h"
#include "net/broadcast_message.h"
#include "platform/zmq_pubsub.h"
#include "plugin/hooks.h"
#include "plugin/policy.h"
#include "scratch_dir.h"

using namespace hailstone;
namespace fs = std::filesystem;
namespace actors = net::actors;
using net::broadcast::Message;
using A = net::GameConnectionTestAccess;

namespace {

constexpr std::uint32_t kWarrior = 1, kCleric = 2, kDruid = 6, kWizard = 12;

bool takes(std::vector<std::string> filters, std::string_view name, std::uint32_t class_id) {
    return game::broadcast_filters_take(filters, name, class_id);
}

// The clients of one machine, each reached at once.
struct Client;
struct Machine {
    std::vector<Client*> clients;
};

struct Client {
    Machine& machine;
    mq_test::World world{"hailstone_broadcast_test"};
    plugin::Hooks hooks;
    std::string server = "Test Server";
    std::vector<std::vector<std::byte>> in;
    struct Ran {
        std::string line;
        std::uint32_t caps;
    };
    std::vector<Ran> ran;
    std::vector<std::string> said;
    std::function<bool()> unparsed;
    std::unique_ptr<app::BroadcastCommands> commands;

    Client(Machine& m, std::string name, std::uint32_t class_id) : machine(m) {
        machine.clients.push_back(this);
        A::character(*world.conn) = std::move(name);
        A::profile(*world.conn)->class_ = static_cast<std::uint8_t>(class_id);
        app::BroadcastEnv env;
        env.hooks = &hooks;
        env.connection = [this] { return world.conn.get(); };
        env.server_name = [this] { return server; };
        env.channels_file = [this] { return world.dir / (this->name() + "-broadcast.ini"); };
        env.say = [this](const std::string& t) { said.push_back(game::strip_mq_colors(t)); };
        env.run = [this](const std::string& line) {
            ran.push_back({line, plugin::caller_caps()});
            std::string l = line;
            hooks.command(l); // (a line that is a broadcast command itself goes on)
        };
        env.expand = [this](std::string_view text) { return text == "${Me.Name}" ? this->name() : std::string("NULL"); };
        env.unparsed = [this] { return unparsed && unparsed(); };
        env.send = [this](std::vector<std::byte> bytes) {
            for (Client* c : machine.clients)
                if (c != this) c->in.push_back(bytes);
        };
        env.receive = [this] { return std::exchange(in, {}); };
        env.peers = [this] {
            std::vector<app::BroadcastPeer> out;
            for (Client* c : machine.clients)
                if (c != this) out.push_back({c->server, c->name()});
            return out;
        };
        commands = std::make_unique<app::BroadcastCommands>(std::move(env));
    }
    ~Client() {
        commands.reset();
        std::erase(machine.clients, this);
    }
    const std::string& name() const { return world.conn->character_name(); }
    net::ConnectionState& state() { return A::state(*world.conn); }
    void type(std::string line) { CHECK(hooks.command(line)); }
    // The lines run since the last call, after a frame.
    std::vector<std::string> frame(bool showing_box = false) {
        commands->frame(showing_box);
        std::vector<std::string> out;
        for (const Ran& r : std::exchange(ran, {})) out.push_back(r.line);
        return out;
    }
    bool heard(std::string_view text) const {
        return std::ranges::any_of(said, [&](const std::string& s) { return s.find(text) != std::string::npos; });
    }
};

using Lines = std::vector<std::string>;

} // namespace

TEST_CASE("Broadcast: a line's filters are taken out and the rest stays as written") {
    auto line = game::split_broadcast_filters(R"(/stand "/only|toon01 war clr")");
    CHECK(line.command == "/stand");
    CHECK(line.filters == Lines{"/only|toon01 war clr"});

    // Quotes that are not a filter's stay: /cast needs them.
    line = game::split_broadcast_filters(R"(/cast "Complete Heal"  now /NOT|Healers "/exclude|Bob")");
    CHECK(line.command == R"(/cast "Complete Heal"  now)");
    CHECK(line.filters == Lines{"/NOT|Healers", "/exclude|Bob"});

    line = game::split_broadcast_filters(R"("/only|war" /say it's "5" o'clock)");
    CHECK(line.command == R"(/say it's "5" o'clock)");
    CHECK(line.filters == Lines{"/only|war"});

    CHECK(game::split_broadcast_filters("").command.empty());
    CHECK(game::split_broadcast_filters(R"("/only|war")").command.empty());
    CHECK(game::split_broadcast_filters(R"(/say "never closed)").command == R"(/say "never closed)");
    CHECK(game::split_broadcast_filters("/only war").command == "/only war"); // no bar: not a filter

    CHECK(game::name_me_in_filters(R"(/tell me hi "/not|Me war" /exclude|me)", "Alice") ==
          R"(/tell me hi "/not|Alice war" /exclude|Alice)");
}

TEST_CASE("Broadcast: filters choose characters by name, class and E3's groups") {
    CHECK(takes({}, "Bob", kWarrior));

    const std::string only = "/only|toon01 war clr";
    CHECK(takes({only}, "Toon01", kWizard));
    CHECK(takes({only}, "Bob", kWarrior));
    CHECK(takes({only}, "Bob", kCleric));
    CHECK_FALSE(takes({only}, "Bob", kWizard));

    CHECK(takes({"/only|healers"}, "Bob", kDruid));
    CHECK_FALSE(takes({"/only|healers"}, "Bob", kWarrior));
    CHECK(takes({"/not|Healers"}, "Bob", kWarrior));
    CHECK_FALSE(takes({"/not|Healers"}, "Bob", kCleric));
    CHECK(takes({"/only|Tanks"}, "Bob", kWarrior));
    CHECK(takes({"/only|Casters"}, "Bob", kWizard));
    CHECK(takes({"/only|Ranged"}, "Bob", 4)); // a ranger
    CHECK_FALSE(takes({"/only|Casters"}, "Bob", 4));
    CHECK(takes({"/only|Melee"}, "Bob", 8)); // a bard, in plate
    CHECK(takes({"/only|Plate"}, "Bob", 8));
    CHECK(takes({"/only|Chain"}, "Bob", 10)); // a shaman
    CHECK(takes({"/only|Leather"}, "Bob", 7)); // a monk
    CHECK(takes({"/only|Silk"}, "Bob", 14)); // an enchanter
    CHECK_FALSE(takes({"/only|Silk"}, "Bob", 0)); // no class known

    // /include and /exclude on top, with a class as with a group (E3 reads them only with a group).
    CHECK_FALSE(takes({"/only|clr", "/exclude|Bob"}, "Bob", kCleric));
    CHECK(takes({"/only|clr", "/exclude|Bob"}, "Ann", kCleric));
    CHECK(takes({"/not|clr", "/include|Bob"}, "Bob", kCleric));
    CHECK_FALSE(takes({"/not|clr", "/include|Bob"}, "Ann", kCleric));
    CHECK_FALSE(takes({"/exclude|Bob"}, "Bob", kCleric));

    // A name counts over a class.
    CHECK(takes({"/only|Bob", "/exclude|clr"}, "Bob", kCleric));
    CHECK_FALSE(takes({"/not|Bob", "/include|Healers"}, "Bob", kCleric));
}

TEST_CASE("Broadcast: only a $\\{...} is read by the client that runs the line") {
    std::vector<std::string> asked;
    auto expand = [&](std::string_view text) {
        asked.emplace_back(text);
        return std::string("<") + std::string(text.substr(2, text.size() - 3)) + ">";
    };
    CHECK(game::expand_delayed_macros(R"(/say $\{Me.Name} of $\{Zone.Name}!)", expand) == "/say <Me.Name> of <Zone.Name>!");
    CHECK(asked == Lines{"${Me.Name}", "${Zone.Name}"});
    asked.clear();
    CHECK(game::expand_delayed_macros(R"($\{Spawn[$\{Target.ID}].Name})", expand) == "<Spawn[${Target.ID}].Name>");
    CHECK(asked == Lines{"${Spawn[${Target.ID}].Name}"});
    asked.clear();
    // What a value brought in stays text, also inside a $\{...}; so does one that is not closed.
    CHECK(game::expand_delayed_macros("/say ${Me.Name}", expand) == "/say ${Me.Name}");
    CHECK(game::expand_delayed_macros(R"(/say $\{Spawn[${Me.Name}].ID})", expand) == R"(/say $\{Spawn[${Me.Name}].ID})");
    CHECK(game::expand_delayed_macros(R"(/say $\{Me.Name)", expand) == R"(/say $\{Me.Name)");
    CHECK(asked.empty());
}

TEST_CASE("Broadcast: under /noparse each client that runs the line reads its ${...}, else the sender does") {
    CHECK(game::delay_macros("/gsay ${Me.AltCurrency[${Me.Level}]} $5 {x}") ==
          R"(/gsay $\{Me.AltCurrency[$\{Me.Level}]} $5 {x})");
    CHECK(game::delay_macros(R"(/say $\{Me.Name})") == R"(/say $\{Me.Name})"); // marked already

    Machine pc;
    Client alice(pc, "Alice", kCleric), bob(pc, "Bob", kWarrior);
    // MacroQuest's own command handling for the sender: /noparse, and ${...} read in any other line.
    mq::Registry registry;
    registry.add_tlo("Who", [](const mq::Context&, std::string_view) { return mq::Value::string("sender"); });
    mq::Context context;
    context.registry = &registry;
    mq::CommandEnv ce;
    ce.hooks = &alice.hooks;
    ce.registry = &registry;
    ce.context = [&]() -> const mq::Context& { return context; };
    ce.run = [&](const std::string& line) {
        std::string l = line;
        alice.hooks.command(l);
    };
    mq::Commands commands(ce);
    alice.unparsed = [&] { return commands.unparsed(); };

    alice.type("/noparse /hsbcaa /gsay ${Me.Name}");
    CHECK(alice.frame() == Lines{"/gsay Alice"});
    CHECK(bob.frame() == Lines{"/gsay Bob"});
    CHECK(alice.heard("=> all: /gsay ${Me.Name}")); // as typed
    CHECK_FALSE(commands.unparsed());               // for that line alone
    alice.type("/noparse /docommand /hsbct Bob /gsay ${Me.Name}");
    CHECK(bob.frame() == Lines{"/gsay Bob"});

    alice.type("/hsbcaa /gsay ${Who}");
    CHECK(alice.frame() == Lines{"/gsay sender"});
    CHECK(bob.frame() == Lines{"/gsay sender"});

    // Text is shown as typed, as E3 shows it.
    alice.type("/noparse /hsbc I have ${Me.Name}");
    CHECK(bob.frame().empty());
    CHECK(bob.heard("I have ${Me.Name}"));
}

TEST_CASE("Broadcast: a message goes through its bytes whole, and no prefix or junk of them decodes") {
    Message m;
    m.sender = "Alice";
    m.server = "Test Server";
    m.restricted = true;
    m.caps = 0x1234;
    m.caller = "script";
    m.same_zone = m.direct = true;
    m.names = Lines{"Bob", "Carol"};
    m.channel = "tanks";
    m.line = "/stand";
    const auto bytes = net::broadcast::encode(m);
    auto back = net::broadcast::decode(bytes);
    REQUIRE(back);
    CHECK(*back == m);
    for (std::size_t n = 0; n < bytes.size(); ++n)
        CHECK_FALSE(net::broadcast::decode(std::span(bytes).first(n)));
    auto more = bytes;
    more.push_back(std::byte{0});
    CHECK_FALSE(net::broadcast::decode(more));
    auto version = bytes;
    version[0] = std::byte{2};
    CHECK_FALSE(net::broadcast::decode(version));
    auto flag = bytes;
    flag[1] |= std::byte{0x80};
    CHECK_FALSE(net::broadcast::decode(flag));

    // To everyone: no names is not the same as an empty list of them.
    Message all;
    all.sender = "Alice";
    all.line = "hello";
    back = net::broadcast::decode(net::broadcast::encode(all));
    REQUIRE(back);
    CHECK_FALSE(back->names);
    all.names.emplace();
    back = net::broadcast::decode(net::broadcast::encode(all));
    REQUIRE(back);
    REQUIRE(back->names);
    CHECK(back->names->empty());

    std::minstd_rand rng(7);
    for (int i = 0; i < 20000; ++i) {
        auto junk = bytes;
        for (int k = 0; k < 3; ++k) junk[rng() % junk.size()] = static_cast<std::byte>(rng() & 0xff);
        junk.resize(rng() % (junk.size() + 1));
        (void)net::broadcast::decode(junk);
    }
}

TEST_CASE("Broadcast: /hsbc reaches the other clients, /hsbcaa this one too") {
    Machine pc;
    Client alice(pc, "Alice", kCleric), bob(pc, "Bob", kWarrior), eve(pc, "Eve", kWarrior);
    eve.server = "Another Server";

    alice.type("/hsbc /stand");
    CHECK(alice.frame().empty());
    CHECK(bob.frame() == Lines{"/stand"});
    CHECK(eve.frame().empty()); // another server's character
    CHECK(alice.heard("=> all: /stand"));
    CHECK(bob.heard("<Alice> /stand"));

    alice.type("/hsbcaa /sit");
    CHECK(alice.ran.empty()); // the next frame, not inside the command
    CHECK(alice.frame() == Lines{"/sit"});
    CHECK(bob.frame() == Lines{"/sit"});

    alice.type(R"(/hsbcaa /cast "Complete Heal" "/only|me war")");
    CHECK(alice.frame() == Lines{R"(/cast "Complete Heal")"}); // "me" is the sender
    CHECK(bob.frame() == Lines{R"(/cast "Complete Heal")"});
    alice.type("/hsbcaa /stand /only|Healers");
    CHECK(alice.frame() == Lines{"/stand"});
    CHECK(bob.frame().empty());

    // Text is a chat line, on the sender's too; a filter in front does not make a command text.
    alice.type("/hsbc pulling now");
    CHECK(alice.frame().empty());
    CHECK(bob.frame().empty());
    CHECK(alice.heard("<Alice> pulling now"));
    CHECK(bob.heard("<Alice> pulling now"));
    alice.type(R"(/hsbc "/only|war" /stand)");
    CHECK(alice.frame().empty());
    CHECK(bob.frame() == Lines{"/stand"});

    alice.type("/hsbc");
    CHECK(alice.heard("Usage: /hsbc <command or text>"));
    CHECK(bob.in.empty());

    // Read by the one that runs it.
    alice.type(R"(/hsbcaa /say $\{Me.Name} ${Me.Name})");
    CHECK(alice.frame() == Lines{"/say Alice ${Me.Name}"});
    CHECK(bob.frame() == Lines{"/say Bob ${Me.Name}"});
}

TEST_CASE("Broadcast: group, raid, zone, one character and channels") {
    Machine pc;
    // Each test world has "Groupie" and "Tester" as its group, both in the zone.
    Client tester(pc, "Tester", kCleric), mate(pc, "Groupie", kWarrior), stranger(pc, "Stranger", kWizard);

    tester.type("/hsbcg /stand");
    CHECK(tester.frame().empty());
    CHECK(mate.frame() == Lines{"/stand"});
    CHECK(stranger.frame().empty());
    tester.type("/hsbcga /stand");
    CHECK(tester.frame() == Lines{"/stand"});
    CHECK(mate.frame() == Lines{"/stand"});

    // The sender's group as it sent the line: one whose own roster is empty (it is zoning) still takes it.
    A::group(*mate.world.conn).clear();
    tester.type("/hsbcg /sit");
    CHECK(mate.frame() == Lines{"/sit"});

    A::group(*tester.world.conn).clear();
    tester.type("/hsbcg /sit");
    CHECK(tester.heard("/hsbcg: you are not in a group."));
    CHECK(mate.frame().empty());
    tester.type("/hsbcga /sit"); // alone, still this one
    CHECK(tester.frame() == Lines{"/sit"});
    CHECK(mate.frame().empty());

    auto& raid = A::raid(*tester.world.conn);
    raid.active = true;
    raid.members = {mq_test::raid_member("Tester"), mq_test::raid_member("Stranger")};
    tester.type("/hsbcr /stand");
    CHECK(stranger.frame() == Lines{"/stand"});
    CHECK(mate.frame().empty());
    CHECK(tester.frame().empty());
    tester.type("/hsbcra /stand");
    CHECK(tester.frame() == Lines{"/stand"});
    CHECK(stranger.frame() == Lines{"/stand"});

    // In the zone: whether the sender stands in the zone of the one that takes it.
    tester.type("/hsbcz /stand");
    CHECK(mate.frame() == Lines{"/stand"});
    CHECK(stranger.frame() == Lines{"/stand"});
    stranger.type("/hsbcza /stand"); // no Stranger stands in the others' zone
    CHECK(stranger.frame() == Lines{"/stand"});
    CHECK(tester.frame().empty());
    CHECK(mate.frame().empty());

    tester.type("/hsbct stranger /stand");
    CHECK(stranger.frame() == Lines{"/stand"});
    CHECK(mate.frame().empty());
    tester.type("/hsbct Tester /sit");
    CHECK(tester.frame() == Lines{"/sit"});
    tester.type("/hsbct Nobody /stand");
    CHECK(tester.heard("no client on this computer plays Nobody"));
    CHECK(stranger.in.empty());
    tester.type("/hsbct Stranger");
    CHECK(tester.heard("Usage: /hsbct <character> <command or text>"));

    mate.type("/hsbcjoin Tanks");
    tester.type("/hsbcchannel TANKS /stand");
    CHECK(mate.frame() == Lines{"/stand"});
    CHECK(stranger.frame().empty());
    CHECK(tester.frame().empty()); // it has not joined
    tester.type("/hsbcjoin tanks");
    tester.type("/hsbcchannel tanks /sit");
    CHECK(tester.frame() == Lines{"/sit"});
    CHECK(mate.frame() == Lines{"/sit"});
    mate.type("/hsbcjoin");
    CHECK(mate.heard("Broadcast channels joined: tanks"));
    mate.type("/hsbcjoin bad=name");
    CHECK(mate.heard("a channel's name is letters"));
    IniFile saved;
    REQUIRE(saved.load(mate.world.dir / "Groupie-broadcast.ini"));
    CHECK(saved.keys("Channels") == Lines{"tanks"});
    mate.type("/hsbcleave tanks");
    tester.type("/hsbcchannel tanks /stand");
    CHECK(mate.frame().empty());
}

TEST_CASE("Broadcast: a line waits while the character zones and never runs on another") {
    Machine pc;
    Client alice(pc, "Alice", kCleric), bob(pc, "Bob", kWarrior);
    using S = net::ConnectionState;

    // There is no age limit: it runs once Bob is in, in the order sent.
    for (S s : {S::Zoning, S::EnteringWorld, S::ZoneConnecting, S::ZoneEntering}) {
        bob.state() = s;
        CHECK(bob.frame().empty());
        alice.type("/hsbc /line" + std::to_string(static_cast<int>(s)));
    }
    CHECK(bob.frame().empty());
    CHECK(bob.commands->waiting() == 4);
    bob.state() = S::InZone;
    const Lines ran = bob.frame();
    REQUIRE(ran.size() == 4);
    CHECK(ran.front() == "/line" + std::to_string(static_cast<int>(S::Zoning)));

    // Camped to character select, or cut off: dropped, the ones that come there too.
    for (S s : {S::CharacterSelect, S::Disconnected}) {
        bob.state() = S::Zoning;
        alice.type("/hsbc /stand");
        CHECK(bob.frame().empty());
        CHECK(bob.commands->waiting() == 1);
        bob.state() = s;
        alice.type("/hsbc /stand");
        CHECK(bob.frame().empty());
        CHECK(bob.commands->waiting() == 0);
        bob.state() = S::InZone;
        CHECK(bob.frame().empty());
    }

    // Another character entered.
    bob.state() = S::Zoning;
    alice.type("/hsbc /stand");
    CHECK(bob.frame().empty());
    A::character(*bob.world.conn) = "Carol";
    bob.state() = S::InZone;
    CHECK(bob.frame().empty());

    // The window shows a headless box, which gets its own: what came is not kept for later.
    alice.type("/hsbc /stand");
    CHECK(bob.frame(true).empty());
    CHECK(bob.frame().empty());

    // Not from outside the world.
    alice.state() = S::Zoning;
    alice.type("/hsbc /stand");
    CHECK(alice.heard("you are not in the world"));
    CHECK(bob.frame().empty());
}

TEST_CASE("Broadcast: a script's line runs with the script's permissions, the player's with all") {
    Machine pc;
    Client alice(pc, "Alice", kCleric), bob(pc, "Bob", kWarrior);
    alice.type("/hsbc /stand");
    bob.commands->frame(false);
    REQUIRE(bob.ran.size() == 1);
    CHECK(bob.ran[0].caps == plugin::kCapAll);
    bob.ran.clear();

    const std::uint32_t caps = plugin::kCapCommands | plugin::kCapMove;
    {
        plugin::CallerScope script(caps, "myscript");
        alice.type("/hsbcaa /stand");
        alice.type(R"(/hsbcaa /say $\{Me.Name})"); // without 'read'
    }
    for (Client* c : {&alice, &bob}) {
        c->commands->frame(false);
        REQUIRE(c->ran.size() == 1);
        CHECK(c->ran[0].line == "/stand");
        CHECK(c->ran[0].caps == caps);
        CHECK(c->heard("needs the server's 'read' permission"));
    }
    CHECK(plugin::caller_caps() == plugin::kCapAll);
    // A script needs 'commands' to send one at all.
    CHECK(alice.hooks.command_required("/hsbcaa") == plugin::kCapCommands);
}

TEST_CASE("Broadcast: a compiled plugin's command keeps its filters, a script's does not") {
    Machine pc;
    Client alice(pc, "Alice", kCleric), bob(pc, "Bob", kWarrior);
    const auto plugin_owner = bob.hooks.new_guest("plugin:HSMono");
    const auto script_owner = bob.hooks.new_guest("lua:mine");
    REQUIRE(bob.hooks.add_command(plugin_owner, "/followme", [](std::string_view) {}));
    REQUIRE(bob.hooks.add_command(script_owner, "/mybind", [](std::string_view) {}));

    alice.type("/hsbc /followme now /only|Tanks");
    CHECK(bob.frame() == Lines{R"(/followme now "/only|Tanks")"});
    alice.type("/hsbc /followme now /only|Healers");
    CHECK(bob.frame().empty());
    alice.type("/hsbct Bob /followme now /only|Healers"); // for the command alone, as E3's /e3bct
    CHECK(bob.frame() == Lines{R"(/followme now "/only|Healers")"});
    alice.type("/hsbc /mybind now /only|Tanks");
    CHECK(bob.frame() == Lines{"/mybind now"});
}

TEST_CASE("Broadcast: a line that sends another goes on next frame, never without end in one") {
    Machine pc;
    Client alice(pc, "Alice", kCleric), bob(pc, "Bob", kWarrior);
    alice.type("/hsbct Bob /hsbcaa /stand");
    CHECK(bob.frame() == Lines{"/hsbcaa /stand"});
    CHECK(bob.commands->waiting() == 1);
    CHECK(bob.frame() == Lines{"/stand"});
    CHECK(alice.frame() == Lines{"/stand"});
}

TEST_CASE("Broadcast: switched off, the commands say so") {
    mq_test::World world{"hailstone_broadcast_off"};
    plugin::Hooks hooks;
    std::vector<std::string> said;
    app::BroadcastEnv env;
    env.hooks = &hooks;
    env.connection = [&] { return world.conn.get(); };
    env.say = [&](const std::string& t) { said.push_back(t); };
    app::BroadcastCommands commands(std::move(env));
    std::string line = "/hsbcaa /stand";
    CHECK(hooks.command(line));
    REQUIRE(said.size() == 1);
    CHECK(said[0].find("broadcast.network") != std::string::npos);
    commands.frame(false);
    CHECK(commands.waiting() == 0);
}

TEST_CASE("Broadcast: the mesh carries commands apart from the actors, and either can be off") {
    actors::Presence p{{"0123abcd", 4321, "acct", "Server Name", "Bob"}, 51234};
    CHECK(actors::presence_text(p).find("messages") == std::string::npos); // as the versions before wrote it
    p.messages = false;
    p.commands = true;
    CHECK(actors::parse_presence(actors::presence_text(p)) == p);
    const auto old = actors::parse_presence("hailstone-actors 1\nuuid=ab\nport=5\n");
    REQUIRE(old);
    CHECK(old->messages);
    CHECK_FALSE(old->commands);

    if (!platform::ZmqPubSub::available()) {
        MESSAGE("built without ZeroMQ: the mesh is not tested");
        return;
    }
    test::ScratchDir dir("hailstone_broadcast_mesh");
    auto open = [&](bool messages, bool commands, const std::string& name) {
        actors::MeshOptions o;
        o.dir = dir.path() / "actors";
        o.scan_every = std::chrono::hours(1); // (scans come from scan_now: the test decides when)
        o.messages = messages;
        o.commands = commands;
        std::string error;
        auto mesh = actors::MeshNetwork::open(std::move(o), error);
        REQUIRE_MESSAGE(mesh, error);
        mesh->announce({actors::new_uuid(), 1, "acct", "Server", name});
        return mesh;
    };
    auto both = open(true, true, "Both");
    auto only_commands = open(false, true, "Commands");
    auto only_messages = open(true, false, "Messages");
    // Each writes its file on its own thread: a scan right after may not see the others' yet.
    auto sees = [](actors::MeshNetwork& m, std::size_t messages, std::size_t commands) {
        for (int i = 0; i < 200; ++i) {
            REQUIRE(m.scan_now());
            if (m.peers().size() == messages && m.command_peers().size() == commands) return true;
            m.wait(10);
        }
        return false;
    };
    REQUIRE(sees(*both, 1, 1));
    REQUIRE(sees(*only_commands, 2, 1));
    REQUIRE(sees(*only_messages, 1, 2));
    CHECK(both->command_peers()[0].character == "Commands");
    CHECK(both->peers()[0].character == "Messages");

    // Both kinds sent until each has reached the one that takes it (ZeroMQ connects in the background).
    const std::vector<std::byte> command{std::byte{1}}, message{std::byte{2}};
    bool got_command = false, got_message = false;
    for (int i = 0; i < 200 && !(got_command && got_message); ++i) {
        both->send_command(command);
        both->send({}, message);
        only_commands->wait(10);
        only_messages->wait(10);
        for (const auto& b : only_commands->receive_commands()) {
            CHECK(b == command);
            got_command = true;
        }
        for (const auto& b : only_messages->receive()) {
            CHECK(b == message);
            got_message = true;
        }
        CHECK(only_commands->receive().empty());
        CHECK(only_messages->receive_commands().empty());
    }
    CHECK(got_command);
    CHECK(got_message);
}
