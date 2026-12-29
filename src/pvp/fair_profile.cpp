// allow: SIZE_OK — single validated FairPvP profile codec/validation unit
#include "fair_profile.hpp"

#include "room_model.hpp"

#include <algorithm>
#include <limits>
#include <utility>

namespace pgmp::pvp {

namespace {

bool fail(std::string* err, const std::string& message) {
    if (err != nullptr) {
        *err = message;
    }
    return false;
}

bool strictly_increasing(const std::vector<uint32_t>& ids) {
    for (size_t i = 1; i < ids.size(); ++i) {
        if (ids[i - 1] >= ids[i]) {
            return false;
        }
    }
    return true;
}

bool valid_drink_ids(const std::vector<uint32_t>& ids, std::string* err) {
    if (!strictly_increasing(ids)) {
        return fail(err, "unlocked_drink_ids must be strictly increasing and unique");
    }
    bool has_drawable = false;
    for (uint32_t id : ids) {
        const DrinkDef* def = catalog::find_drink(id);
        if (def == nullptr) {
            return fail(err, "unlocked_drink_ids contains unknown id " + std::to_string(id));
        }
        if (!def->transform_only) {
            has_drawable = true;
        }
    }
    if (!has_drawable) {
        return fail(err, "unlocked_drink_ids must contain at least one non-transform-only drink");
    }
    return true;
}

bool valid_card_ids(const std::vector<uint32_t>& ids, std::string* err) {
    if (!strictly_increasing(ids)) {
        return fail(err, "unlocked_card_ids must be strictly increasing and unique");
    }
    for (uint32_t id : ids) {
        const CardDef* def = catalog::find_card(id);
        if (def == nullptr) {
            return fail(err, "unlocked_card_ids contains unknown id " + std::to_string(id));
        }
        if (def->is_status || def->pool == CardPool::Status) {
            return fail(err, "unlocked_card_ids must not contain status card " + std::to_string(id));
        }
    }
    return true;
}

bool valid_card_ranks(const std::vector<CardRank>& ranks, std::string* err) {
    uint32_t previous_id = 0;
    for (size_t i = 0; i < ranks.size(); ++i) {
        const CardRank& entry = ranks[i];
        if (entry.card_id == 0 || catalog::find_card(entry.card_id) == nullptr) {
            return fail(err, "card_ranks[" + std::to_string(i) + "] has unknown card id " +
                                 std::to_string(entry.card_id));
        }
        if (i > 0 && entry.card_id <= previous_id) {
            return fail(err, "card_ranks must be strictly increasing and unique");
        }
        if (entry.rank < kFairCardRankMin || entry.rank > kFairCardRankMax) {
            return fail(err, "card_ranks[" + std::to_string(i) + "] rank out of range");
        }
        previous_id = entry.card_id;
    }
    return true;
}

void hash_byte(uint32_t& hash, uint8_t value) {
    hash ^= static_cast<uint32_t>(value);
    hash *= 16777619u;
}

void hash_u32(uint32_t& hash, uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) {
        hash_byte(hash, static_cast<uint8_t>((value >> shift) & 0xFFu));
    }
}

bool to_signed_id(int32_t raw, const char* label, uint32_t& out, std::string* err) {
    if (raw < 0) {
        return fail(err, std::string(label) + " contains negative id " + std::to_string(raw));
    }
    out = static_cast<uint32_t>(raw);
    return true;
}

bool to_i32_clamped_exact(int64_t raw, const char* label, int32_t& out, std::string* err) {
    if (raw < std::numeric_limits<int32_t>::min() || raw > std::numeric_limits<int32_t>::max()) {
        return fail(err, std::string(label) + " out of int32 range");
    }
    out = static_cast<int32_t>(raw);
    return true;
}

void set_seat_player_kit(SeatState& seat, SeatId seat_id, const FairProfile& profile) {
    seat.seat = seat_id;
    seat.coins = profile.starting_coins;
    seat.level = profile.player_level;
    seat.xp = profile.player_xp;
    seat.drinker.alcohol_max = profile.alcohol_max;
    seat.base_hand_limit = profile.base_hand_limit;
    seat.initial_hand_count = profile.initial_hand_count;
    seat.unlocked_drink_ids = profile.unlocked_drink_ids;
    seat.unlocked_card_ids = profile.unlocked_card_ids;
    seat.card_ranks = profile.card_ranks;
}

} // namespace

