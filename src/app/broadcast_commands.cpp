#include "app/broadcast_commands.h"

#include <algorithm>
#include <format>
#include <utility>

#include "core/ascii_case.h"
#include "core/ini_file.h"
#include "core/log.h"
#include "game/broadcast_filter.h"
#include "game/mq_colors.h"
#include "mq/typed_escapes.h"
#include "net/actor_mesh.h"
#include "net/game_connection.h"
#include "plugin/policy.h"

namespace hailstone::app {

namespace {

using net::broadcast::Message;
using net::ConnectionState;

constexpr std::string_view kChannelsSection = "Channels";
constexpr std::size_t kMaxChannelName = 64;

std::string_view trim(std::string_view s) {
    while (!s.empty() && s.front() == ' ') s.remove_prefix(1);
    while (!s.empty() && s.back() == ' ') s.remove_suffix(1);
    return s;
}

// The first word, taken off `rest`.
std::string take_word(std::string_view& rest) {
    rest = trim(rest);
    const std::string word(rest.substr(0, rest.find(' ')));
    rest = trim(rest.substr(word.size()));
    return word;
}

// A channel's name as it is kept; "" when it is not one: letters, digits, '_' and '-'.
std::string channel_name(std::string_view text) {
    std::string out;
    for (char c : text) {
        c = ascii_lower(c);
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return {};
        out += c;
    }
    return out.size() <= kMaxChannelName ? out : std::string();
}

// The character is in the world and may run a line.
bool in_world(const net::GameConnection* c) {
    return c && (c->state() == ConnectionState::InZone || c->state() == ConnectionState::Camping) && c->world().player();
}

// The character is on its way from one zone, or character select, into the next.
bool between_zones(ConnectionState s) {
    return s == ConnectionState::Zoning || s == ConnectionState::EnteringWorld || s == ConnectionState::ZoneConnecting ||
           s == ConnectionState::ZoneEntering || s == ConnectionState::InZone || s == ConnectionState::Camping;
}

// A player of that name is in the zone.
bool in_my_zone(const net::GameConnection& c, std::string_view name) {
    return std::ranges::any_of(c.world().spawns, [&](const auto& entry) {
        const game::Spawn& s = entry.second;
        return !s.is_npc && !s.is_corpse && iequals(s.name, name);
    });
}

// Another client's text for the chat window: no colour code of its own.
std::string plain(std::string text) {
    std::erase(text, game::kMqColorCode);
    return text;
}

} // namespace

const BroadcastCommands::Scope BroadcastCommands::kScopes[] = {
    {"/hsbc", To::All, false, false},          {"/hsbca", To::All, false, false},
    {"/hsbcaa", To::All, true, false},         {"/hsbcz", To::All, false, true},
    {"/hsbcza", To::All, true, true},          {"/hsbcg", To::Group, false, false},
    {"/hsbcga", To::Group, true, false},       {"/hsbcgz", To::Group, false, true},
    {"/hsbcgza", To::Group, true, true},       {"/hsbcr", To::Raid, false, false},
    {"/hsbcra", To::Raid, true, false},        {"/hsbcrz", To::Raid, false, true},
    {"/hsbcraz", To::Raid, true, true},        {"/hsbct", To::One, false, false},
    {"/hsbcchannel", To::Channel, true, false},
};

BroadcastCommands::BroadcastCommands(BroadcastEnv env) : env_(std::move(env)) {
    plugin::Hooks& h = *env_.hooks;
    owner_ = h.new_owner("broadcast");
    for (const Scope& scope : kScopes)
        h.add_command(owner_, scope.name, [this, &scope](std::string_view args) { send(scope, args); },
                      plugin::kCapCommands);
    h.add_command(owner_, "/hsbcjoin", [this](std::string_view args) { join(args); }, plugin::kCapCommands);
    h.add_command(owner_, "/hsbcleave", [this](std::string_view args) { leave(args); }, plugin::kCapCommands);
}

BroadcastCommands::~BroadcastCommands() { env_.hooks->remove(owner_); }

void BroadcastCommands::say(const std::string& text) const {
    if (env_.say) env_.say(text);
}

void BroadcastCommands::queue(Message m) {
    waiting_.push_back(std::move(m));
    if (waiting_.size() <= net::actors::kMaxQueuedCommands) return;
    waiting_.pop_front();
    log::warn("broadcast: more than {} commands wait: the oldest is dropped", net::actors::kMaxQueuedCommands);
}

void BroadcastCommands::send(const Scope& scope, std::string_view args) {
    if (!env_.send) {
        say(std::format("{}: broadcast commands are off (hailstone.ini broadcast.network) or could not start.", scope.name));
        return;
    }
    const net::GameConnection* conn = env_.connection ? env_.connection() : nullptr;
    if (!in_world(conn)) {
        say(std::format("{}: you are not in the world.", scope.name));
        return;
    }
    std::string_view rest = trim(args);
    std::string to; // the character or the channel
    if (scope.to == To::One || scope.to == To::Channel) to = take_word(rest);
    const std::string what = game::split_broadcast_filters(rest).command; // (a line of filters alone has none)
    if (what.empty()) {
        say(std::format("Usage: {}{} <command or text> [\"/only|<names, classes or groups>\"]", scope.name,
                        scope.to == To::One ? " <character>" : scope.to == To::Channel ? " <channel>" : ""));
        return;
    }

    Message m;
    m.sender = conn->character_name();
    m.server = env_.server_name ? env_.server_name() : std::string();
    m.same_zone = scope.zone;
    m.line = game::name_me_in_filters(rest, m.sender);
    if (plugin::caller_caps() != plugin::kCapAll || !plugin::caller_name().empty()) {
        m.restricted = true;
        m.caps = plugin::caller_caps();
        m.caller = plugin::caller_name();
    }

    bool others = true, me = scope.me;
    std::string audience = "all";
    switch (scope.to) {
    case To::All: break;
    case To::Group:
        audience = "group";
        m.names.emplace();
        for (const game::GroupMember& member : conn->group().slots)
            if (!member.name.empty()) m.names->push_back(member.name);
        others = conn->group().active;
        break;
    case To::Raid:
        audience = "raid";
        m.names.emplace();
        for (const game::RaidMember& member : conn->raid().members)
            if (!member.name.empty()) m.names->push_back(member.name);
        others = conn->raid().active;
        break;
    case To::One: {
        audience = to;
        m.direct = true;
        m.names.emplace().push_back(to);
        me = iequals(to, m.sender);
        others = !me;
        const auto peers = env_.peers ? env_.peers() : std::vector<BroadcastPeer>();
        if (others && std::ranges::none_of(peers, [&](const BroadcastPeer& p) {
                return iequals(p.character, to) && iequals(p.server, m.server);
            })) {
            say(std::format("{}: no client on this computer plays {} on this server.", scope.name, plain(to)));
            return;
        }
        break;
    }
    case To::Channel:
        m.channel = channel_name(to);
        if (m.channel.empty()) {
            say(std::format("{}: a channel's name is letters, digits, '_' and '-'.", scope.name));
            return;
        }
        audience = m.channel;
        me = joined(m.channel);
        break;
    }
    // A group or raid command out of one still runs here when it is for the sender too, so a button made for a group
    // works alone.
    if (!others && !me) {
        say(std::format("{}: you are not in a {}.", scope.name, audience));
        return;
    }
    if (scope.zone) audience += " in zone";
    // Text is shown to the sender as the others see it, below, so only a command is reported.
    const bool command = what.front() == '/';
    if (command) say(std::format("\at[hsbc]\ax => \ay{}\ax: {}", plain(audience), plain(m.line)));
    // Under /noparse the ${...} are still as typed, and each client that runs the command reads its own. Marked here,
    // where that is known: any other "${" in the line is a value's text, which no client may read. Text stays as
    // typed, as in E3.
    if (command && env_.unparsed && env_.unparsed()) m.line = game::delay_macros(m.line);
    if (m.line.size() > net::broadcast::kMaxLine) {
        say(std::format("{}: the line is too long.", scope.name));
        return;
    }
    if (others) env_.send(net::broadcast::encode(m));
    if (me || !command) {
        // The sender's own runs next frame, as the others' do, not inside the command that sent it.
        character_ = m.sender;
        queue(std::move(m));
    }
}

bool BroadcastCommands::for_me(const Message& m) const {
    const net::GameConnection* conn = env_.connection ? env_.connection() : nullptr;
    if (!conn || !iequals(m.server, env_.server_name ? env_.server_name() : std::string())) return false;
    const std::string& me = conn->character_name();
    if (iequals(m.sender, me)) return false; // (the sender queued its own)
    if (m.names && std::ranges::none_of(*m.names, [&](const std::string& n) { return iequals(n, me); })) return false;
    return m.channel.empty() || joined(m.channel);
}

void BroadcastCommands::frame(bool showing_box) {
    const auto arrived = env_.receive ? env_.receive() : std::vector<std::vector<std::byte>>();
    const net::GameConnection* conn = env_.connection ? env_.connection() : nullptr;
    if (showing_box || !conn || !between_zones(conn->state())) {
        waiting_.clear();
        character_.clear();
        return;
    }
    if (conn->character_name() != character_) {
        waiting_.clear();
        character_ = conn->character_name();
    }
    for (const auto& bytes : arrived)
        if (auto m = net::broadcast::decode(bytes); m && for_me(*m)) queue(std::move(*m));
    // What these send in turn to this character waits for the next frame, so a line that sends itself again cannot
    // hold this one.
    for (std::size_t due = waiting_.size(); due > 0 && !waiting_.empty(); --due) {
        // Asked for each: the one before may have left the zone or the world.
        if (!in_world(env_.connection())) return;
        const Message m = std::move(waiting_.front());
        waiting_.pop_front();
        run(m);
    }
}

void BroadcastCommands::run(const Message& m) {
    const net::GameConnection& conn = *env_.connection();
    const std::string& me = conn.character_name();
    const bool mine = iequals(m.sender, me);
    if (m.same_zone && !mine && !in_my_zone(conn, m.sender)) return;

    game::BroadcastLine line = game::split_broadcast_filters(m.line);
    if (line.command.empty()) return;
    const bool command = line.command.front() == '/';
    // A compiled plugin's command keeps its filters (behind it, in quotes), as in E3: E3's own commands (HSMono's)
    // read them, and pass them on when they send the line further. Sent to one character, they are for that command
    // alone.
    const std::string word = line.command.substr(0, line.command.find(' '));
    const auto owner = command ? env_.hooks->command_owner(word) : std::nullopt;
    const bool plugins = owner && env_.hooks->is_guest(*owner) && env_.hooks->owner_name(*owner).starts_with("plugin:");
    const std::uint32_t class_id = conn.profile() ? conn.profile()->class_ : 0;
    if (!(m.direct && plugins) && !game::broadcast_filters_take(line.filters, me, class_id)) return;
    std::string text = std::move(line.command);
    if (plugins)
        for (const std::string& f : line.filters) text += " \"" + f + "\"";

    std::optional<plugin::CallerScope> scope;
    if (m.restricted) scope.emplace(m.caps, std::format("{} ({})", m.caller.empty() ? "script" : m.caller, m.sender));
    if (text.find("$\\{") != std::string::npos) {
        if ((plugin::caller_caps() & plugin::kCapRead) == 0) {
            say(std::format("[hsbc] {}: $\\{{...}} needs the server's 'read' permission", plain(std::string(plugin::caller_name()))));
            return;
        }
        if (env_.expand) text = game::expand_delayed_macros(text, env_.expand);
    }
    if (!command) {
        say(std::format("\at<{}>\ax {}", plain(m.sender), mq::typed_line(text, false)));
        return;
    }
    if (!mine) say(std::format("\at[hsbc]\ax <\ay{}\ax> {}", plain(m.sender), plain(text)));
    if (env_.run) env_.run(text);
}

// ---- channels ------------------------------------------------------------------------------------------------

std::vector<std::string>& BroadcastCommands::channels() const {
    std::filesystem::path file = env_.channels_file ? env_.channels_file() : std::filesystem::path();
    if (channels_from_ != file) {
        channels_.clear();
        IniFile ini;
        if (!file.empty() && ini.load(file))
            for (const std::string& key : ini.keys(kChannelsSection))
                if (std::string name = channel_name(key); !name.empty()) channels_.push_back(std::move(name));
        channels_from_ = std::move(file);
    }
    return channels_;
}

void BroadcastCommands::save_channels() const {
    if (!channels_from_ || channels_from_->empty()) return;
    IniFile ini;
    ini.load(*channels_from_); // (what else the file holds stays)
    ini.erase_section(kChannelsSection);
    for (const std::string& name : channels_) ini.set(kChannelsSection, name, "1");
    ini.save_later(*channels_from_);
}

bool BroadcastCommands::joined(std::string_view channel) const {
    return std::ranges::any_of(channels(), [&](const std::string& c) { return iequals(c, channel); });
}

void BroadcastCommands::join(std::string_view args) {
    auto& all = channels();
    if (trim(args).empty()) {
        std::string list;
        for (const std::string& c : all) list += (list.empty() ? "" : ", ") + c;
        say(list.empty() ? "/hsbcjoin: no broadcast channel joined. Usage: /hsbcjoin <channel>"
                         : "Broadcast channels joined: " + list);
        return;
    }
    const std::string name = channel_name(trim(args));
    if (name.empty()) {
        say("/hsbcjoin: a channel's name is letters, digits, '_' and '-'.");
        return;
    }
    if (channels_from_->empty()) {
        say("/hsbcjoin: you are not in the world.");
        return;
    }
    if (!joined(name)) {
        all.push_back(name);
        save_channels();
    }
    say("Broadcast channel joined: " + name);
}

void BroadcastCommands::leave(std::string_view args) {
    const std::string name = channel_name(trim(args));
    if (name.empty()) {
        say("Usage: /hsbcleave <channel>");
        return;
    }
    if (std::erase(channels(), name) == 0) {
        say("/hsbcleave: you have not joined " + name + ".");
        return;
    }
    save_channels();
    say("Broadcast channel left: " + name);
}

} // namespace hailstone::app
