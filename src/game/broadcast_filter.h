#pragma once

// The filters of a broadcast command (/hsbc ..., app/broadcast_commands.h), which choose the characters that run it:
//   /only|<who>      nobody but these
//   /not|<who>       everybody but these
//   /include|<who>   these too, though /only or /not leaves them out
//   /exclude|<who>   not these, though the others let them in
// <who> is words separated by spaces, in any case: a character's name, a class's short name (WAR), or one of the
// groups Healers, Tanks, Melee, Casters, Ranged, Plate, Chain, Leather and Silk. With more than one word the filter is
// in quotes: /stand "/only|toon01 war clr".
//
// They are E3Next's (e3util.FilterMe, Data/Class.cs), with two differences. A filter that names the character counts
// over one that names its class or group, whichever filters they are; E3 stops at the first class it finds, so that
// "/only|clr" "/exclude|Bob" still reaches the cleric Bob. And /exclude works without /only or /not.

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hailstone::game {

struct BroadcastLine {
    std::string command;              // the line without its filters, everything else as written (quotes too)
    std::vector<std::string> filters; // "/only|toon01 war clr", without their quotes
};
BroadcastLine split_broadcast_filters(std::string_view line);

// The line with each "me" in its filters replaced by `name`: who "me" is, the sender knows and the others do not.
std::string name_me_in_filters(std::string_view line, std::string_view name);

// Whether the character `name` of class `class_id` is one the filters choose. No filter chooses everyone.
bool broadcast_filters_take(std::span<const std::string> filters, std::string_view name, std::uint32_t class_id);

// The line with each $\{...} replaced by `expand`("${...}"): E3's way to have an expression read by the client that
// runs the line, not the one that sends it. Any "${" already in the line is a value's text and stays as it is, and so
// does a $\{ that is not closed or that holds such text.
std::string expand_delayed_macros(std::string_view line, const std::function<std::string(std::string_view)>& expand);

// The line with each ${...} written $\{...}, so the clients that run it read it: a line sent under /noparse.
std::string delay_macros(std::string_view line);

} // namespace hailstone::game
