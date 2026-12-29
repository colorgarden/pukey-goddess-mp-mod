#pragma once

#include "duel_catalog.hpp"
#include "duel_state.hpp"
#include "duel_types.hpp"

#include "../pgmpx/messages.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace pgmp::pvp {

struct RoomConfig;

// Bounds for the validated FairPvP customization profile.
inline constexpr int32_t kFairStartingCoinsMin = 0;
inline constexpr int32_t kFairStartingCoinsMax = 999;
inline constexpr int32_t kFairFamStartingCoinsMin = 0;
inline constexpr int32_t kFairFamStartingCoinsMax = 999;
inline constexpr uint32_t kFairPlayerLevelMin = 1;
inline constexpr uint32_t kFairPlayerLevelMax = 20;
inline constexpr int32_t kFairAlcoholMaxMin = 5;
inline constexpr int32_t kFairAlcoholMaxMax = 99;
inline constexpr int32_t kFairBaseHandLimitMin = 1;
inline constexpr int32_t kFairBaseHandLimitMax = 10;
inline constexpr int32_t kFairInitialHandCountMin = 0;
inline constexpr uint8_t kFairCardRankMin = 1;
inline constexpr uint8_t kFairCardRankMax = 4;

struct FairProfile {
    bool enabled = true;
    int32_t starting_coins = 100;
    int32_t fam_starting_coins = 200;
    uint32_t player_level = 1;
    uint32_t player_xp = 0;
    int32_t alcohol_max = 15;
    int32_t base_hand_limit = 3;
    int32_t initial_hand_count = 1;
    std::vector<uint32_t> unlocked_drink_ids{10, 20};
    std::vector<uint32_t> unlocked_card_ids{1, 2, 3};
    std::vector<CardRank> card_ranks;
};

bool operator==(const FairProfile& lhs, const FairProfile& rhs);
bool operator!=(const FairProfile& lhs, const FairProfile& rhs);

FairProfile make_default_fair_profile();
FairProfile make_classic_preset();
FairProfile make_full_unlock_preset();

// Validates bounds, sorted-unique ids, catalog membership, non-status cards,
// card ranks 1..4, and that at least one unlocked drink can be drawn without
// a transform (i.e. is not transform_only).
bool validate_fair_profile(const FairProfile& profile, std::string* err = nullptr);

// Deterministic FNV-1a 32-bit hash over the wire-shared profile fields.
// player_xp is excluded because RoomSettingsV3 has no field to carry it.
uint32_t compute_fair_profile_hash(const FairProfile& profile);

// Wire mapping: card_ranks is flattened as alternating (card_id, rank) pairs and
// profile_hash is recomputed from the encoded profile so it cannot go stale.
pgmp::v3::RoomSettingsV3 to_room_settings_v3(const RoomConfig& config);
bool from_room_settings_v3(const pgmp::v3::RoomSettingsV3& settings, RoomConfig& out,
                           std::string* err = nullptr);

// Mode A writes the same player kit to both seats. Mode B writes the player kit
// only to Host and the Fam coin pool + alcohol max + Fam capability to Client.
// Never touches native progression; returns false on an invalid profile/mode.
bool apply_fair_profile_to_state(const FairProfile& profile, PvpMode mode, DuelState& state);

} // namespace pgmp::pvp
