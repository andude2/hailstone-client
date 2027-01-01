#include "plugin/plugin_mesh.h"

#include <algorithm>
#include <cstring>
#include <limits>

#include "core/log.h"
#include "net/plugin_message.h"

namespace hailstone::plugin {
namespace {

bool is_name_char(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' ||
           c == '.' || c == '/';
}

std::string wire_topic_for(std::string_view plugin_lower, std::string_view topic_lower) {
    std::string out;
    out.reserve(2 + plugin_lower.size() + 1 + topic_lower.size());
    out.append("p/");
    out.append(plugin_lower);
    out.push_back('/');
    out.append(topic_lower);
    return out;
}

int grow_vector_buffer(HailstoneMeshBuffer* b, uint32_t more) {
    if (!b || !b->data) return 0;
    if (b->size > HAILSTONE_MESH_MAX_BYTES || more > HAILSTONE_MESH_MAX_BYTES - b->size) return 0;
    auto* vec = static_cast<std::vector<std::byte>*>(b->data);
    // Note: b->data holds the raw vec pointer only in our wrapper struct below; see GrowBuffer.
    (void)vec;
    return 0;
}

struct GrowBuffer {
    HailstoneMeshBuffer api{};
    std::vector<std::byte>* storage = nullptr;

    static int grow(HailstoneMeshBuffer* b, uint32_t more) {
        auto* self = reinterpret_cast<GrowBuffer*>(b);
        if (!self->storage) return 0;
        if (b->size > HAILSTONE_MESH_MAX_BYTES || more > HAILSTONE_MESH_MAX_BYTES - b->size) return 0;
        const std::size_t need = static_cast<std::size_t>(b->size) + static_cast<std::size_t>(more);
        const std::size_t next =
            std::min<std::size_t>(HAILSTONE_MESH_MAX_BYTES, std::max<std::size_t>(need, std::max<std::size_t>(256, self->storage->capacity() * 2)));
        self->storage->resize(next);
        b->data = self->storage->data();
        b->capacity = static_cast<uint32_t>(self->storage->size());
        return 1;
    }
};

std::string_view cstr(const char* s) { return s ? std::string_view(s) : std::string_view(); }

} // namespace

PluginMesh::PluginMesh(PluginMeshTransport transport) : transport_(std::move(transport)) {
    table_.size = sizeof(HailstoneMeshV1);
}

PluginMesh::~PluginMesh() {
    for (const auto& [prefix, refs] : wire_sub_refs_) {
        if (refs > 0 && transport_.unsubscribe) transport_.unsubscribe(prefix);
    }
    (void)grow_vector_buffer;
}

bool PluginMesh::valid_name(std::string_view name) {
    if (name.empty() || name.size() > kMaxNameBytes) return false;
    for (char ch : name) {
        if (!is_name_char(static_cast<unsigned char>(ch))) return false;
    }
    return true;
}

std::string PluginMesh::lower_ascii(std::string_view text) {
    std::string out(text);
    for (char& ch : out) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return out;
}

std::string PluginMesh::resolve_plugin(std::string_view owner, std::string_view plugin) const {
    return lower_ascii(plugin.empty() ? owner : plugin);
}

void PluginMesh::wire_subscribe(const std::string& wire_prefix) {
    auto& count = wire_sub_refs_[wire_prefix];
    if (count++ == 0 && transport_.subscribe) transport_.subscribe(wire_prefix);
}

void PluginMesh::wire_unsubscribe(const std::string& wire_prefix) {
    auto it = wire_sub_refs_.find(wire_prefix);
    if (it == wire_sub_refs_.end()) return;
    if (--it->second == 0) {
        if (transport_.unsubscribe) transport_.unsubscribe(it->first);
        wire_sub_refs_.erase(it);
    }
}

bool PluginMesh::provide(std::string_view owner, std::string_view topic, std::uint32_t interval_ms,
                         HailstoneMeshFillFn fill, void* user) {
    if (owner.empty() || !valid_name(topic) || topic.back() == '/' || !fill) return false;
    if (interval_ms < kMinIntervalMs) interval_ms = kMinIntervalMs;
    const std::string own = lower_ascii(owner);
    const std::string top = lower_ascii(topic);
    for (auto& e : provides_) {
        if (e.owner == own && e.topic == top) {
            e.interval_ms = interval_ms;
            e.fill = fill;
            e.user = user;
            e.next_due_ms = 0; // first call runs on next frame
            return true;
        }
    }
    const std::size_t count = static_cast<std::size_t>(
        std::count_if(provides_.begin(), provides_.end(), [&](const ProvideEntry& e) { return e.owner == own; }));
    if (count >= kMaxProvidesPerPlugin) return false;
    ProvideEntry e;
    e.owner = own;
    e.topic = top;
    e.interval_ms = interval_ms;
    e.next_due_ms = 0;
    e.fill = fill;
    e.user = user;
    e.buffer.resize(256);
    provides_.push_back(std::move(e));
    return true;
}

bool PluginMesh::send_provide_entry(ProvideEntry& e) {
    if (!e.fill || character_.empty()) return false;
    if (e.buffer.empty()) e.buffer.resize(256);
    GrowBuffer gb;
    gb.storage = &e.buffer;
    gb.api.data = e.buffer.data();
    gb.api.size = 0;
    gb.api.capacity = static_cast<uint32_t>(e.buffer.size());
    gb.api.grow = &GrowBuffer::grow;
    if (!e.fill(e.user, &gb.api)) return false;
    if (gb.api.size > HAILSTONE_MESH_MAX_BYTES) return false;
    std::vector<std::byte> payload(e.buffer.begin(), e.buffer.begin() + gb.api.size);
    e.next_due_ms = now_ms_ + e.interval_ms;

    // Self hears its own kept values locally.
    deliver_value(e.owner, character_, e.topic, payload, false);

    if (transport_.send) {
        net::plugin_mesh::Message msg;
        msg.kind = net::plugin_mesh::MessageKind::Value;
        msg.from_uuid = transport_.self_uuid;
        msg.plugin = e.owner;
        msg.server = server_;
        msg.character = character_;
        msg.name = e.topic;
        msg.data = std::move(payload);
        auto wire = net::plugin_mesh::encode_plugin_message(msg);
        if (!wire.empty()) transport_.send(wire_topic_for(e.owner, e.topic), std::move(wire));
    }
    return true;
}

bool PluginMesh::update(std::string_view owner, std::string_view topic) {
    if (owner.empty() || topic.empty() || character_.empty()) return false;
    const std::string own = lower_ascii(owner);
    const std::string top = lower_ascii(topic);
    for (auto& e : provides_) {
        if (e.owner == own && e.topic == top) return send_provide_entry(e);
    }
    return false;
}

bool PluginMesh::publish(std::string_view owner, std::string_view topic, const void* data, std::uint32_t data_size) {
    if (owner.empty() || !valid_name(topic) || topic.back() == '/' || character_.empty()) return false;
    if (data_size > HAILSTONE_MESH_MAX_BYTES || (data_size > 0 && !data)) return false;
    const std::string own = lower_ascii(owner);
    const std::string top = lower_ascii(topic);
    std::vector<std::byte> payload(data_size);
    if (data_size > 0) std::memcpy(payload.data(), data, data_size);

    deliver_value(own, character_, top, payload, true);

    if (transport_.send) {
        net::plugin_mesh::Message msg;
        msg.kind = net::plugin_mesh::MessageKind::Event;
        msg.from_uuid = transport_.self_uuid;
        msg.plugin = own;
        msg.server = server_;
        msg.character = character_;
        msg.name = top;
        msg.data = std::move(payload);
        auto wire = net::plugin_mesh::encode_plugin_message(msg);
        if (!wire.empty()) transport_.send(wire_topic_for(own, top), std::move(wire));
    }
    return true;
}

bool PluginMesh::withdraw(std::string_view owner, std::string_view topic) {
    if (owner.empty() || topic.empty()) return false;
    const std::string own = lower_ascii(owner);
    const std::string top = lower_ascii(topic);
    bool removed = false;
    for (auto it = provides_.begin(); it != provides_.end();) {
        if (it->owner == own && it->topic == top) {
            it = provides_.erase(it);
            removed = true;
        } else {
            ++it;
        }
    }
    if (!character_.empty()) {
        const ValueKey key{own, lower_ascii(character_), top};
        if (values_.erase(key) > 0) removed = true;
    }
    return removed;
}

std::uint64_t PluginMesh::subscribe(std::string_view owner, std::string_view plugin, std::string_view topic,
                                    HailstoneMeshFn fn, void* user) {
    if (owner.empty() || !valid_name(topic)) return 0;
    const std::string own = lower_ascii(owner);
    const std::string target_plugin = resolve_plugin(owner, plugin);
    if (!valid_name(target_plugin)) return 0;
    const std::size_t count = static_cast<std::size_t>(
        std::count_if(subs_.begin(), subs_.end(), [&](const SubEntry& s) { return s.owner == own; }));
    if (count >= kMaxSubsPerPlugin) return 0;
    SubEntry s;
    s.token = next_token_++;
    s.owner = own;
    s.plugin = target_plugin;
    s.topic = lower_ascii(topic);
    s.prefix = s.topic.back() == '/';
    s.wire_prefix = wire_topic_for(s.plugin, s.topic);
    s.fn = fn;
    s.user = user;
    wire_subscribe(s.wire_prefix);
    subs_.push_back(std::move(s));
    return subs_.back().token;
}

bool PluginMesh::unsubscribe(std::string_view owner, std::uint64_t token) {
    if (owner.empty() || token == 0) return false;
    const std::string own = lower_ascii(owner);
    for (auto it = subs_.begin(); it != subs_.end(); ++it) {
        if (it->owner == own && it->token == token) {
            const std::string wire = it->wire_prefix;
            subs_.erase(it);
            wire_unsubscribe(wire);
            return true;
        }
    }
    return false;
}

int PluginMesh::latest(std::string_view owner, std::string_view plugin, std::string_view character,
                       std::string_view topic, void* out, std::uint32_t out_size, std::uint32_t* age_ms,
                       std::uint64_t* version) {
    if (owner.empty() || character.empty() || topic.empty()) return -1;
    const ValueKey key{resolve_plugin(owner, plugin), lower_ascii(character), lower_ascii(topic)};
    const auto it = values_.find(key);
    if (it == values_.end()) return -1;
    const auto& v = it->second;
    if (age_ms) *age_ms = now_ms_ >= v.last_ms ? static_cast<std::uint32_t>(now_ms_ - v.last_ms) : 0u;
    if (version) *version = v.version;
    const std::size_t n = v.data.size();
    if (out && out_size > 0 && n > 0) std::memcpy(out, v.data.data(), std::min<std::size_t>(n, out_size));
    return static_cast<int>(n);
}

bool PluginMesh::view(std::string_view owner, std::string_view plugin, std::string_view character,
                      std::string_view topic, HailstoneMeshFn fn, void* user) {
    if (owner.empty() || character.empty() || topic.empty() || !fn) return false;
    const ValueKey key{resolve_plugin(owner, plugin), lower_ascii(character), lower_ascii(topic)};
    const auto it = values_.find(key);
    if (it == values_.end()) return false;
    const auto& v = it->second;
    std::string padded;
    padded.reserve(v.data.size() + 1);
    padded.assign(reinterpret_cast<const char*>(v.data.data()), v.data.size());
    HailstoneMeshMessage m{};
    m.size = sizeof(m);
    m.plugin = v.plugin.c_str();
    m.character = v.character.c_str();
    m.name = v.topic.c_str();
    m.reason = "";
    m.data = padded.data();
    m.data_size = static_cast<uint32_t>(v.data.size());
    m.age_ms = now_ms_ >= v.last_ms ? static_cast<uint32_t>(now_ms_ - v.last_ms) : 0u;
    m.version = v.version;
    fn(user, &m);
    return true;
}

int PluginMesh::latest_all(std::string_view owner, std::string_view plugin, std::string_view topic, HailstoneMeshFn fn,
                           void* user) {
    if (owner.empty() || topic.empty() || !fn) return 0;
    const std::string p = resolve_plugin(owner, plugin);
    const std::string t = lower_ascii(topic);
    int count = 0;
    std::string padded;
    for (const auto& [key, v] : values_) {
        if (key.plugin != p || key.topic != t) continue;
        padded.assign(reinterpret_cast<const char*>(v.data.data()), v.data.size());
        HailstoneMeshMessage m{};
        m.size = sizeof(m);
        m.plugin = v.plugin.c_str();
        m.character = v.character.c_str();
        m.name = v.topic.c_str();
        m.reason = "";
        m.data = padded.data();
        m.data_size = static_cast<uint32_t>(v.data.size());
        m.age_ms = now_ms_ >= v.last_ms ? static_cast<uint32_t>(now_ms_ - v.last_ms) : 0u;
        m.version = v.version;
        fn(user, &m);
        ++count;
    }
    return count;
}

std::uint64_t PluginMesh::ask(std::string_view owner, std::string_view plugin, std::string_view character,
                              std::string_view question, const void* data, std::uint32_t data_size,
                              std::uint32_t timeout_ms, HailstoneMeshFn fn, void* user) {
    if (owner.empty() || character.empty() || !valid_name(question) || question.back() == '/' || !fn) return 0;
    if (data_size > HAILSTONE_MESH_MAX_BYTES || (data_size > 0 && !data)) return 0;
    const std::string own = lower_ascii(owner);
    const std::size_t pending_count = static_cast<std::size_t>(
        std::count_if(pending_asks_.begin(), pending_asks_.end(),
                      [&](const auto& kv) { return kv.second.owner == own; }));
    if (pending_count >= kMaxPendingPerPlugin) return 0;
    if (timeout_ms == 0) timeout_ms = kDefaultTimeoutMs;
    if (timeout_ms > kMaxTimeoutMs) timeout_ms = kMaxTimeoutMs;

    const std::string target_plugin = resolve_plugin(owner, plugin);
    const std::string target_char = lower_ascii(character);
    const std::string q = lower_ascii(question);
    std::vector<std::byte> payload(data_size);
    if (data_size > 0) std::memcpy(payload.data(), data, data_size);

    const std::uint64_t id = next_ask_id_++;
    PendingAsk ask_entry;
    ask_entry.id = id;
    ask_entry.owner = own;
    ask_entry.plugin = target_plugin;
    ask_entry.question = q;
    ask_entry.deadline_ms = now_ms_ + timeout_ms;
    ask_entry.fn = fn;
    ask_entry.user = user;
    pending_asks_[id] = ask_entry;

    // Self target: handle locally.
    if (!character_.empty() && lower_ascii(character_) == target_char) {
        handle_incoming_ask(id, transport_.self_uuid, character_, target_plugin, q, payload, true);
        return id;
    }

    // Remote target on the same server (verbatim server comparison).
    std::optional<PluginMeshPeer> found;
    if (transport_.peers) {
        for (const auto& peer : transport_.peers()) {
            if (peer.server == server_ && lower_ascii(peer.character) == target_char) {
                found = peer;
                break;
            }
        }
    }
    if (!found || !transport_.send) {
        finish_ask(id, HS_MESH_NOT_FOUND, std::string(character), "character not found on this server", {});
        return id;
    }

    net::plugin_mesh::Message msg;
    msg.kind = net::plugin_mesh::MessageKind::Ask;
    msg.id = id;
    msg.from_uuid = transport_.self_uuid;
    msg.plugin = target_plugin;
    msg.server = server_;
    msg.character = character_;
    msg.name = q;
    msg.data = std::move(payload);
    auto wire = net::plugin_mesh::encode_plugin_message(msg);
    if (!wire.empty()) transport_.send("q" + found->uuid, std::move(wire));
    return id;
}

std::uint64_t PluginMesh::ask_all(std::string_view owner, std::string_view plugin, std::string_view question,
                                  const void* data, std::uint32_t data_size, std::uint32_t timeout_ms,
                                  HailstoneMeshFn fn, void* user) {
    if (owner.empty() || !valid_name(question) || question.back() == '/' || !fn) return 0;
    if (data_size > HAILSTONE_MESH_MAX_BYTES || (data_size > 0 && !data)) return 0;
    const std::string own = lower_ascii(owner);
    const std::size_t pending_count = static_cast<std::size_t>(
        std::count_if(pending_asks_.begin(), pending_asks_.end(),
                      [&](const auto& kv) { return kv.second.owner == own; }));
    if (pending_count >= kMaxPendingPerPlugin) return 0;
    if (timeout_ms == 0) timeout_ms = kDefaultTimeoutMs;
    if (timeout_ms > kMaxTimeoutMs) timeout_ms = kMaxTimeoutMs;

    const std::string target_plugin = resolve_plugin(owner, plugin);
    const std::string q = lower_ascii(question);
    std::vector<std::byte> payload(data_size);
    if (data_size > 0) std::memcpy(payload.data(), data, data_size);

    // Snapshot peers at send time.
    std::vector<PluginMeshPeer> snapshot;
    if (transport_.peers) {
        for (const auto& peer : transport_.peers()) {
            if (peer.server == server_ && !peer.character.empty()) snapshot.push_back(peer);
        }
    }
    const bool include_self = !character_.empty();
    const std::uint64_t id = next_ask_id_++;
    PendingAsk entry;
    entry.id = id;
    entry.owner = own;
    entry.plugin = target_plugin;
    entry.question = q;
    entry.deadline_ms = now_ms_ + timeout_ms;
    entry.ask_all = true;
    entry.remaining = snapshot.size() + (include_self ? 1u : 0u);
    entry.fn = fn;
    entry.user = user;
    pending_asks_[id] = entry;

    if (entry.remaining == 0) {
        finish_ask(id, HS_MESH_FINISHED, {}, {}, {});
        return id;
    }

    if (include_self) handle_incoming_ask(id, transport_.self_uuid, character_, target_plugin, q, payload, true);
    if (transport_.send) {
        for (const auto& peer : snapshot) {
            net::plugin_mesh::Message msg;
            msg.kind = net::plugin_mesh::MessageKind::Ask;
            msg.id = id;
            msg.from_uuid = transport_.self_uuid;
            msg.plugin = target_plugin;
            msg.server = server_;
            msg.character = character_;
            msg.name = q;
            msg.data = payload;
            auto wire = net::plugin_mesh::encode_plugin_message(msg);
            if (!wire.empty()) transport_.send("q" + peer.uuid, std::move(wire));
        }
    }
    return id;
}

bool PluginMesh::cancel(std::string_view owner, std::uint64_t id) {
    if (owner.empty() || id == 0) return false;
    const std::string own = lower_ascii(owner);
    auto it = pending_asks_.find(id);
    if (it == pending_asks_.end() || it->second.owner != own) return false;
    pending_asks_.erase(it);
    return true;
}

bool PluginMesh::handle(std::string_view owner, std::string_view question, HailstoneMeshFn fn, void* user) {
    if (owner.empty() || !valid_name(question) || question.back() == '/') return false;
    const std::string own = lower_ascii(owner);
    const std::string q = lower_ascii(question);
    for (auto it = handlers_.begin(); it != handlers_.end(); ++it) {
        if (it->owner == own && it->question == q) {
            if (!fn) {
                handlers_.erase(it);
                return true;
            }
            it->fn = fn;
            it->user = user;
            return true;
        }
    }
    if (!fn) return true;
    handlers_.push_back({own, q, fn, user});
    return true;
}

bool PluginMesh::answer(std::string_view owner, std::uint64_t id, const void* data, std::uint32_t data_size) {
    if (owner.empty() || id == 0 || data_size > HAILSTONE_MESH_MAX_BYTES || (data_size > 0 && !data)) return false;
    auto it = incoming_asks_.find(id);
    if (it == incoming_asks_.end() || it->second.owner != lower_ascii(owner)) return false;
    const IncomingAsk inc = std::move(it->second);
    incoming_asks_.erase(it);
    std::vector<std::byte> payload(data_size);
    if (data_size > 0) std::memcpy(payload.data(), data, data_size);
    if (inc.local) {
        handle_incoming_reply(inc.id, HS_MESH_ANSWERED, character_, {}, payload);
    } else if (transport_.send) {
        net::plugin_mesh::Message msg;
        msg.kind = net::plugin_mesh::MessageKind::Answer;
        msg.id = inc.id;
        msg.from_uuid = transport_.self_uuid;
        msg.plugin = inc.owner;
        msg.server = server_;
        msg.character = character_;
        msg.name = inc.question;
        msg.data = std::move(payload);
        auto wire = net::plugin_mesh::encode_plugin_message(msg);
        if (!wire.empty()) transport_.send("q" + inc.from_uuid, std::move(wire));
    }
    return true;
}

bool PluginMesh::refuse(std::string_view owner, std::uint64_t id, std::string_view reason) {
    if (owner.empty() || id == 0) return false;
    auto it = incoming_asks_.find(id);
    if (it == incoming_asks_.end() || it->second.owner != lower_ascii(owner)) return false;
    const IncomingAsk inc = std::move(it->second);
    incoming_asks_.erase(it);
    const std::string why(reason.substr(0, 240));
    if (inc.local) {
        handle_incoming_reply(inc.id, HS_MESH_REFUSED, character_, why, {});
    } else if (transport_.send) {
        net::plugin_mesh::Message msg;
        msg.kind = net::plugin_mesh::MessageKind::Refuse;
        msg.id = inc.id;
        msg.from_uuid = transport_.self_uuid;
        msg.plugin = inc.owner;
        msg.server = server_;
        msg.character = character_;
        msg.name = why;
        auto wire = net::plugin_mesh::encode_plugin_message(msg);
        if (!wire.empty()) transport_.send("q" + inc.from_uuid, std::move(wire));
    }
    return true;
}

int PluginMesh::peers(std::string_view, HailstoneMeshFn fn, void* user) {
    if (!fn) return 0;
    int count = 0;
    if (!character_.empty()) {
        HailstoneMeshMessage m{};
        m.size = sizeof(m);
        m.plugin = "";
        m.character = character_.c_str();
        m.name = "";
        m.reason = "";
        m.data = "";
        fn(user, &m);
        ++count;
    }
    if (transport_.peers) {
        for (const auto& peer : transport_.peers()) {
            if (peer.server != server_ || peer.character.empty()) continue;
            HailstoneMeshMessage m{};
            m.size = sizeof(m);
            m.plugin = "";
            m.character = peer.character.c_str();
            m.name = "";
            m.reason = "";
            m.data = "";
            fn(user, &m);
            ++count;
        }
    }
    return count;
}

void PluginMesh::deliver_value(const std::string& plugin, const std::string& character, const std::string& topic,
                               const std::vector<std::byte>& data, bool is_event) {
    const std::string pl = lower_ascii(plugin);
    const std::string ch = lower_ascii(character);
    const std::string tp = lower_ascii(topic);
    bool changed = is_event;
    std::uint64_t version = 0;

    if (!is_event) {
        const ValueKey key{pl, ch, tp};
        auto it = values_.find(key);
        if (it == values_.end()) {
            KeptValue v;
            v.plugin = pl;
            v.character = character;
            v.topic = tp;
            v.data = data;
            v.version = next_version_++;
            v.last_ms = now_ms_;
            version = v.version;
            values_.emplace(key, std::move(v));
            changed = true;
        } else {
            it->second.last_ms = now_ms_;
            it->second.character = character;
            if (it->second.data != data) {
                it->second.data = data;
                it->second.version = next_version_++;
                changed = true;
            }
            version = it->second.version;
        }
    }
    if (!changed) return;

    // Copy matching callbacks in case a callback subscribes/unsubscribes.
    std::vector<SubEntry> matching;
    for (const auto& s : subs_) {
        if (!s.fn || s.plugin != pl) continue;
        if (s.prefix ? tp.starts_with(s.topic) : tp == s.topic) matching.push_back(s);
    }
    if (matching.empty()) return;
    std::string padded;
    padded.assign(reinterpret_cast<const char*>(data.data()), data.size());
    HailstoneMeshMessage m{};
    m.size = sizeof(m);
    m.plugin = pl.c_str();
    m.character = character.c_str();
    m.name = tp.c_str();
    m.reason = "";
    m.data = padded.data();
    m.data_size = static_cast<uint32_t>(data.size());
    m.age_ms = 0;
    m.version = version;
    for (const auto& s : matching) s.fn(s.user, &m);
}

void PluginMesh::handle_incoming_ask(std::uint64_t id, const std::string& from_uuid, const std::string& from_character,
                                     const std::string& plugin, const std::string& question,
                                     const std::vector<std::byte>& data, bool local) {
    const std::string pl = lower_ascii(plugin);
    const std::string q = lower_ascii(question);
    auto it = std::find_if(handlers_.begin(), handlers_.end(),
                           [&](const HandlerEntry& h) { return h.owner == pl && h.question == q; });
    if (it == handlers_.end() || !it->fn) {
        if (local) {
            handle_incoming_reply(id, HS_MESH_NOT_FOUND, character_, "no handler registered", {});
        } else if (transport_.send) {
            net::plugin_mesh::Message msg;
            msg.kind = net::plugin_mesh::MessageKind::NotFound;
            msg.id = id;
            msg.from_uuid = transport_.self_uuid;
            msg.plugin = pl;
            msg.server = server_;
            msg.character = character_;
            msg.name = "no handler registered";
            auto wire = net::plugin_mesh::encode_plugin_message(msg);
            if (!wire.empty()) transport_.send("q" + from_uuid, std::move(wire));
        }
        return;
    }
    // Use local-unique key for incoming_asks_ so two senders cannot collide.
    const std::uint64_t local_key = local ? id : (id | (std::uint64_t{1} << 63));
    incoming_asks_[local_key] = IncomingAsk{id, pl, from_uuid, from_character, q, local};
    std::string padded;
    padded.assign(reinterpret_cast<const char*>(data.data()), data.size());
    HailstoneMeshMessage m{};
    m.size = sizeof(m);
    m.id = local_key;
    m.plugin = pl.c_str();
    m.character = from_character.c_str();
    m.name = q.c_str();
    m.reason = "";
    m.data = padded.data();
    m.data_size = static_cast<uint32_t>(data.size());
    it->fn(it->user, &m);
}

void PluginMesh::handle_incoming_reply(std::uint64_t id, std::uint32_t result, const std::string& character,
                                       const std::string& reason, const std::vector<std::byte>& data) {
    finish_ask(id, result, character, reason, data);
}

void PluginMesh::finish_ask(std::uint64_t id, std::uint32_t result, const std::string& character,
                            const std::string& reason, const std::vector<std::byte>& data) {
    auto it = pending_asks_.find(id);
    if (it == pending_asks_.end()) return;
    const PendingAsk entry = it->second;
    if (entry.ask_all) {
        if (result != HS_MESH_FINISHED && result != HS_MESH_NOT_FOUND && entry.fn) {
            std::string padded;
            padded.assign(reinterpret_cast<const char*>(data.data()), data.size());
            HailstoneMeshMessage m{};
            m.size = sizeof(m);
            m.result = result;
            m.id = entry.id;
            m.plugin = entry.plugin.c_str();
            m.character = character.c_str();
            m.name = entry.question.c_str();
            m.reason = reason.c_str();
            m.data = padded.data();
            m.data_size = static_cast<uint32_t>(data.size());
            entry.fn(entry.user, &m);
        }
        auto still = pending_asks_.find(id);
        if (still == pending_asks_.end()) return;
        if (result == HS_MESH_FINISHED || still->second.remaining <= 1) {
            pending_asks_.erase(still);
            if (entry.fn) {
                HailstoneMeshMessage done{};
                done.size = sizeof(done);
                done.result = HS_MESH_FINISHED;
                done.id = entry.id;
                done.plugin = entry.plugin.c_str();
                done.character = "";
                done.name = entry.question.c_str();
                done.reason = "";
                done.data = "";
                entry.fn(entry.user, &done);
            }
        } else {
            --still->second.remaining;
        }
        return;
    }
    pending_asks_.erase(it);
    if (entry.fn) {
        std::string padded;
        padded.assign(reinterpret_cast<const char*>(data.data()), data.size());
        HailstoneMeshMessage m{};
        m.size = sizeof(m);
        m.result = result;
        m.id = entry.id;
        m.plugin = entry.plugin.c_str();
        m.character = character.c_str();
        m.name = entry.question.c_str();
        m.reason = reason.c_str();
        m.data = padded.data();
        m.data_size = static_cast<uint32_t>(data.size());
        entry.fn(entry.user, &m);
    }
}

void PluginMesh::frame(std::uint64_t now_ms, std::string server, std::string character) {
    now_ms_ = now_ms;
    if (server != server_ || character != character_) {
        server_ = std::move(server);
        character_ = std::move(character);
    }

    // 1. Drain incoming network envelopes.
    if (transport_.receive) {
        for (auto& [topic, bytes] : transport_.receive()) {
            (void)topic;
            auto msg = net::plugin_mesh::decode_plugin_message(bytes);
            if (!msg || msg->server != server_) continue;
            if (!transport_.self_uuid.empty() && msg->from_uuid == transport_.self_uuid) continue;
            switch (msg->kind) {
            case net::plugin_mesh::MessageKind::Value:
                deliver_value(msg->plugin, msg->character, msg->name, msg->data, false);
                break;
            case net::plugin_mesh::MessageKind::Event:
                deliver_value(msg->plugin, msg->character, msg->name, msg->data, true);
                break;
            case net::plugin_mesh::MessageKind::Ask:
                handle_incoming_ask(msg->id, msg->from_uuid, msg->character, msg->plugin, msg->name, msg->data, false);
                break;
            case net::plugin_mesh::MessageKind::Answer:
                handle_incoming_reply(msg->id, HS_MESH_ANSWERED, msg->character, {}, msg->data);
                break;
            case net::plugin_mesh::MessageKind::Refuse:
                handle_incoming_reply(msg->id, HS_MESH_REFUSED, msg->character, msg->name, {});
                break;
            case net::plugin_mesh::MessageKind::NotFound:
                handle_incoming_reply(msg->id, HS_MESH_NOT_FOUND, msg->character, msg->name, {});
                break;
            }
        }
    }

    // 2. Send due provided values.
    if (!character_.empty()) {
        for (auto& e : provides_) {
            if (e.next_due_ms == 0 || now_ms_ >= e.next_due_ms) (void)send_provide_entry(e);
        }
    }

    // 3. Expire timed-out pending asks.
    std::vector<std::uint64_t> expired;
    for (const auto& [id, entry] : pending_asks_) {
        if (now_ms_ >= entry.deadline_ms) expired.push_back(id);
    }
    for (std::uint64_t id : expired) finish_ask(id, HS_MESH_TIMED_OUT, {}, "timed out", {});
}

void PluginMesh::forget_owner(std::string_view owner) {
    if (owner.empty()) return;
    const std::string own = lower_ascii(owner);
    provides_.erase(std::remove_if(provides_.begin(), provides_.end(),
                                   [&](const ProvideEntry& e) { return e.owner == own; }),
                    provides_.end());
    handlers_.erase(std::remove_if(handlers_.begin(), handlers_.end(),
                                   [&](const HandlerEntry& h) { return h.owner == own; }),
                    handlers_.end());
    for (auto it = subs_.begin(); it != subs_.end();) {
        if (it->owner == own) {
            const std::string wire = it->wire_prefix;
            it = subs_.erase(it);
            wire_unsubscribe(wire);
        } else {
            ++it;
        }
    }
    for (auto it = pending_asks_.begin(); it != pending_asks_.end();) {
        if (it->second.owner == own) it = pending_asks_.erase(it);
        else ++it;
    }
    for (auto it = incoming_asks_.begin(); it != incoming_asks_.end();) {
        if (it->second.owner == own) it = incoming_asks_.erase(it);
        else ++it;
    }
    for (auto it = values_.begin(); it != values_.end();) {
        if (it->first.plugin == own) it = values_.erase(it);
        else ++it;
    }
    (void)cstr;
}

} // namespace hailstone::plugin
