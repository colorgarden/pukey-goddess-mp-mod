#pragma once

#include "duel_types.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace pgmp::pvp {

struct DrinkDef {
    uint32_t id;
    const char* slug;
    const char* name_zh;
    int16_t alcohol;
    uint8_t tp;
    bool is_special;
    bool transform_only;
    bool follows_bartender;
    bool ignore_glass_mult;
    uint32_t card_id;
    const char* asset;
};

struct CardDef {
    uint32_t id;
    const char* slug;
    const char* name_zh;
    CardPool pool;
    uint32_t weight;
    std::array<uint16_t, 4> req;
    RankReqMode req_mode;
    bool ends_card_phase;
    bool needs_unopened;
    bool is_status;
    const char* asset;
};

struct RuleDef {
    uint32_t id;
    const char* slug;
    const char* name_zh;
    RuleCategory category;
    uint32_t cost;
    RuleScope scope;
};

namespace catalog {

constexpr size_t kExpectedDrinkCount = 12;
constexpr size_t kExpectedCardCount = 12;
constexpr size_t kExpectedRuleCount = 16;

const DrinkDef* drinks();
size_t drink_count();
const CardDef* cards();
size_t card_count();
const RuleDef* rules();
size_t rule_count();

const DrinkDef* find_drink(uint32_t id);
const DrinkDef* find_drink_by_slug(const char* slug);
const CardDef* find_card(uint32_t id);
const CardDef* find_card_by_slug(const char* slug);
const RuleDef* find_rule(uint32_t id);
const RuleDef* find_rule_by_slug(const char* slug);

} // namespace catalog
} // namespace pgmp::pvp
