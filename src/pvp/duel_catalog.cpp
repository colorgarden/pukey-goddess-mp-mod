#include "duel_catalog.hpp"

#include <cstring>

namespace pgmp::pvp {
namespace catalog {

#include "catalog_data.inc"

const DrinkDef* drinks() {
    return kDrinkTable;
}

size_t drink_count() {
    return kDrinkTableSize;
}

const CardDef* cards() {
    return kCardTable;
}

size_t card_count() {
    return kCardTableSize;
}

const RuleDef* rules() {
    return kRuleTable;
}

size_t rule_count() {
    return kRuleTableSize;
}

const DrinkDef* find_drink(uint32_t id) {
    for (size_t i = 0; i < kDrinkTableSize; ++i) {
        if (kDrinkTable[i].id == id) {
            return &kDrinkTable[i];
        }
    }
    return nullptr;
}

const DrinkDef* find_drink_by_slug(const char* slug) {
    if (slug == nullptr) {
        return nullptr;
    }
    for (size_t i = 0; i < kDrinkTableSize; ++i) {
        if (std::strcmp(kDrinkTable[i].slug, slug) == 0) {
            return &kDrinkTable[i];
        }
    }
    return nullptr;
}

const CardDef* find_card(uint32_t id) {
    for (size_t i = 0; i < kCardTableSize; ++i) {
        if (kCardTable[i].id == id) {
            return &kCardTable[i];
        }
    }
    return nullptr;
}

const CardDef* find_card_by_slug(const char* slug) {
    if (slug == nullptr) {
        return nullptr;
    }
    for (size_t i = 0; i < kCardTableSize; ++i) {
        if (std::strcmp(kCardTable[i].slug, slug) == 0) {
            return &kCardTable[i];
        }
    }
    return nullptr;
}

const RuleDef* find_rule(uint32_t id) {
    for (size_t i = 0; i < kRuleTableSize; ++i) {
        if (kRuleTable[i].id == id) {
            return &kRuleTable[i];
        }
    }
    return nullptr;
}

const RuleDef* find_rule_by_slug(const char* slug) {
    if (slug == nullptr) {
        return nullptr;
    }
    for (size_t i = 0; i < kRuleTableSize; ++i) {
        if (std::strcmp(kRuleTable[i].slug, slug) == 0) {
            return &kRuleTable[i];
        }
    }
    return nullptr;
}

} // namespace catalog
} // namespace pgmp::pvp
