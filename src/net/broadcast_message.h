#pragma once

// A broadcast command (/hsbc, /hsbcga ...: app/broadcast_commands.h) as one client sends it to the others on this
// machine, on the mesh's command topic (net/actor_mesh.h send_command). Every client gets every one and takes those
// that are for it. The format is Hailstone's own.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace hailstone::net::broadcast {

// Limits of the format: a name (a character, a world, a channel, an add-on), the names one is sent to, its line.
inline constexpr std::size_t kMaxName = 256;
inline constexpr std::size_t kMaxNames = 1000;
inline constexpr std::size_t kMaxLine = 8192;

struct Message {
    std::string sender, server; // the sender's character and its world: only that world's characters take it
    // An add-on or script sent it, not the player: it runs with no more than the sender's capabilities
    // (plugin/policy.h), under `caller`, the sender's name for it.
    bool restricted = false;
    std::uint32_t caps = 0;
    std::string caller;
    bool same_zone = false; // only for characters in the sender's zone, as each finds when it runs the line
    bool direct = false;    // to the one character named (/hsbct)
    // The characters it is for (the sender's group or raid as the sender saw it, or the one named); nullopt: all.
    std::optional<std::vector<std::string>> names;
    std::string channel; // only for characters that joined it; "" none
    std::string line;    // a command line, or text to show when it does not start with '/'
    bool operator==(const Message&) const = default;
};

// Names past their limits are cut and names past kMaxNames left out; the caller keeps `line` within kMaxLine.
std::vector<std::byte> encode(const Message& m);
// nullopt for bytes that are not a message (short, too long, a field past its limit, an unknown version or flag).
std::optional<Message> decode(std::span<const std::byte> bytes);

} // namespace hailstone::net::broadcast