bool operator==(const FairProfile& lhs, const FairProfile& rhs) {
    return lhs.enabled == rhs.enabled && lhs.starting_coins == rhs.starting_coins &&
           lhs.fam_starting_coins == rhs.fam_starting_coins &&
           lhs.player_level == rhs.player_level && lhs.player_xp == rhs.player_xp &&
           lhs.alcohol_max == rhs.alcohol_max && lhs.base_hand_limit == rhs.base_hand_limit &&
           lhs.initial_hand_count == rhs.initial_hand_count &&
           lhs.unlocked_drink_ids == rhs.unlocked_drink_ids &&
           lhs.unlocked_card_ids == rhs.unlocked_card_ids &&
           lhs.card_ranks.size() == rhs.card_ranks.size() &&
           std::equal(lhs.card_ranks.begin(), lhs.card_ranks.end(), rhs.card_ranks.begin(),
                      [](const CardRank& a, const CardRank& b) {
                          return a.card_id == b.card_id && a.rank == b.rank;
                      });
}

bool operator!=(const FairProfile& lhs, const FairProfile& rhs) {
    return !(lhs == rhs);
}

FairProfile make_default_fair_profile() {
    return FairProfile{};
}

FairProfile make_classic_preset() {
    return make_default_fair_profile();
}

FairProfile make_full_unlock_preset() {
    FairProfile profile = make_default_fair_profile();
    profile.starting_coins = kFairStartingCoinsMax;
    profile.fam_starting_coins = kFairFamStartingCoinsMax;
    profile.player_level = kFairPlayerLevelMax;
    profile.alcohol_max = kFairAlcoholMaxMax;
    profile.base_hand_limit = kFairBaseHandLimitMax;
    profile.initial_hand_count = 3;
    profile.unlocked_drink_ids.clear();
    profile.unlocked_card_ids.clear();
    profile.card_ranks.clear();

    const DrinkDef* drinks = catalog::drinks();
    for (size_t i = 0; i < catalog::drink_count(); ++i) {
        profile.unlocked_drink_ids.push_back(drinks[i].id);
    }
    const CardDef* cards = catalog::cards();
    for (size_t i = 0; i < catalog::card_count(); ++i) {
        if (cards[i].is_status || cards[i].pool == CardPool::Status) {
            continue;
        }
        profile.unlocked_card_ids.push_back(cards[i].id);
        profile.card_ranks.push_back(CardRank{cards[i].id, kFairCardRankMax});
    }
    std::sort(profile.unlocked_drink_ids.begin(), profile.unlocked_drink_ids.end());
    std::sort(profile.unlocked_card_ids.begin(), profile.unlocked_card_ids.end());
    std::sort(profile.card_ranks.begin(), profile.card_ranks.end(),
              [](const CardRank& a, const CardRank& b) { return a.card_id < b.card_id; });
    return profile;
}

bool validate_fair_profile(const FairProfile& profile, std::string* err) {
    if (profile.starting_coins < kFairStartingCoinsMin ||
        profile.starting_coins > kFairStartingCoinsMax) {
        return fail(err, "starting_coins out of range [0, 999]");
    }
    if (profile.fam_starting_coins < kFairFamStartingCoinsMin ||
        profile.fam_starting_coins > kFairFamStartingCoinsMax) {
        return fail(err, "fam_starting_coins out of range [0, 999]");
    }
    if (profile.player_level < kFairPlayerLevelMin ||
        profile.player_level > kFairPlayerLevelMax) {
        return fail(err, "player_level out of range [1, 20]");
    }
    if (profile.alcohol_max < kFairAlcoholMaxMin || profile.alcohol_max > kFairAlcoholMaxMax) {
        return fail(err, "alcohol_max out of range [5, 99]");
    }
    if (profile.base_hand_limit < kFairBaseHandLimitMin ||
        profile.base_hand_limit > kFairBaseHandLimitMax) {
        return fail(err, "base_hand_limit out of range [1, 10]");
    }
    if (profile.initial_hand_count < kFairInitialHandCountMin) {
        return fail(err, "initial_hand_count must be >= 0");
    }
    if (profile.initial_hand_count > profile.base_hand_limit) {
        return fail(err, "initial_hand_count must be <= base_hand_limit");
    }
    if (!valid_drink_ids(profile.unlocked_drink_ids, err)) {
        return false;
    }
    if (!valid_card_ids(profile.unlocked_card_ids, err)) {
        return false;
    }
    if (!valid_card_ranks(profile.card_ranks, err)) {
        return false;
    }
    return true;
}

