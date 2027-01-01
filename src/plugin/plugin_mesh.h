#pragma once

// Host implementation of HailstoneMeshV1 (get_service(host, "mesh", 1)):
// - Provided kept values (Provide / Update / Withdraw) with reusable host buffers
// - One-shot events (Publish)
// - Exact and prefix ("foo/") subscriptions with Latest / View / LatestAll / Peers
// - Questions and answers (Ask / AskAll / Cancel / Handle / Answer / Refuse)
//
// Runs on the client's main thread inside Automation::frame(), before plugins' OnPulse.
// Every plugin hears its own provides/publishes/asks locally even with no mesh attached.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "hailstone_plugin.h"

namespace hailstone::plugin {

struct PluginMeshPeer {
    std::string uuid;
    std::string server;
    std::string character;
};

struct PluginMeshTransport {
    std::string self_uuid;
    std::function<void(std::string topic, std::vector<std::byte> bytes)> send;
    std::function<std::vector<std::pair<std::string, std::vector<std::byte>>>()> receive;
    std::function<std::vector<PluginMeshPeer>()> peers;
    std::function<void(std::string topic_prefix)> subscribe;
    std::function<void(std::string topic_prefix)> unsubscribe;
};

class PluginMesh {
public:
    static constexpr std::size_t kMaxNameBytes = 64;
    static constexpr std::size_t kMaxProvidesPerPlugin = 1000;
    static constexpr std::size_t kMaxSubsPerPlugin = 256;
    static constexpr std::size_t kMaxPendingPerPlugin = 1000;
    static constexpr std::uint32_t kMinIntervalMs = 10;
    static constexpr std::uint32_t kDefaultTimeoutMs = 5000;
    static constexpr std::uint32_t kMaxTimeoutMs = 600000;

    explicit PluginMesh(PluginMeshTransport transport = {});
    ~PluginMesh();

    static bool valid_name(std::string_view name);
    static std::string lower_ascii(std::string_view text);

    // Advances timers, collects due Provide buffers, drains incoming mesh envelopes, expires timed-out questions,
    // and dispatches callbacks. Call once per frame on the main thread.
    void frame(std::uint64_t now_ms, std::string server, std::string character);

    // Removes all provides, subscriptions, handlers, pending questions, and local kept values for `owner`.
    void forget_owner(std::string_view owner);

    // Returns the HailstoneMeshV1 function table shared across plugins.
    const HailstoneMeshV1* table() const { return &table_; }

    // Direct host entry points (owner is the calling plugin's name).
    bool provide(std::string_view owner, std::string_view topic, std::uint32_t interval_ms, HailstoneMeshFillFn fill,
                 void* user);
    bool update(std::string_view owner, std::string_view topic);
    bool publish(std::string_view owner, std::string_view topic, const void* data, std::uint32_t data_size);
    bool withdraw(std::string_view owner, std::string_view topic);
    std::uint64_t subscribe(std::string_view owner, std::string_view plugin, std::string_view topic,
                            HailstoneMeshFn fn, void* user);
    bool unsubscribe(std::string_view owner, std::uint64_t token);
    int latest(std::string_view owner, std::string_view plugin, std::string_view character, std::string_view topic,
               void* out, std::uint32_t out_size, std::uint32_t* age_ms, std::uint64_t* version);
    bool view(std::string_view owner, std::string_view plugin, std::string_view character, std::string_view topic,
              HailstoneMeshFn fn, void* user);
    int latest_all(std::string_view owner, std::string_view plugin, std::string_view topic, HailstoneMeshFn fn,
                   void* user);
    std::uint64_t ask(std::string_view owner, std::string_view plugin, std::string_view character,
                      std::string_view question, const void* data, std::uint32_t data_size, std::uint32_t timeout_ms,
                      HailstoneMeshFn fn, void* user);
    std::uint64_t ask_all(std::string_view owner, std::string_view plugin, std::string_view question, const void* data,
                          std::uint32_t data_size, std::uint32_t timeout_ms, HailstoneMeshFn fn, void* user);
    bool cancel(std::string_view owner, std::uint64_t id);
    bool handle(std::string_view owner, std::string_view question, HailstoneMeshFn fn, void* user);
    bool answer(std::string_view owner, std::uint64_t id, const void* data, std::uint32_t data_size);
    bool refuse(std::string_view owner, std::uint64_t id, std::string_view reason);
    int peers(std::string_view owner, HailstoneMeshFn fn, void* user);

private:
    struct ProvideEntry {
        std::string owner;
        std::string topic;       // lowercase
        std::uint32_t interval_ms = 1000;
        std::uint64_t next_due_ms = 0; // 0 = due on next frame
        HailstoneMeshFillFn fill = nullptr;
        void* user = nullptr;
        std::vector<std::byte> buffer; // reused across calls
    };

