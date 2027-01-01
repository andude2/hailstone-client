#pragma once

// Wire encoding for plugin networking messages over the shared actor mesh (net/actor_mesh.h):
//   p/<plugin>/<topic>  kept values (Provide/Update) and events (Publish)
//   q<uuid>             questions and answers (Ask/AskAll/Answer/Refuse/NotFound)
// Encoded with core/byte_io.h; decoders reject truncated or oversized input.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace hailstone::net::plugin_mesh {

inline constexpr std::size_t kMaxNameBytes = 64;
inline constexpr std::size_t kMaxFieldBytes = 256;
inline constexpr std::size_t kMaxPayloadBytes = 16u * 1024u * 1024u;

enum class MessageKind : std::uint8_t {
    Value = 0,    // kept state (Provide / Update)
    Event = 1,    // one-shot event (Publish)
    Ask = 2,      // question to a character's plugin
    Answer = 3,   // reply data
    Refuse = 4,   // reply refusal reason
    NotFound = 5, // target plugin or handler missing
};

struct Message {
    MessageKind kind = MessageKind::Value;
    std::uint64_t id = 0;       // question/reply correlation id
    std::string from_uuid;      // sender client uuid (for routing replies to q<uuid>)
    std::string plugin;         // owning plugin name
    std::string server;         // verbatim server name
    std::string character;      // sender character name
    std::string name;           // topic or question name (or refusal reason on Refuse)
    std::vector<std::byte> data;
};

std::vector<std::byte> encode_plugin_message(const Message& m);
std::optional<Message> decode_plugin_message(std::span<const std::byte> bytes);

} // namespace hailstone::net::plugin_mesh