uint32_t compute_fair_profile_hash(const FairProfile& profile) {
    uint32_t hash = 2166136261u;
    hash_byte(hash, profile.enabled ? 1u : 0u);
    hash_u32(hash, static_cast<uint32_t>(profile.starting_coins));
    hash_u32(hash, static_cast<uint32_t>(profile.fam_starting_coins));
    hash_u32(hash, profile.player_level);
    hash_u32(hash, static_cast<uint32_t>(profile.alcohol_max));
    hash_u32(hash, static_cast<uint32_t>(profile.base_hand_limit));
    hash_u32(hash, static_cast<uint32_t>(profile.initial_hand_count));
    hash_u32(hash, static_cast<uint32_t>(profile.unlocked_drink_ids.size()));
    for (uint32_t id : profile.unlocked_drink_ids) {
        hash_u32(hash, id);
    }
    hash_u32(hash, static_cast<uint32_t>(profile.unlocked_card_ids.size()));
    for (uint32_t id : profile.unlocked_card_ids) {
        hash_u32(hash, id);
    }
    hash_u32(hash, static_cast<uint32_t>(profile.card_ranks.size()));
    for (const CardRank& entry : profile.card_ranks) {
        hash_u32(hash, entry.card_id);
        hash_u32(hash, static_cast<uint32_t>(entry.rank));
    }
    return hash;
}

pgmp::v3::RoomSettingsV3 to_room_settings_v3(const RoomConfig& config) {
    pgmp::v3::RoomSettingsV3 out;
    out.settings_revision = config.settings_revision;
    out.mode = (config.mode == PvpMode::ModeB_ClientFam) ? pgmp::v3::GameModeV3::ModeB
                                                         : pgmp::v3::GameModeV3::ModeA;
    const FairProfile& profile = config.profile;
    out.fair_pvp = profile.enabled;
    out.starting_coins = profile.starting_coins;
    out.fam_starting_coins = profile.fam_starting_coins;
    out.player_level = static_cast<int32_t>(profile.player_level);
    out.alcohol_max = profile.alcohol_max;
    out.base_hand_limit = profile.base_hand_limit;
    out.initial_hand_count = profile.initial_hand_count;
    out.unlocked_drink_ids.reserve(profile.unlocked_drink_ids.size());
    for (uint32_t id : profile.unlocked_drink_ids) {
        out.unlocked_drink_ids.push_back(static_cast<int32_t>(id));
    }
    out.unlocked_card_ids.reserve(profile.unlocked_card_ids.size());
    for (uint32_t id : profile.unlocked_card_ids) {
        out.unlocked_card_ids.push_back(static_cast<int32_t>(id));
    }
    out.card_ranks.reserve(profile.card_ranks.size() * 2u);
    for (const CardRank& entry : profile.card_ranks) {
        out.card_ranks.push_back(static_cast<int32_t>(entry.card_id));
        out.card_ranks.push_back(static_cast<int32_t>(entry.rank));
    }
    out.profile_hash = compute_fair_profile_hash(profile);
    return out;
}

