#pragma once

// The broadcast commands: /hsbc and the rest run a command line on the player's other clients on this machine
// (docs/commands.md "Broadcast commands"). They are E3Next's /e3bc commands (Processors/Bots.cs,
// Server/SharedDataClient.cs) as commands of the client's own: no E3, script or plugin is needed, and they go over
// the clients' mesh (net/actor_mesh.h) on a topic of their own, apart from the scripts' actors.
//
//                      not me                me too
//   everyone           /hsbc, /hsbca         /hsbcaa
//   in my zone         /hsbcz                /hsbcza
//   my group           /hsbcg                /hsbcga
//     in my zone       /hsbcgz               /hsbcgza
//   my raid            /hsbcr                /hsbcra
//     in my zone       /hsbcrz               /hsbcraz
//   one character      /hsbct <name>
//   a channel          /hsbcchannel <channel>, /hsbcjoin [channel], /hsbcleave <channel>
//
// - The sender reads the line's ${...}; a $\{...} is read by each client that runs the line, and so is every ${...} of
//   a command sent under /noparse, as in E3.
// - /only|, /not|, /include| and /exclude| choose the characters (game/broadcast_filter.h).
// - Text without a '/' is shown as a chat line rather than run.
//
// A client takes what arrived once a frame, before the plugins' pulse. There is no age limit, as in E3: a line that
// comes while the character zones waits and runs once it is in. Waiting lines are dropped when the character leaves
// the world (camp, character select, a lost connection), so another character never runs them, and while the window
// shows a headless box, which gets its own.
//
// A line runs as the player's, held to the server's command rules as a typed one is; one an add-on or script sent
// runs with no more than that sender's capabilities.

#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "net/broadcast_message.h"
#include "plugin/hooks.h"

namespace hailstone::net { class GameConnection; }

namespace hailstone::app {

// Another client on this machine that takes broadcast commands.
struct BroadcastPeer {
    std::string server, character;
};

struct BroadcastEnv {
    plugin::Hooks* hooks = nullptr;
    std::function<net::GameConnection*()> connection;
    std::function<std::string()> server_name;               // the world played, as the other clients name it
    std::function<std::filesystem::path()> channels_file;   // the character's (CharacterFiles::broadcast_ini); empty none
    std::function<void(const std::string& text)> say;       // a chat line, MQ's colour codes kept
    std::function<void(const std::string& line)> run;       // a line whose ${...} were read (mq::Commands::run_expanded)
    std::function<std::string(std::string_view)> expand;    // "${...}" read here
    std::function<bool()> unparsed; // /noparse runs the line being sent (mq::Commands::unparsed); null: never
    // The other clients. Null `send`: broadcast commands are off or this build has no mesh, and the commands say so.
    std::function<void(std::vector<std::byte>)> send;
    std::function<std::vector<std::vector<std::byte>>()> receive;
    std::function<std::vector<BroadcastPeer>()> peers;
};

class BroadcastCommands {
public:
    explicit BroadcastCommands(BroadcastEnv env); // registers the commands
    ~BroadcastCommands();
    BroadcastCommands(const BroadcastCommands&) = delete;
    BroadcastCommands& operator=(const BroadcastCommands&) = delete;

    // Once a frame: takes what the others sent and runs what is due. `showing_box`: the window shows a headless box,
    // which takes the commands itself.
    void frame(bool showing_box);

    std::size_t waiting() const { return waiting_.size(); }

private:
    enum class To : std::uint8_t { All, Group, Raid, One, Channel };
    struct Scope {
        const char* name;
        To to;
        bool me;   // the sender runs it too
        bool zone; // only in the sender's zone
    };
    static const Scope kScopes[];

    void send(const Scope& scope, std::string_view args);
    void join(std::string_view args);
    void leave(std::string_view args);
    // Whether a message that arrived is for this character, but for what is read when it runs (its zone, filters).
    bool for_me(const net::broadcast::Message& m) const;
    void run(const net::broadcast::Message& m);
    void queue(net::broadcast::Message m);
    bool joined(std::string_view channel) const;
    // The character's channels, read from its file the first time and when the character changes.
    std::vector<std::string>& channels() const;
    void save_channels() const;
    void say(const std::string& text) const;

    BroadcastEnv env_;
    plugin::Hooks::Owner owner_ = 0;
    std::deque<net::broadcast::Message> waiting_;
    std::string character_; // whose the waiting lines are
    mutable std::vector<std::string> channels_;
    mutable std::optional<std::filesystem::path> channels_from_;
};

} // namespace hailstone::app
