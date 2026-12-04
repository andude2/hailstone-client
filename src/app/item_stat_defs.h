#pragma once

// The item stats exposed by Advanced Inventory and shared across the crew inventory actors snapshot.

#include <cmath>
#include <span>

#include "net/item_packets.h"

namespace hailstone::app {

struct ItemStatDef {
    const char* key;
    const char* label;
    double (*get)(const net::Item&);
};

#define HAILSTONE_STAT(key, label, expr) {key, label, [](const net::Item& i) -> double { return static_cast<double>(expr); }}

inline std::span<const ItemStatDef> item_stat_defs() {
    static constexpr ItemStatDef kDefs[] = {
        HAILSTONE_STAT("ac", "AC", i.ac),
        HAILSTONE_STAT("hp", "HP", i.hp),
        HAILSTONE_STAT("mana", "Mana", i.mana),
        HAILSTONE_STAT("endurance", "Endurance", i.endurance),
        HAILSTONE_STAT("str", "STR", i.astr),
        HAILSTONE_STAT("sta", "STA", i.asta),
        HAILSTONE_STAT("agi", "AGI", i.aagi),
        HAILSTONE_STAT("dex", "DEX", i.adex),
        HAILSTONE_STAT("wis", "WIS", i.awis),
        HAILSTONE_STAT("int", "INT", i.aint),
        HAILSTONE_STAT("cha", "CHA", i.acha),
        HAILSTONE_STAT("hstr", "Heroic STR", i.heroic_str),
        HAILSTONE_STAT("hsta", "Heroic STA", i.heroic_sta),
        HAILSTONE_STAT("hagi", "Heroic AGI", i.heroic_agi),
        HAILSTONE_STAT("hdex", "Heroic DEX", i.heroic_dex),
        HAILSTONE_STAT("hwis", "Heroic WIS", i.heroic_wis),
        HAILSTONE_STAT("hint", "Heroic INT", i.heroic_int),
        HAILSTONE_STAT("hcha", "Heroic CHA", i.heroic_cha),
        HAILSTONE_STAT("mr", "Magic resist", i.mr),
        HAILSTONE_STAT("fr", "Fire resist", i.fr),
        HAILSTONE_STAT("cr", "Cold resist", i.cr),
        HAILSTONE_STAT("pr", "Poison resist", i.pr),
        HAILSTONE_STAT("dr", "Disease resist", i.dr),
        HAILSTONE_STAT("corrupt", "Corruption resist", i.sv_corruption),
        HAILSTONE_STAT("hmr", "Heroic magic resist", i.heroic_mr),
        HAILSTONE_STAT("hfr", "Heroic fire resist", i.heroic_fr),
        HAILSTONE_STAT("hcr", "Heroic cold resist", i.heroic_cr),
        HAILSTONE_STAT("hpr", "Heroic poison resist", i.heroic_pr),
        HAILSTONE_STAT("hdr", "Heroic disease resist", i.heroic_dr),
        HAILSTONE_STAT("hcorrupt", "Heroic corruption resist", i.heroic_sv_corrup),
        HAILSTONE_STAT("attack", "Attack", i.attack),
        HAILSTONE_STAT("haste", "Haste", i.haste),
        HAILSTONE_STAT("regen", "HP regen", i.regen),
        HAILSTONE_STAT("manaRegen", "Mana regen", i.mana_regen),
        HAILSTONE_STAT("endRegen", "Endurance regen", i.end_regen),
        HAILSTONE_STAT("damageShield", "Damage shield", i.damage_shield),
        HAILSTONE_STAT("dsMitigation", "Damage shield mitigation", i.ds_mitigation),
        HAILSTONE_STAT("shielding", "Shielding", i.shielding),
        HAILSTONE_STAT("spellShield", "Spell shield", i.spell_shield),
        HAILSTONE_STAT("dotShield", "DoT shielding", i.dot_shield),
        HAILSTONE_STAT("avoidance", "Avoidance", i.avoidance),
        HAILSTONE_STAT("accuracy", "Accuracy", i.accuracy),
        HAILSTONE_STAT("strikethrough", "Strikethrough", i.strike_through),
        HAILSTONE_STAT("stunResist", "Stun resist", i.stun_resist),
        HAILSTONE_STAT("combatEffects", "Combat effects", i.combat_effects),
        HAILSTONE_STAT("healAmount", "Heal amount", i.heal_amt),
        HAILSTONE_STAT("spellDamage", "Spell damage", i.spell_dmg),
        HAILSTONE_STAT("clairvoyance", "Clairvoyance", i.clairvoyance),
        HAILSTONE_STAT("damage", "Damage", i.damage),
        HAILSTONE_STAT("delay", "Delay", i.delay),
        // damage per delay, as players compare weapons (two places; arithmetic, not a game rule)
        HAILSTONE_STAT("ratio", "Ratio",
                       i.damage > 0 && i.delay > 0 ? std::round(100.0 * i.damage / i.delay) / 100.0 : 0.0),
        HAILSTONE_STAT("range", "Range", i.range),
        HAILSTONE_STAT("backstab", "Backstab damage", i.backstab_dmg),
        HAILSTONE_STAT("elemDamage", "Elemental damage", i.elem_dmg_amt),
        HAILSTONE_STAT("baneDamage", "Bane damage", i.bane_dmg_amt),
        HAILSTONE_STAT("bagSlots", "Bag slots", i.is_bag() ? i.bag_slots : 0),
        HAILSTONE_STAT("weightReduction", "Weight reduction", i.is_bag() ? i.weight_reduction : 0),
        HAILSTONE_STAT("tribute", "Tribute", i.favor),
    };
    return kDefs;
}

#undef HAILSTONE_STAT

} // namespace hailstone::app
