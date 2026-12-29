#pragma once

#include "test_support.hpp"

#include "../src/pvp/duel_catalog.hpp"

#include <array>
#include <cstdint>

namespace duel_test {

using namespace pgmp::pvp;

inline void check_catalog_exact() {
    PGMP_ASSERT_EQ(catalog::drink_count(), static_cast<size_t>(12));
    PGMP_ASSERT_EQ(catalog::card_count(), static_cast<size_t>(12));
    PGMP_ASSERT_EQ(catalog::rule_count(), static_cast<size_t>(16));
    PGMP_ASSERT_EQ(catalog::drink_count(), catalog::kExpectedDrinkCount);
    PGMP_ASSERT_EQ(catalog::card_count(), catalog::kExpectedCardCount);
    PGMP_ASSERT_EQ(catalog::rule_count(), catalog::kExpectedRuleCount);

    struct DrinkExpect {
        uint32_t id;
        const char* slug;
        int alcohol;
        int tp;
        bool special;
        bool transform_only;
        bool follows_bartender;
        bool ignore_glass_mult;
        uint32_t card_id;
        const char* asset;
    };
    static const DrinkExpect drinks[] = {
        {10, "hellmouth", 1, 1, false, false, false, false, 0, "DA_Drink_0010"},
        {20, "hellquila", 5, 1, false, false, false, false, 0, "DA_Drink_0020"},
        {30, "water", -3, 1, false, true, false, true, 0, "DA_Drink_0030"},
        {40, "hellspiritus", 9, 2, false, true, false, false, 0, "DA_Drink_0040"},
        {50, "lucifabsinthe", 1, 2, true, false, false, false, 8, "DA_Drink_0050"},
        {60, "belphemead", 1, 2, true, false, false, false, 5, "DA_Drink_0060"},
        {70, "asmoretto", 1, 3, true, false, false, false, 9, "DA_Drink_0070"},
        {80, "satavodka", 5, 1, true, false, false, false, 6, "DA_Drink_0080"},
        {90, "mamontreau", 5, 2, true, false, false, false, 4, "DA_Drink_0090"},
        {100, "leviavit", 5, 3, true, false, false, false, 10, "DA_Drink_0100"},
        {110, "beelzebourbon", 5, 3, true, false, false, false, 7, "DA_Drink_0110"},
        {120, "astarquila", 0, 3, true, true, true, false, 0, "DA_Drink_0120"},
    };
    for (const DrinkExpect& e : drinks) {
        const DrinkDef* d = catalog::find_drink(e.id);
        PGMP_ASSERT(d != nullptr);
        PGMP_ASSERT_EQ(d->slug, e.slug);
        PGMP_ASSERT_EQ(static_cast<int>(d->alcohol), e.alcohol);
        PGMP_ASSERT_EQ(static_cast<int>(d->tp), e.tp);
        PGMP_ASSERT_EQ(d->is_special, e.special);
        PGMP_ASSERT_EQ(d->transform_only, e.transform_only);
        PGMP_ASSERT_EQ(d->follows_bartender, e.follows_bartender);
        PGMP_ASSERT_EQ(d->ignore_glass_mult, e.ignore_glass_mult);
        PGMP_ASSERT_EQ(d->card_id, e.card_id);
        PGMP_ASSERT_EQ(d->asset, e.asset);
        PGMP_ASSERT(catalog::find_drink_by_slug(e.slug) == d);
    }
    struct CardExpect {
        uint32_t id;
        const char* slug;
        CardPool pool;
        uint32_t weight;
        std::array<uint16_t, 4> req;
        RankReqMode mode;
        bool ends;
        bool unopened;
        bool status;
        const char* asset;
    };
    static const CardExpect cards[] = {
        {1, "check", CardPool::Base, 70, {1, 13, 25, 37}, RankReqMode::Fixed, false, true, false, "DA_SkillItemV2_0001"},
        {2, "double_fist", CardPool::Base, 20, {2, 14, 26, 38}, RankReqMode::Fixed, true, false, false, "DA_SkillItemV2_0002"},
        {3, "cool_off", CardPool::Base, 10, {2, 14, 26, 38}, RankReqMode::Fixed, false, false, false, "DA_SkillItemV2_0003"},
        {4, "demons_blessing", CardPool::Special, 0, {10, 22, 34, 46}, RankReqMode::Fixed, false, false, false, "DA_SkillItemV2_0004"},
        {5, "bell_of_confusion", CardPool::Special, 0, {10, 22, 34, 46}, RankReqMode::Fixed, true, false, false, "DA_SkillItemV2_0005"},
        {6, "breakthrough", CardPool::Special, 0, {2, 14, 26, 38}, RankReqMode::Fixed, true, false, false, "DA_SkillItemV2_0006"},
        {7, "doping", CardPool::Special, 0, {1, 13, 25, 37}, RankReqMode::Fixed, false, false, false, "DA_SkillItemV2_0007"},
        {8, "heaven_or_hell", CardPool::Special, 0, {2, 14, 26, 38}, RankReqMode::Fixed, false, false, false, "DA_SkillItemV2_0008"},
        {9, "pukey_kiss", CardPool::Special, 0, {4, 3, 2, 1}, RankReqMode::OffsetFromMax, true, false, false, "DA_SkillItemV2_0009"},
        {10, "resetting_shot", CardPool::Special, 0, {2, 14, 26, 38}, RankReqMode::Fixed, false, false, false, "DA_SkillItemV2_0010"},
        {101, "demon_liver", CardPool::Status, 0, {0, 0, 0, 0}, RankReqMode::Fixed, false, false, true, "DA_SkillItemV2_0101"},
        {201, "baddrunk", CardPool::Status, 0, {0, 0, 0, 0}, RankReqMode::Fixed, false, false, true, "DA_SkillItemV2_0201"},
    };
    for (const CardExpect& e : cards) {
        const CardDef* c = catalog::find_card(e.id);
        PGMP_ASSERT(c != nullptr);
        PGMP_ASSERT_EQ(c->slug, e.slug);
        PGMP_ASSERT_EQ(c->pool, e.pool);
        PGMP_ASSERT_EQ(c->weight, e.weight);
        for (size_t i = 0; i < 4; ++i) {
            PGMP_ASSERT_EQ(c->req[i], e.req[i]);
        }
        PGMP_ASSERT_EQ(c->req_mode, e.mode);
        PGMP_ASSERT_EQ(c->ends_card_phase, e.ends);
        PGMP_ASSERT_EQ(c->needs_unopened, e.unopened);
        PGMP_ASSERT_EQ(c->is_status, e.status);
        PGMP_ASSERT_EQ(c->asset, e.asset);
        PGMP_ASSERT(catalog::find_card_by_slug(e.slug) == c);
    }
    struct RuleExpect {
        uint32_t id;
        const char* slug;
        RuleCategory category;
        uint32_t cost;
        RuleScope scope;
    };
    static const RuleExpect rules[] = {
        {1, "double", RuleCategory::Rule, 100, RuleScope::Shared},
        {2, "triple", RuleCategory::Rule, 100, RuleScope::Shared},
        {3, "water_chaser", RuleCategory::Bottle, 50, RuleScope::Shared},
        {4, "hellspirytus", RuleCategory::Bottle, 100, RuleScope::Shared},
        {5, "astaquila", RuleCategory::Bottle, 200, RuleScope::Competitive},
        {6, "chaos_trick", RuleCategory::Card, 100, RuleScope::PerDrinker},
        {7, "sudden_death", RuleCategory::Bottle, 100, RuleScope::Shared},
        {8, "brain_fog", RuleCategory::Card, 200, RuleScope::Shared},
        {9, "armageddon", RuleCategory::Bottle, 200, RuleScope::Shared},
        {10, "limit", RuleCategory::Card, 200, RuleScope::PerDrinker},
        {11, "demons_decree", RuleCategory::Rule, 200, RuleScope::PerDrinker},
        {12, "last_call", RuleCategory::Rule, 300, RuleScope::Shared},
        {13, "hangover", RuleCategory::Card, 200, RuleScope::PerDrinker},
        {14, "femmes_blessing", RuleCategory::Rule, 300, RuleScope::Competitive},
        {15, "trick_tax", RuleCategory::Rule, 200, RuleScope::Shared},
        {16, "prohibition", RuleCategory::Other, 200, RuleScope::PerDrinker},
    };
    for (const RuleExpect& e : rules) {
        const RuleDef* r = catalog::find_rule(e.id);
        PGMP_ASSERT(r != nullptr);
        PGMP_ASSERT_EQ(r->slug, e.slug);
        PGMP_ASSERT_EQ(r->category, e.category);
        PGMP_ASSERT_EQ(r->cost, e.cost);
        PGMP_ASSERT_EQ(r->scope, e.scope);
        PGMP_ASSERT(catalog::find_rule_by_slug(e.slug) == r);
    }
    PGMP_ASSERT(catalog::find_drink(0) == nullptr);
    PGMP_ASSERT(catalog::find_drink(9999) == nullptr);
    PGMP_ASSERT(catalog::find_drink_by_slug("missing") == nullptr);
    PGMP_ASSERT(catalog::find_drink_by_slug(nullptr) == nullptr);
    PGMP_ASSERT(catalog::find_card(0) == nullptr);
    PGMP_ASSERT(catalog::find_card(9999) == nullptr);
    PGMP_ASSERT(catalog::find_card_by_slug("missing") == nullptr);
    PGMP_ASSERT(catalog::find_card_by_slug(nullptr) == nullptr);
    PGMP_ASSERT(catalog::find_rule(0) == nullptr);
    PGMP_ASSERT(catalog::find_rule(9999) == nullptr);
    PGMP_ASSERT(catalog::find_rule_by_slug("missing") == nullptr);
    PGMP_ASSERT(catalog::find_rule_by_slug(nullptr) == nullptr);
    PGMP_ASSERT(catalog::drinks() != nullptr);
    PGMP_ASSERT(catalog::cards() != nullptr);
    PGMP_ASSERT(catalog::rules() != nullptr);
}

} // namespace duel_test
