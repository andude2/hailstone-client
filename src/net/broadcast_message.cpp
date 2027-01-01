#include "net/broadcast_message.h"

#include <algorithm>
#include <stdexcept>
#include <string_view>

#include "core/byte_io.h"

namespace hailstone::net::broadcast {

namespace {

constexpr std::uint8_t kVersion = 1;

enum Flag : std::uint8_t {
    kRestricted = 1u << 0,
    kSameZone = 1u << 1,
    kDirect = 1u << 2,
    kNamed = 1u << 3,
    kKnownFlags = kRestricted | kSameZone | kDirect | kNamed,
};

void put_text(ByteWriter& w, std::string_view s, std::size_t limit) {
    s = s.substr(0, std::min(s.size(), limit));
    w.le(static_cast<std::uint16_t>(s.size()));
    w.bytes(std::as_bytes(std::span(s.data(), s.size())));
}

std::string get_text(ByteReader& r, std::size_t limit) {
    const auto n = r.le<std::uint16_t>();
    if (n > limit) throw std::out_of_range("broadcast: field too long");
    const auto b = r.bytes(n);
    return std::string(reinterpret_cast<const char*>(b.data()), b.size());
}

} // namespace

std::vector<std::byte> encode(const Message& m) {
    ByteWriter w;
    w.le(kVersion);
    unsigned flags = 0;
    if (m.restricted) flags |= kRestricted;
    if (m.same_zone) flags |= kSameZone;
    if (m.direct) flags |= kDirect;
    if (m.names) flags |= kNamed;
    w.le(static_cast<std::uint8_t>(flags));
    w.le(m.caps);
    put_text(w, m.sender, kMaxName);
    put_text(w, m.server, kMaxName);
    put_text(w, m.caller, kMaxName);
    put_text(w, m.channel, kMaxName);
    if (m.names) {
        const std::size_t count = std::min(m.names->size(), kMaxNames);
        w.le(static_cast<std::uint16_t>(count));
        for (std::size_t i = 0; i < count; ++i) put_text(w, (*m.names)[i], kMaxName);
    }
    put_text(w, m.line, kMaxLine);
    return w.take();
}

std::optional<Message> decode(std::span<const std::byte> bytes) {
    try {
        ByteReader r(bytes);
        if (r.le<std::uint8_t>() != kVersion) return std::nullopt;
        const unsigned flags = r.le<std::uint8_t>();
        if (flags & ~static_cast<unsigned>(kKnownFlags)) return std::nullopt;
        Message m;
        m.restricted = (flags & kRestricted) != 0;
        m.same_zone = (flags & kSameZone) != 0;
        m.direct = (flags & kDirect) != 0;
        m.caps = r.le<std::uint32_t>();
        m.sender = get_text(r, kMaxName);
        m.server = get_text(r, kMaxName);
        m.caller = get_text(r, kMaxName);
        m.channel = get_text(r, kMaxName);
        if (flags & kNamed) {
            const auto count = r.le<std::uint16_t>();
            if (count > kMaxNames) return std::nullopt;
            auto& names = m.names.emplace();
            for (std::uint16_t i = 0; i < count; ++i) names.push_back(get_text(r, kMaxName));
        }
        m.line = get_text(r, kMaxLine);
        if (!r.empty() || m.sender.empty() || m.line.empty()) return std::nullopt;
        return m;
    } catch (const std::out_of_range&) {
        return std::nullopt;
    }
}

} // namespace hailstone::net::broadcast