bool from_room_settings_v3(const pgmp::v3::RoomSettingsV3& settings, RoomConfig& out,
                           std::string* err) {
    RoomConfig tmp;
    tmp.settings_revision = settings.settings_revision;
    if (settings.mode == pgmp::v3::GameModeV3::ModeA) {
        tmp.mode = PvpMode::ModeA_Symmetric;
    } else if (settings.mode == pgmp::v3::GameModeV3::ModeB) {
        tmp.mode = PvpMode::ModeB_ClientFam;
    } else {
        return fail(err, "room mode invalid");
    }

    FairProfile profile;
    profile.enabled = settings.fair_pvp;
    if (!to_i32_clamped_exact(settings.starting_coins, "starting_coins",
                              profile.starting_coins, err) ||
        !to_i32_clamped_exact(settings.fam_starting_coins, "fam_starting_coins",
                              profile.fam_starting_coins, err)) {
        return false;
    }
    if (settings.player_level < 0 ||
        settings.player_level > static_cast<int32_t>(kFairPlayerLevelMax)) {
        return fail(err, "player_level out of range [1, 20]");
    }
    profile.player_level = static_cast<uint32_t>(settings.player_level);
    profile.player_xp = 0;
    profile.alcohol_max = settings.alcohol_max;
    profile.base_hand_limit = settings.base_hand_limit;
    profile.initial_hand_count = settings.initial_hand_count;

    profile.unlocked_drink_ids.clear();
    for (int32_t raw : settings.unlocked_drink_ids) {
        uint32_t id = 0;
        if (!to_signed_id(raw, "unlocked_drink_ids", id, err)) {
            return false;
        }
        profile.unlocked_drink_ids.push_back(id);
    }
    profile.unlocked_card_ids.clear();
    for (int32_t raw : settings.unlocked_card_ids) {
        uint32_t id = 0;
        if (!to_signed_id(raw, "unlocked_card_ids", id, err)) {
            return false;
        }
        profile.unlocked_card_ids.push_back(id);
    }
    if (settings.card_ranks.size() % 2u != 0) {
        return fail(err, "card_ranks must be alternating card_id/rank pairs");
    }
    profile.card_ranks.clear();
    for (size_t i = 0; i < settings.card_ranks.size(); i += 2) {
        const int32_t raw_id = settings.card_ranks[i];
        const int32_t raw_rank = settings.card_ranks[i + 1];
        uint32_t id = 0;
        if (!to_signed_id(raw_id, "card_ranks", id, err)) {
            return false;
        }
        if (raw_rank < 0 || raw_rank > 255) {
            return fail(err, "card_ranks rank out of byte range");
        }
        profile.card_ranks.push_back(
            CardRank{id, static_cast<uint8_t>(raw_rank)});
    }
    if (!validate_fair_profile(profile, err)) {
        return false;
    }
    tmp.profile = std::move(profile);
    tmp.profile_hash = settings.profile_hash;
    out = std::move(tmp);
    return true;
}

bool apply_fair_profile_to_state(const FairProfile& profile, PvpMode mode, DuelState& state) {
    if (!validate_fair_profile(profile, nullptr)) {
        return false;
    }
    if (mode != PvpMode::ModeA_Symmetric && mode != PvpMode::ModeB_ClientFam) {
        return false;
    }
    state.mode = mode;
    SeatState& host = state.seats[0];
    set_seat_player_kit(host, SeatId::Host, profile);
    host.cap = make_seat_capability(SeatId::Host, mode);

    SeatState& client = state.seats[1];
    client.seat = SeatId::Client;
    client.cap = make_seat_capability(SeatId::Client, mode);
    if (mode == PvpMode::ModeA_Symmetric) {
        set_seat_player_kit(client, SeatId::Client, profile);
        client.cap = make_seat_capability(SeatId::Client, mode);
        return true;
    }
    client.coins = profile.fam_starting_coins;
    client.drinker.alcohol_max = profile.alcohol_max;
    client.level = 0;
    client.xp = 0;
    client.base_hand_limit = 0;
    client.initial_hand_count = 0;
    client.unlocked_drink_ids.clear();
    client.unlocked_card_ids.clear();
    client.card_ranks.clear();
    return true;
}

} // namespace pgmp::pvp
