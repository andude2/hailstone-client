#pragma once

// The network between the Hailstone clients on one machine, peer to peer: no client is a hub, so one that ends or
// crashes takes only itself away. It carries two things, apart from each other: the scripts' actors
// (net/actor_bus.h, through MeshMessages) and the broadcast commands (/hsbc ..., app/broadcast_commands.h).
//
// Each client publishes on a ZeroMQ socket bound to a free loopback port (platform/zmq_pubsub.h) and says so in a
// presence file, <dir>/<uuid>.peer (its uuid, process, port, account, server and character), written when it starts
// and again when one of those changes. While it runs it holds <dir>/<uuid>.lock (platform::HeldLock), which the
// system lets go when the process ends, a crash included: a .peer whose .lock no one holds is a client gone, and the
// first client to see it removes both. Every client reads the others' files (scan_every) and subscribes to their
// publishers. An actors' message to one client goes on the topic "u<uuid>", to all on "a"; each client subscribes to
// both of its own. A broadcast command goes to all on "c", which has a queue of its own (receive_commands): the actors
// never see one, and nothing a script sends can arrive as one. A client with either switched off does not subscribe to
// it, and says so in its presence file.
//
// All of it, the sockets and the files, runs on the network's own thread. The main thread only queues: send() and
// announce() hand their work over and wake the thread, receive() takes what it queued, peers() copies its list.
//
// Loopback only: other machines cannot connect (docs/plugins.md "Actors"). Any program of the same user can read the
// presence files and listen in, as it can read the rest of Hailstone's folder.

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "net/actor_bus.h"

namespace hailstone::core { class LoopWake; }

namespace hailstone::net::actors {

struct MeshOptions {
    std::filesystem::path dir;                     // the presence files (platform::data_dir() / "actors")
    std::string host = "127.0.0.1";                // where the publisher binds and the others are reached
    std::chrono::milliseconds scan_every{1000};    // how often the others' files are read
    bool messages = true;                          // takes the actors' messages (config actors.network)
    bool commands = false;                         // takes the broadcast commands (config broadcast.network)
    // Hailstone's: notified (from the network thread) when something is queued to receive, so the owner's loop can
    // wait on it (core/loop_wake.h; the headless box). Null: none. It must outlive the network.
    core::LoopWake* wake = nullptr;
};

// What a presence file says.
struct Presence {
    Identity id;
    std::uint16_t port = 0;
    bool messages = true;  // it takes the actors' messages: a file without the line does (versions before it)
    bool commands = false; // it takes the broadcast commands: a file without the line does not
    bool operator==(const Presence&) const = default;
};
std::string presence_text(const Presence& p);
// nullopt for text that is not a presence file (no uuid or port, or not the format's first line).
std::optional<Presence> parse_presence(std::string_view text);

// Broadcast commands waiting for receive_commands(); past it the oldest go.
inline constexpr std::size_t kMaxQueuedCommands = 1000;

class MeshNetwork final : public Network {
public:
    // The folder made, the publisher bound and the thread started; nullptr (and `error`) when any fails.
    static std::unique_ptr<MeshNetwork> open(MeshOptions options, std::string& error);
    ~MeshNetwork() override; // the thread removes this client's files and ends

    void announce(const Identity& self) override;
    void tick() override {} // (the thread keeps the network up)
    std::vector<Identity> peers() const override;
    void send(const std::string& uuid, std::vector<std::byte> bytes) override;
    std::vector<std::vector<std::byte>> receive() override;

    // The broadcast commands' side: the clients that take them, one sent to all of those, and what arrived since the
    // last call. On the main thread, as the rest.
    std::vector<Identity> command_peers() const;
    void send_command(std::vector<std::byte> bytes);
    std::vector<std::vector<std::byte>> receive_commands();

    std::uint16_t port() const;
    // Tests: waits up to wait_ms for something to receive; has the thread scan the folder now and waits for it
    // (false: not within wait_ms).
    void wait(int wait_ms);
    bool scan_now(int wait_ms = 5000);

private:
    struct State;
    MeshNetwork();
    std::unique_ptr<State> state_;
};

// The post office's side of a mesh it shares with the broadcast commands. The mesh's owner says who the client is
// (MeshNetwork::announce), whether or not there is a post office on it: announce() here does nothing.
class MeshMessages final : public Network {
public:
    explicit MeshMessages(std::shared_ptr<MeshNetwork> mesh) : mesh_(std::move(mesh)) {}
    void announce(const Identity&) override {}
    void tick() override { mesh_->tick(); }
    std::vector<Identity> peers() const override { return mesh_->peers(); }
    void send(const std::string& uuid, std::vector<std::byte> bytes) override { mesh_->send(uuid, std::move(bytes)); }
    std::vector<std::vector<std::byte>> receive() override { return mesh_->receive(); }

private:
    std::shared_ptr<MeshNetwork> mesh_;
};

} // namespace hailstone::net::actors