    struct SubEntry {
        std::uint64_t token = 0;
        std::string owner;
        std::string plugin; // lowercase
        std::string topic;  // lowercase; trailing '/' means prefix
        bool prefix = false;
        std::string wire_prefix;
        HailstoneMeshFn fn = nullptr;
        void* user = nullptr;
    };

    struct ValueKey {
        std::string plugin;    // lowercase
        std::string character; // lowercase
        std::string topic;     // lowercase
        auto operator<=>(const ValueKey&) const = default;
    };

    struct KeptValue {
        std::string plugin;
        std::string character;
        std::string topic;
        std::vector<std::byte> data; // NUL byte appended logically when lending
        std::uint64_t version = 0;
        std::uint64_t last_ms = 0;
    };

    struct PendingAsk {
        std::uint64_t id = 0;
        std::string owner;
        std::string plugin;
        std::string question;
        std::uint64_t deadline_ms = 0;
        bool ask_all = false;
        std::size_t remaining = 0; // for ask_all
        HailstoneMeshFn fn = nullptr;
        void* user = nullptr;
    };

    struct IncomingAsk {
        std::uint64_t id = 0;
        std::string owner;
        std::string from_uuid;
        std::string from_character;
        std::string question;
        bool local = false;
    };

    struct HandlerEntry {
        std::string owner;
        std::string question; // lowercase
        HailstoneMeshFn fn = nullptr;
        void* user = nullptr;
    };

    bool send_provide_entry(ProvideEntry& e);
    void deliver_value(const std::string& plugin, const std::string& character, const std::string& topic,
                       const std::vector<std::byte>& data, bool is_event);
    void handle_incoming_ask(std::uint64_t id, const std::string& from_uuid, const std::string& from_character,
                             const std::string& plugin, const std::string& question,
                             const std::vector<std::byte>& data, bool local);
    void handle_incoming_reply(std::uint64_t id, std::uint32_t result, const std::string& character,
                               const std::string& reason, const std::vector<std::byte>& data);
    void finish_ask(std::uint64_t id, std::uint32_t result, const std::string& character, const std::string& reason,
                    const std::vector<std::byte>& data);
    void wire_subscribe(const std::string& wire_prefix);
    void wire_unsubscribe(const std::string& wire_prefix);
    std::string resolve_plugin(std::string_view owner, std::string_view plugin) const;

    PluginMeshTransport transport_;
    std::string server_;
    std::string character_;
    std::uint64_t now_ms_ = 0;
    std::uint64_t next_token_ = 1;
    std::uint64_t next_version_ = 1;
    std::uint64_t next_ask_id_ = 1;

    std::vector<ProvideEntry> provides_;
    std::vector<SubEntry> subs_;
    std::map<std::string, std::uint32_t> wire_sub_refs_;
    std::map<ValueKey, KeptValue> values_;
    std::map<std::uint64_t, PendingAsk> pending_asks_;
    std::map<std::uint64_t, IncomingAsk> incoming_asks_;
    std::vector<HandlerEntry> handlers_;
    HailstoneMeshV1 table_{};
};

} // namespace hailstone::plugin
