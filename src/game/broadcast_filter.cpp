#include "game/broadcast_filter.h"

#include <cstddef>
#include <iterator>

#include "core/ascii_case.h"
#include "game/eq_names.h"

namespace hailstone::game {

namespace {

constexpr std::string_view kKinds[] = {"/only|", "/not|", "/include|", "/exclude|"};

bool is_filter(std::string_view token) {
    for (std::string_view kind : kKinds)
        if (istarts_with(token, kind)) return true;
    return false;
}

// One word of a line, or several between quotes: `raw` as written, `text` without the quotes, `gap` the spaces before.
struct Token {
    std::string_view gap, raw, text;
};

// The next token; false at the end of the line. As E3 reads them, a quote opens only at a token's start and closes
// only at one's end (before a space or the end of the line), so one inside a word is part of it.
bool next_token(std::string_view& rest, Token& t) {
    std::size_t start = 0;
    while (start < rest.size() && rest[start] == ' ') ++start;
    t.gap = rest.substr(0, start);
    rest.remove_prefix(start);
    if (rest.empty()) return false;
    std::size_t end = 0;
    if (rest.front() == '"') {
        end = 1;
        while (end < rest.size() && !(rest[end] == '"' && (end + 1 == rest.size() || rest[end + 1] == ' '))) ++end;
        t.text = rest.substr(1, end - 1);
        if (end < rest.size()) ++end; // the closing quote
    } else {
        while (end < rest.size() && rest[end] != ' ') ++end;
        t.text = rest.substr(0, end);
    }
    t.raw = rest.substr(0, end);
    rest.remove_prefix(end);
    return true;
}

template <typename Fn> void each_word(std::string_view text, Fn&& fn) {
    while (!text.empty()) {
        const auto end = text.find(' ');
        if (end != 0) fn(text.substr(0, end));
        if (end == std::string_view::npos) return;
        text.remove_prefix(end + 1);
    }
}

// The stock classes of E3's groups (Data/Class.cs): 1 WAR, 2 CLR, 3 PAL, 4 RNG, 5 SHD, 6 DRU, 7 MNK, 8 BRD, 9 ROG,
// 10 SHM, 11 NEC, 12 WIZ, 13 MAG, 14 ENC, 15 BST, 16 BER.
struct ClassGroup {
    std::string_view name;
    std::uint32_t classes; // a bit for each class id
};

template <typename... Ids> constexpr std::uint32_t class_bits(Ids... ids) { return ((1u << ids) | ...); }

constexpr ClassGroup kGroups[] = {
    {"Healers", class_bits(2, 6, 10)},       {"Tanks", class_bits(1, 3, 5)},
    {"Melee", class_bits(4, 7, 8, 9, 15, 16)}, {"Casters", class_bits(11, 12, 13, 14)},
    {"Ranged", class_bits(4, 11, 12, 13, 14)}, {"Plate", class_bits(1, 2, 3, 5, 8)},
    {"Chain", class_bits(4, 9, 10, 16)},     {"Leather", class_bits(6, 7, 15)},
    {"Silk", class_bits(11, 12, 13, 14)},
};

bool in_class_group(std::string_view word, std::uint32_t stock_class) {
    if (stock_class >= 32) return false;
    for (const ClassGroup& g : kGroups)
        if (iequals(word, g.name)) return ((g.classes >> stock_class) & 1u) != 0;
    return false;
}

// How closely a filter names the character.
enum Closeness { kNotNamed = 0, kByClass = 1, kByName = 2 };

Closeness closeness(std::string_view who, std::string_view name, std::uint32_t class_id) {
    Closeness best = kNotNamed;
    each_word(who, [&](std::string_view word) {
        if (iequals(word, name)) best = kByName;
        else if (best == kNotNamed &&
                 (iequals(word, stock_class_short_name(class_id)) || iequals(word, class_short_name(class_id)) ||
                  in_class_group(word, rules_class(class_id))))
            best = kByClass;
    });
    return best;
}

} // namespace

BroadcastLine split_broadcast_filters(std::string_view line) {
    BroadcastLine out;
    Token t;
    while (next_token(line, t)) {
        if (is_filter(t.text)) {
            out.filters.emplace_back(t.text);
            continue;
        }
        if (!out.command.empty()) out.command += t.gap;
        out.command += t.raw;
    }
    return out;
}

std::string name_me_in_filters(std::string_view line, std::string_view name) {
    std::string out;
    Token t;
    while (next_token(line, t)) {
        out += t.gap;
        if (!is_filter(t.text)) {
            out += t.raw;
            continue;
        }
        const auto bar = t.text.find('|') + 1;
        std::string filter(t.text.substr(0, bar));
        bool first = true;
        each_word(t.text.substr(bar), [&](std::string_view word) {
            if (!first) filter += ' ';
            first = false;
            filter += iequals(word, "me") ? name : word;
        });
        const bool quoted = t.raw.front() == '"';
        if (quoted) out += '"';
        out += filter;
        if (quoted) out += '"';
    }
    return out;
}

bool broadcast_filters_take(std::span<const std::string> filters, std::string_view name, std::uint32_t class_id) {
    // The last filter of a kind counts, as in E3; /not does nothing beside /only.
    std::string_view who[std::size(kKinds)];
    bool given[std::size(kKinds)] = {};
    for (const std::string& f : filters)
        for (std::size_t k = 0; k < std::size(kKinds); ++k)
            if (istarts_with(f, kKinds[k])) {
                who[k] = std::string_view(f).substr(kKinds[k].size());
                given[k] = true;
            }
    enum { kOnly, kNot, kInclude, kExclude };
    bool take = true;
    Closeness by = kNotNamed; // how closely what decided so far named the character
    if (given[kOnly]) {
        by = closeness(who[kOnly], name, class_id);
        take = by != kNotNamed;
    } else if (given[kNot]) {
        by = closeness(who[kNot], name, class_id);
        take = by == kNotNamed;
    }
    if (const Closeness c = closeness(who[kInclude], name, class_id); c != kNotNamed && c >= by) {
        take = true;
        by = c;
    }
    if (const Closeness c = closeness(who[kExclude], name, class_id); c != kNotNamed && c >= by) take = false;
    return take;
}

std::string delay_macros(std::string_view line) {
    std::string out;
    for (std::size_t i = 0; i < line.size(); ++i) {
        out += line[i];
        if (line.substr(i).starts_with("${")) out += '\\';
    }
    return out;
}

std::string expand_delayed_macros(std::string_view line, const std::function<std::string(std::string_view)>& expand) {
    constexpr std::string_view kOpen = "$\\{";
    std::string out;
    for (;;) {
        const auto at = line.find(kOpen);
        out += line.substr(0, at);
        if (at == std::string_view::npos) return out;
        line.remove_prefix(at);
        // Its end: the '}' that closes it, those of the $\{ inside it passed.
        std::size_t end = kOpen.size();
        int depth = 1;
        while (end < line.size() && depth > 0) {
            if (line.substr(end).starts_with(kOpen)) {
                ++depth;
                end += kOpen.size();
                continue;
            }
            if (line[end] == '}') --depth;
            ++end;
        }
        const std::string_view whole = line.substr(0, end);
        if (depth > 0 || whole.find("${") != std::string_view::npos) {
            out += kOpen;
            line.remove_prefix(kOpen.size());
            continue;
        }
        std::string expression(whole);
        for (std::size_t i = expression.find(kOpen); i != std::string::npos; i = expression.find(kOpen, i))
            expression.erase(i + 1, 1);
        out += expand(expression);
        line.remove_prefix(end);
    }
}

} // namespace hailstone::game
