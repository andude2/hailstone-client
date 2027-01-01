#include "net/plugin_message.h"

#include <array>
#include <cstring>

#include "core/byte_io.h"

namespace hailstone::net::plugin_mesh {
namespace {

constexpr std::array<std::byte, 4> kMagic = {std::byte{'H'}, std::byte{'P'}, std::byte{'M'}, std::byte{'1'}};
constexpr std::uint8_t kVersion = 1;

bool put_text(ByteWriter& w, const std::string& text, std::size_t limit) {
    if (text.size() > limit) return false;
    w.le(static_cast<std::uint16_t>(text.size()));
    if (!text.empty()) w.bytes(std::span(reinterpret_cast<const std::byte*>(text.data()), text.size()));
    return true;
}

bool read_text(ByteReader& r, std::size_t limit, std::string& out) {
    const auto len = r.le<std::uint16_t>();
    if (len > limit) return false;
    const auto bytes = r.bytes(len);
    out.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    return true;
}

} // namespace

std::vector<std::byte> encode_plugin_message(const Message& m) {
    if (m.data.size() > kMaxPayloadBytes) return {};
    ByteWriter w;
    w.bytes(kMagic);
    w.le(kVersion);
    w.le(static_cast<std::uint8_t>(m.kind));
    w.le(m.id);
    if (!put_text(w, m.from_uuid, kMaxFieldBytes) || !put_text(w, m.plugin, kMaxNameBytes) ||
        !put_text(w, m.server, kMaxFieldBytes) || !put_text(w, m.character, kMaxFieldBytes) ||
        !put_text(w, m.name, kMaxFieldBytes)) {
        return {};
    }
    w.le(static_cast<std::uint32_t>(m.data.size()));
    if (!m.data.empty()) w.bytes(m.data);
    return w.take();
}

std::optional<Message> decode_plugin_message(std::span<const std::byte> bytes) {
    try {
        ByteReader r(bytes);
        const auto magic = r.bytes(kMagic.size());
        if (std::memcmp(magic.data(), kMagic.data(), kMagic.size()) != 0) return std::nullopt;
        if (r.le<std::uint8_t>() != kVersion) return std::nullopt;
        const auto raw_kind = r.le<std::uint8_t>();
        if (raw_kind > static_cast<std::uint8_t>(MessageKind::NotFound)) return std::nullopt;
        Message m;
        m.kind = static_cast<MessageKind>(raw_kind);
        m.id = r.le<std::uint64_t>();
        if (!read_text(r, kMaxFieldBytes, m.from_uuid) || !read_text(r, kMaxNameBytes, m.plugin) ||
            !read_text(r, kMaxFieldBytes, m.server) || !read_text(r, kMaxFieldBytes, m.character) ||
            !read_text(r, kMaxFieldBytes, m.name)) {
            return std::nullopt;
        }
        const auto data_size = r.le<std::uint32_t>();
        if (data_size > kMaxPayloadBytes) return std::nullopt;
        const auto payload = r.bytes(data_size);
        m.data.assign(payload.begin(), payload.end());
        if (!r.empty()) return std::nullopt;
        return m;
    } catch (...) {
        return std::nullopt;
    }
}

} // namespace hailstone::net::plugin_mesh
