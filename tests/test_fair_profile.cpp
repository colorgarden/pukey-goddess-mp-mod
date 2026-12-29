// allow: SIZE_OK — exhaustive FairPvP profile, room model and summary test matrix
#include "../src/pgmpx/messages.hpp"
#include "../src/pgmpx/wire.hpp"
#include "../src/pvp/fair_profile.hpp"
#include "../src/pvp/room_model.hpp"
#include "../src/pvp/room_presets.hpp"
#include "../src/pvp/room_ui.hpp"
#include "test_support.hpp"

#include <cstdio>
#include <exception>
#include <filesystem>
#include <string>
#include <vector>

using namespace pgmp::pvp;

namespace {

FairProfile make_custom_profile() {
    FairProfile p;
    p.enabled = true;
    p.starting_coins = 77;
    p.fam_starting_coins = 88;
    p.player_level = 5;
    p.player_xp = 9;
    p.alcohol_max = 33;
    p.base_hand_limit = 4;
    p.initial_hand_count = 2;
    p.unlocked_drink_ids = {10, 20, 30};
    p.unlocked_card_ids = {1, 2, 3, 4};
    p.card_ranks = {CardRank{1, 2}, CardRank{2, 3}, CardRank{4, 4}};
    return p;
}

bool expect_invalid(const FairProfile& profile, const std::string& label) {
    std::string err;
    if (validate_fair_profile(profile, &err)) {
        std::fprintf(stderr, "expected invalid profile: %s\n", label.c_str());
        return false;
    }
    return !err.empty();
}

void test_presets_and_validation() {
    const FairProfile def = make_default_fair_profile();
    const FairProfile classic = make_classic_preset();
    const FairProfile full = make_full_unlock_preset();
    std::string err;
    PGMP_ASSERT(validate_fair_profile(def, &err));
    PGMP_ASSERT(validate_fair_profile(classic, &err));
    PGMP_ASSERT(validate_fair_profile(full, &err));
    PGMP_ASSERT(def.enabled);
    PGMP_ASSERT_EQ(def.starting_coins, 100);
    PGMP_ASSERT_EQ(def.fam_starting_coins, 200);
    PGMP_ASSERT_EQ(def.player_level, 1u);
    PGMP_ASSERT_EQ(def.alcohol_max, 15);
    PGMP_ASSERT_EQ(def.base_hand_limit, 3);
    PGMP_ASSERT_EQ(def.initial_hand_count, 1);
    PGMP_ASSERT_EQ(def.unlocked_drink_ids.size(), 2u);
    PGMP_ASSERT_EQ(def.unlocked_card_ids.size(), 3u);
    PGMP_ASSERT(def == classic);
    PGMP_ASSERT(validate_fair_profile(make_custom_profile(), &err));
    PGMP_ASSERT_EQ(full.unlocked_drink_ids.size(), 12u);
    PGMP_ASSERT_EQ(full.unlocked_card_ids.size(), 10u);
    PGMP_ASSERT_EQ(full.card_ranks.size(), 10u);
    for (const CardRank& entry : full.card_ranks) {
        PGMP_ASSERT_EQ(entry.rank, 4);
    }

    FairProfile p = def;
    p.starting_coins = 1000;
    PGMP_ASSERT(expect_invalid(p, "starting_coins > 999"));
    p = def;
    p.starting_coins = -1;
    PGMP_ASSERT(expect_invalid(p, "starting_coins < 0"));
    p = def;
    p.fam_starting_coins = 1000;
    PGMP_ASSERT(expect_invalid(p, "fam_starting_coins > 999"));
    p = def;
    p.fam_starting_coins = -1;
    PGMP_ASSERT(expect_invalid(p, "fam_starting_coins < 0"));
    p = def;
    p.player_level = 0;
    PGMP_ASSERT(expect_invalid(p, "player_level 0"));
    p = def;
    p.player_level = 21;
    PGMP_ASSERT(expect_invalid(p, "player_level 21"));
    p = def;
    p.alcohol_max = 4;
    PGMP_ASSERT(expect_invalid(p, "alcohol_max 4"));
    p = def;
    p.alcohol_max = 100;
    PGMP_ASSERT(expect_invalid(p, "alcohol_max 100"));
    p = def;
    p.base_hand_limit = 0;
    p.initial_hand_count = 0;
    PGMP_ASSERT(expect_invalid(p, "base_hand_limit 0"));
    p = def;
    p.base_hand_limit = 11;
    PGMP_ASSERT(expect_invalid(p, "base_hand_limit 11"));
    p = def;
    p.base_hand_limit = 3;
    p.initial_hand_count = 4;
    PGMP_ASSERT(expect_invalid(p, "initial_hand_count > base_hand_limit"));
    p = def;
    p.initial_hand_count = -1;
    PGMP_ASSERT(expect_invalid(p, "initial_hand_count < 0"));
    p = def;
    p.unlocked_drink_ids = {10, 999};
    PGMP_ASSERT(expect_invalid(p, "unknown drink id"));
    p = def;
    p.unlocked_card_ids = {1, 999};
    PGMP_ASSERT(expect_invalid(p, "unknown card id"));
    p = def;
    p.unlocked_card_ids = {1, 101};
    PGMP_ASSERT(expect_invalid(p, "status card in unlocked_card_ids"));
    p = def;
    p.card_ranks = {CardRank{1, 0}};
    PGMP_ASSERT(expect_invalid(p, "rank 0"));
    p = def;
    p.card_ranks = {CardRank{1, 5}};
    PGMP_ASSERT(expect_invalid(p, "rank 5"));
    p = def;
    p.card_ranks = {CardRank{999, 1}};
    PGMP_ASSERT(expect_invalid(p, "card_ranks unknown card"));
    p = def;
    p.unlocked_drink_ids = {10, 10};
    PGMP_ASSERT(expect_invalid(p, "duplicate drink id"));
    p = def;
    p.unlocked_drink_ids = {20, 10};
    PGMP_ASSERT(expect_invalid(p, "unsorted drink ids"));
    p = def;
    p.unlocked_card_ids = {1, 2, 2};
    PGMP_ASSERT(expect_invalid(p, "duplicate card id"));
    p = def;
    p.card_ranks = {CardRank{1, 1}, CardRank{1, 2}};
    PGMP_ASSERT(expect_invalid(p, "duplicate card_ranks id"));
    p = def;
    p.unlocked_drink_ids.clear();
    PGMP_ASSERT(expect_invalid(p, "empty unlocked drinks"));
    p = def;
    p.unlocked_drink_ids = {30, 40, 120};
    PGMP_ASSERT(expect_invalid(p, "only transform-only drinks"));
    p = def;
    p.unlocked_drink_ids = {30};
    PGMP_ASSERT(expect_invalid(p, "single transform-only drink"));
}

void test_hash() {
    const FairProfile base = make_custom_profile();
    std::string err;
    PGMP_ASSERT(validate_fair_profile(base, &err));
    const uint32_t hash = compute_fair_profile_hash(base);
    PGMP_ASSERT_EQ(hash, compute_fair_profile_hash(base));
    FairProfile copy = base;
    PGMP_ASSERT_EQ(hash, compute_fair_profile_hash(copy));

    FairProfile m = base;
    m.enabled = false;
    PGMP_ASSERT(compute_fair_profile_hash(m) != hash);
    m = base;
    m.starting_coins += 1;
    PGMP_ASSERT(compute_fair_profile_hash(m) != hash);
    m = base;
    m.fam_starting_coins += 1;
    PGMP_ASSERT(compute_fair_profile_hash(m) != hash);
    m = base;
    m.player_level += 1;
    PGMP_ASSERT(compute_fair_profile_hash(m) != hash);
    m = base;
    m.alcohol_max += 1;
    PGMP_ASSERT(compute_fair_profile_hash(m) != hash);
    m = base;
    m.initial_hand_count += 1;
    PGMP_ASSERT(compute_fair_profile_hash(m) != hash);
    m = base;
    m.unlocked_drink_ids.push_back(110);
    PGMP_ASSERT(compute_fair_profile_hash(m) != hash);
    m = base;
    m.unlocked_card_ids.push_back(10);
    PGMP_ASSERT(compute_fair_profile_hash(m) != hash);
    m = base;
    m.card_ranks.push_back(CardRank{10, 1});
    PGMP_ASSERT(compute_fair_profile_hash(m) != hash);
}

void test_roundtrip() {
    RoomModel host;
    PGMP_ASSERT(host.apply_preset(make_full_unlock_preset()));
    PGMP_ASSERT(host.set_mode(PvpMode::ModeB_ClientFam));
    const pgmp::v3::RoomSettingsV3 wire = to_room_settings_v3(host.config());
    PGMP_ASSERT_EQ(wire.settings_revision, host.settings_revision());
    PGMP_ASSERT(wire.mode == pgmp::v3::GameModeV3::ModeB);
    PGMP_ASSERT(wire.fair_pvp);
    PGMP_ASSERT_EQ(wire.starting_coins, static_cast<int64_t>(host.profile().starting_coins));
    PGMP_ASSERT_EQ(wire.fam_starting_coins,
                   static_cast<int64_t>(host.profile().fam_starting_coins));
    PGMP_ASSERT_EQ(wire.unlocked_drink_ids.size(), 12u);
    PGMP_ASSERT_EQ(wire.unlocked_card_ids.size(), 10u);
    PGMP_ASSERT_EQ(wire.card_ranks.size(), 20u);
    PGMP_ASSERT_EQ(wire.profile_hash, compute_fair_profile_hash(host.profile()));

    const std::vector<uint8_t> bytes = pgmp::v3::encode_payload(wire);
    PGMP_ASSERT(!bytes.empty());
    pgmp::v3::RoomSettingsV3 decoded;
    PGMP_ASSERT(pgmp::v3::decode_payload(bytes, decoded));
    RoomConfig cfg;
    std::string err;
    PGMP_ASSERT(from_room_settings_v3(decoded, cfg, &err));
    PGMP_ASSERT(cfg.mode == PvpMode::ModeB_ClientFam);
    PGMP_ASSERT_EQ(cfg.settings_revision, host.settings_revision());
    PGMP_ASSERT(cfg.profile == host.profile());
    PGMP_ASSERT_EQ(cfg.profile_hash, host.profile_hash());

    pgmp::v3::RoomSettingsV3 odd = decoded;
    odd.card_ranks.push_back(1);
    RoomConfig bad_cfg;
    PGMP_ASSERT(!from_room_settings_v3(odd, bad_cfg, &err));

    pgmp::v3::RoomSettingsV3 bad_status = decoded;
    bad_status.unlocked_card_ids.push_back(101);
    PGMP_ASSERT(!from_room_settings_v3(bad_status, bad_cfg, &err));

    pgmp::v3::RoomSettingsV3 bad_drink = decoded;
    bad_drink.unlocked_drink_ids.clear();
    bad_drink.unlocked_drink_ids.push_back(30);
    PGMP_ASSERT(!from_room_settings_v3(bad_drink, bad_cfg, &err));
}

void test_apply_mode_a() {
    const FairProfile p = make_custom_profile();
    std::string err;
    PGMP_ASSERT(validate_fair_profile(p, &err));
    DuelState state;
    PGMP_ASSERT(apply_fair_profile_to_state(p, PvpMode::ModeA_Symmetric, state));
    PGMP_ASSERT(state.mode == PvpMode::ModeA_Symmetric);
    for (size_t i = 0; i < state.seats.size(); ++i) {
        const SeatState& seat = state.seats[i];
        const SeatId id = static_cast<SeatId>(i);
        PGMP_ASSERT(seat.seat == id);
        PGMP_ASSERT_EQ(seat.coins, p.starting_coins);
        PGMP_ASSERT_EQ(seat.level, p.player_level);
        PGMP_ASSERT_EQ(seat.xp, p.player_xp);
        PGMP_ASSERT_EQ(seat.drinker.alcohol_max, p.alcohol_max);
        PGMP_ASSERT_EQ(seat.base_hand_limit, p.base_hand_limit);
        PGMP_ASSERT_EQ(seat.initial_hand_count, p.initial_hand_count);
        PGMP_ASSERT(seat.unlocked_drink_ids == p.unlocked_drink_ids);
        PGMP_ASSERT(seat.unlocked_card_ids == p.unlocked_card_ids);
        PGMP_ASSERT_EQ(seat.card_ranks.size(), p.card_ranks.size());
        for (size_t j = 0; j < p.card_ranks.size(); ++j) {
            PGMP_ASSERT_EQ(seat.card_ranks[j].card_id, p.card_ranks[j].card_id);
            PGMP_ASSERT_EQ(seat.card_ranks[j].rank, p.card_ranks[j].rank);
        }
        const SeatCapability cap = make_seat_capability(id, PvpMode::ModeA_Symmetric);
        PGMP_ASSERT_EQ(seat.cap.has_player_kit, cap.has_player_kit);
        PGMP_ASSERT_EQ(seat.cap.can_play_cards, cap.can_play_cards);
        PGMP_ASSERT_EQ(seat.cap.can_cast_paid_fam_rule, cap.can_cast_paid_fam_rule);
        PGMP_ASSERT_EQ(seat.cap.can_pick_glass, cap.can_pick_glass);
    }
}

void test_apply_mode_b() {
    const FairProfile p = make_custom_profile();
    DuelState state;
    PGMP_ASSERT(apply_fair_profile_to_state(p, PvpMode::ModeB_ClientFam, state));
    PGMP_ASSERT(state.mode == PvpMode::ModeB_ClientFam);
    const SeatState& host = state.seats[0];
    const SeatState& client = state.seats[1];
    PGMP_ASSERT_EQ(host.coins, p.starting_coins);
    PGMP_ASSERT_EQ(host.level, p.player_level);
    PGMP_ASSERT_EQ(host.xp, p.player_xp);
    PGMP_ASSERT_EQ(host.drinker.alcohol_max, p.alcohol_max);
    PGMP_ASSERT_EQ(host.base_hand_limit, p.base_hand_limit);
    PGMP_ASSERT_EQ(host.initial_hand_count, p.initial_hand_count);
    PGMP_ASSERT(host.unlocked_drink_ids == p.unlocked_drink_ids);
    PGMP_ASSERT(host.unlocked_card_ids == p.unlocked_card_ids);
    PGMP_ASSERT_EQ(host.card_ranks.size(), p.card_ranks.size());
    const SeatCapability host_cap = make_seat_capability(SeatId::Host, PvpMode::ModeB_ClientFam);
    PGMP_ASSERT_EQ(host.cap.has_player_kit, host_cap.has_player_kit);
    PGMP_ASSERT_EQ(host.cap.can_play_cards, host_cap.can_play_cards);

    PGMP_ASSERT_EQ(client.coins, p.fam_starting_coins);
    PGMP_ASSERT_EQ(client.drinker.alcohol_max, p.alcohol_max);
    PGMP_ASSERT_EQ(client.level, 0u);
    PGMP_ASSERT_EQ(client.xp, 0u);
    PGMP_ASSERT_EQ(client.base_hand_limit, 0);
    PGMP_ASSERT_EQ(client.initial_hand_count, 0);
    PGMP_ASSERT(client.unlocked_drink_ids.empty());
    PGMP_ASSERT(client.unlocked_card_ids.empty());
    PGMP_ASSERT(client.card_ranks.empty());
    const SeatCapability client_cap =
        make_seat_capability(SeatId::Client, PvpMode::ModeB_ClientFam);
    PGMP_ASSERT_EQ(client.cap.has_player_kit, client_cap.has_player_kit);
    PGMP_ASSERT_EQ(client.cap.has_player_kit, false);
    PGMP_ASSERT_EQ(client.cap.can_play_cards, false);
    PGMP_ASSERT_EQ(client.cap.can_cast_paid_fam_rule, true);
    PGMP_ASSERT_EQ(client.cap.can_pick_glass, true);

    FairProfile invalid = p;
    invalid.starting_coins = -5;
    DuelState untouched;
    untouched.mode = PvpMode::ModeA_Symmetric;
    PGMP_ASSERT(!apply_fair_profile_to_state(invalid, PvpMode::ModeB_ClientFam, untouched));
    PGMP_ASSERT(untouched.mode == PvpMode::ModeA_Symmetric);
}

void test_room_model_locks_and_drift() {
    RoomModel host;
    std::string err;
    PGMP_ASSERT(host.is_editable());
    PGMP_ASSERT_EQ(host.settings_revision(), 0u);
    PGMP_ASSERT_EQ(host.profile_hash(), compute_fair_profile_hash(host.profile()));

    FairProfile p = make_custom_profile();
    PGMP_ASSERT(host.set_profile(p, &err));
    PGMP_ASSERT_EQ(host.settings_revision(), 1u);
    PGMP_ASSERT(host.profile() == p);
    PGMP_ASSERT_EQ(host.profile_hash(), compute_fair_profile_hash(p));
    const uint32_t rev_after_profile = host.settings_revision();
    const uint32_t hash_after_profile = host.profile_hash();

    FairProfile bad = p;
    bad.base_hand_limit = 0;
    bad.initial_hand_count = 0;
    PGMP_ASSERT(!host.set_profile(bad, &err));
    PGMP_ASSERT_EQ(host.settings_revision(), rev_after_profile);
    PGMP_ASSERT_EQ(host.profile_hash(), hash_after_profile);
    PGMP_ASSERT(host.profile() == p);

    PGMP_ASSERT(host.apply_preset(make_full_unlock_preset(), &err));
    PGMP_ASSERT(host.settings_revision() > rev_after_profile);
    PGMP_ASSERT(host.profile() == make_full_unlock_preset());
    const uint32_t rev_after_preset = host.settings_revision();
    const uint32_t hash_after_preset = host.profile_hash();
    PGMP_ASSERT(hash_after_preset != hash_after_profile);

    PGMP_ASSERT(host.set_mode(PvpMode::ModeB_ClientFam, &err));
    PGMP_ASSERT(host.mode() == PvpMode::ModeB_ClientFam);
    const uint32_t rev = host.settings_revision();
    const uint32_t hash = host.profile_hash();
    PGMP_ASSERT(rev > rev_after_preset);
    PGMP_ASSERT(host.verify_accepted_hash(rev, hash));
    PGMP_ASSERT(!host.verify_accepted_hash(rev, hash ^ 0x1u));
    PGMP_ASSERT(!host.verify_accepted_hash(rev - 1, hash));
    PGMP_ASSERT(!host.verify_accepted_hash(rev_after_preset, hash_after_preset));

    PGMP_ASSERT(host.lock_for_invite());
    PGMP_ASSERT(host.lock_state() == RoomLockState::LockedByInvite);
    PGMP_ASSERT(host.is_locked());
    PGMP_ASSERT(!host.is_editable());
    PGMP_ASSERT(!host.set_profile(make_default_fair_profile(), &err));
    PGMP_ASSERT(!host.set_mode(PvpMode::ModeA_Symmetric, &err));
    PGMP_ASSERT(!host.apply_preset(FairPreset::Default, &err));
    PGMP_ASSERT_EQ(host.settings_revision(), rev);
    PGMP_ASSERT(host.mode() == PvpMode::ModeB_ClientFam);

    bool invalidated = false;
    FairProfile edited = p;
    edited.starting_coins = 123;
    PGMP_ASSERT(host.set_profile(edited, &err, &invalidated));
    PGMP_ASSERT(invalidated);
    PGMP_ASSERT(host.is_editable());
    PGMP_ASSERT(host.profile() == edited);
    PGMP_ASSERT(host.settings_revision() > rev);
    PGMP_ASSERT(!host.verify_accepted_hash(rev, hash));

    PGMP_ASSERT(host.lock_for_invite());
    PGMP_ASSERT(host.lock_for_match());
    PGMP_ASSERT(host.lock_state() == RoomLockState::LockedByMatch);
    const uint32_t locked_rev = host.settings_revision();
    invalidated = false;
    PGMP_ASSERT(!host.set_profile(make_default_fair_profile(), &err, &invalidated));
    PGMP_ASSERT(!invalidated);
    PGMP_ASSERT(!host.set_mode(PvpMode::ModeA_Symmetric, &err, &invalidated));
    PGMP_ASSERT(!invalidated);
    PGMP_ASSERT(!host.apply_preset(FairPreset::FullUnlock, &err, &invalidated));
    PGMP_ASSERT(!invalidated);
    PGMP_ASSERT_EQ(host.settings_revision(), locked_rev);
    PGMP_ASSERT(host.profile() == edited);

    PGMP_ASSERT(host.unlock_to_lobby());
    PGMP_ASSERT(host.is_editable());
    PGMP_ASSERT(host.set_mode(PvpMode::ModeA_Symmetric, &err));
    PGMP_ASSERT(host.mode() == PvpMode::ModeA_Symmetric);
}

void test_room_model_remote() {
    RoomModel host;
    std::string err;
    PGMP_ASSERT(host.apply_preset(FairPreset::FullUnlock, &err));
    PGMP_ASSERT(host.set_mode(PvpMode::ModeB_ClientFam, &err));
    const pgmp::v3::RoomSettingsV3 wire = to_room_settings_v3(host.config());

    RoomModel client;
    PGMP_ASSERT(client.apply_remote_settings(wire, &err));
    PGMP_ASSERT(client.profile() == host.profile());
    PGMP_ASSERT(client.mode() == PvpMode::ModeB_ClientFam);
    PGMP_ASSERT_EQ(client.settings_revision(), host.settings_revision());
    PGMP_ASSERT_EQ(client.profile_hash(), host.profile_hash());
    PGMP_ASSERT(client.verify_accepted_hash(host.settings_revision(), host.profile_hash()));

    pgmp::v3::RoomSettingsV3 tampered_hash = wire;
    tampered_hash.profile_hash ^= 0x12345678u;
    RoomModel client_reject;
    PGMP_ASSERT(!client_reject.apply_remote_settings(tampered_hash, &err));
    PGMP_ASSERT(!err.empty());
    PGMP_ASSERT(client_reject.is_editable());

    pgmp::v3::RoomSettingsV3 tampered_value = wire;
    tampered_value.starting_coins = 500;
    PGMP_ASSERT(!client_reject.apply_remote_settings(tampered_value, &err));
    PGMP_ASSERT(!err.empty());

    pgmp::v3::RoomSettingsV3 tampered_status = wire;
    tampered_status.unlocked_card_ids.push_back(101);
    PGMP_ASSERT(!client_reject.apply_remote_settings(tampered_status, &err));

    pgmp::v3::RoomSettingsV3 tampered_rank = wire;
    tampered_rank.card_ranks[1] = 9;
    PGMP_ASSERT(!client_reject.apply_remote_settings(tampered_rank, &err));

    PGMP_ASSERT(client.lock_for_invite());
    PGMP_ASSERT(client.apply_remote_settings(wire, &err));
    PGMP_ASSERT(client.lock_for_match());
    PGMP_ASSERT(!client.lock_for_invite());
    PGMP_ASSERT(client.lock_state() == RoomLockState::LockedByMatch);
    pgmp::v3::RoomSettingsV3 drift = wire;
    drift.settings_revision += 1;
    PGMP_ASSERT(!client.apply_remote_settings(drift, &err));
    PGMP_ASSERT(!err.empty());

    RoomConfig roundtrip_cfg;
    const pgmp::v3::RoomSettingsV3 base_wire =
        to_room_settings_v3(RoomModel{}.config());
    PGMP_ASSERT(from_room_settings_v3(base_wire, roundtrip_cfg, &err));
    PGMP_ASSERT_EQ(base_wire.profile_hash,
                   compute_fair_profile_hash(roundtrip_cfg.profile));
}

std::string join_lines(const std::vector<std::string>& lines) {
    std::string joined;
    for (const std::string& line : lines) {
        joined += line;
        joined += "\n";
    }
    return joined;
}

bool has_line_with(const std::vector<std::string>& lines, const std::string& a,
                   const std::string& b) {
    for (const std::string& line : lines) {
        if (line.find(a) != std::string::npos && line.find(b) != std::string::npos) {
            return true;
        }
    }
    return false;
}

void test_summary_lines() {
    RoomModel model;
    PGMP_ASSERT(model.apply_preset(make_custom_profile()));

    const std::vector<std::string> host_a = build_room_summary_lines(model, true);
    const std::string host_a_text = join_lines(host_a);
    PGMP_ASSERT(host_a_text.find("Mode A 对称 PvP") != std::string::npos);
    PGMP_ASSERT(host_a_text.find("[房主]") != std::string::npos);
    PGMP_ASSERT(host_a_text.find("[客机]") != std::string::npos);
    PGMP_ASSERT(host_a_text.find(u8"可编辑") != std::string::npos);
    PGMP_ASSERT(host_a_text.find(u8"只读") == std::string::npos);
    PGMP_ASSERT(host_a_text.find(u8"N/A（梵侧）") == std::string::npos);
    PGMP_ASSERT(has_line_with(host_a, "[房主]", u8"起始金币: 77"));
    PGMP_ASSERT(has_line_with(host_a, "[客机]", u8"起始金币: 77"));
    PGMP_ASSERT(has_line_with(host_a, "[客机]", u8"酒量上限: 33"));

    const std::vector<std::string> client_a = build_room_summary_lines(model, false);
    const std::string client_a_text = join_lines(client_a);
    PGMP_ASSERT(client_a_text.find(u8"只读") != std::string::npos);
    PGMP_ASSERT(client_a_text.find(u8"N/A（梵侧）") == std::string::npos);
    PGMP_ASSERT(has_line_with(client_a, "[客机]", u8"起始金币: 77"));

    PGMP_ASSERT(model.set_mode(PvpMode::ModeB_ClientFam));
    const std::vector<std::string> host_b = build_room_summary_lines(model, true);
    const std::string host_b_text = join_lines(host_b);
    PGMP_ASSERT(host_b_text.find(u8"Mode B 主机玩家 vs 客机梵") != std::string::npos);
    PGMP_ASSERT(has_line_with(host_b, "[房主/玩家]", u8"起始金币: 77"));
    PGMP_ASSERT(has_line_with(host_b, "[房主/玩家]", u8"酒量上限: 33"));
    PGMP_ASSERT(has_line_with(host_b, "[客机/梵]", u8"N/A（梵侧）"));
    PGMP_ASSERT(has_line_with(host_b, "[客机/梵]", u8"梵金币池: 88"));

    const std::vector<std::string> client_b = build_room_summary_lines(model, false);
    const std::string client_b_text = join_lines(client_b);
    PGMP_ASSERT(client_b_text.find(u8"只读") != std::string::npos);
    PGMP_ASSERT(client_b_text.find(u8"N/A（梵侧）") != std::string::npos);
    PGMP_ASSERT(client_b_text.find(u8"Mode B 主机玩家 vs 客机梵") != std::string::npos);
    PGMP_ASSERT(has_line_with(client_b, "[客机/梵]", u8"起始金币: N/A（梵侧）"));
    PGMP_ASSERT(has_line_with(client_b, "[客机/梵]", u8"玩家等级: N/A（梵侧）"));
    PGMP_ASSERT(has_line_with(client_b, "[客机/梵]", u8"手牌上限: N/A（梵侧）"));
    PGMP_ASSERT(has_line_with(client_b, "[客机/梵]", u8"初始手牌: N/A（梵侧）"));
    PGMP_ASSERT(has_line_with(client_b, "[客机/梵]", u8"解锁饮品: N/A（梵侧）"));
    PGMP_ASSERT(has_line_with(client_b, "[客机/梵]", u8"解锁卡牌: N/A（梵侧）"));
    PGMP_ASSERT(has_line_with(client_b, "[客机/梵]", u8"卡牌等级: N/A（梵侧）"));
    PGMP_ASSERT(has_line_with(client_b, "[客机/梵]", u8"酒量上限: 33"));
    PGMP_ASSERT(has_line_with(client_b, "[客机/梵]", u8"梵金币池: 88"));
    PGMP_ASSERT(has_line_with(client_b, "[房主/玩家]", u8"起始金币: 77"));

    PGMP_ASSERT(model.lock_for_invite());
    const std::string locked_invite_text =
        join_lines(build_room_summary_lines(model, true));
    PGMP_ASSERT(locked_invite_text.find(u8"邀请锁定") != std::string::npos);
    PGMP_ASSERT(locked_invite_text.find(u8"锁定横幅") != std::string::npos);
    PGMP_ASSERT(model.lock_for_match());
    const std::string locked_match_text =
        join_lines(build_room_summary_lines(model, false));
    PGMP_ASSERT(locked_match_text.find(u8"对局锁定") != std::string::npos);
    PGMP_ASSERT(locked_match_text.find(u8"锁定横幅") != std::string::npos);
}

} // namespace

void test_custom_preset_store() {
    const std::filesystem::path file =
        std::filesystem::temp_directory_path() / "pgmp_room_presets_test.ini";
    std::error_code ec;
    std::filesystem::remove(file, ec);

    RoomPresetStore store(file.string());
    std::string err;
    PGMP_ASSERT(store.load(&err));
    PGMP_ASSERT(store.presets().empty());

    const FairProfile custom = make_custom_profile();
    PGMP_ASSERT(store.save(u8"我的规则", PvpMode::ModeB_ClientFam, custom, &err));
    PGMP_ASSERT_EQ(store.presets().size(), size_t{1});
    PGMP_ASSERT_EQ(store.presets()[0].name, std::string(u8"我的规则"));
    PGMP_ASSERT_EQ(store.presets()[0].mode, PvpMode::ModeB_ClientFam);
    PGMP_ASSERT(store.presets()[0].profile == custom);

    FairProfile second = make_full_unlock_preset();
    second.enabled = false;
    PGMP_ASSERT(store.save(u8"我的规则", PvpMode::ModeA_Symmetric, second, &err));
    PGMP_ASSERT_EQ(store.presets().size(), size_t{1});
    PGMP_ASSERT_EQ(store.presets()[0].mode, PvpMode::ModeA_Symmetric);
    PGMP_ASSERT(store.presets()[0].profile == second);

    PGMP_ASSERT(store.save(u8"快攻规则", PvpMode::ModeB_ClientFam, custom, &err));
    PGMP_ASSERT_EQ(store.presets().size(), size_t{2});

    RoomPresetStore reloaded(file.string());
    PGMP_ASSERT(reloaded.load(&err));
    PGMP_ASSERT_EQ(reloaded.presets().size(), size_t{2});
    PGMP_ASSERT_EQ(reloaded.presets()[0].name, std::string(u8"我的规则"));
    PGMP_ASSERT_EQ(reloaded.presets()[0].mode, PvpMode::ModeA_Symmetric);
    PGMP_ASSERT(reloaded.presets()[0].profile == second);
    PGMP_ASSERT_EQ(reloaded.presets()[1].name, std::string(u8"快攻规则"));
    PGMP_ASSERT_EQ(reloaded.presets()[1].mode, PvpMode::ModeB_ClientFam);
    PGMP_ASSERT(reloaded.presets()[1].profile == custom);

    FairProfile invalid = custom;
    invalid.starting_coins = 5000;
    PGMP_ASSERT(!store.save(u8"坏预设", PvpMode::ModeA_Symmetric, invalid, &err));
    PGMP_ASSERT(!err.empty());
    err.clear();
    PGMP_ASSERT(!store.save("   ", PvpMode::ModeA_Symmetric, custom, &err));
    PGMP_ASSERT(!err.empty());
    PGMP_ASSERT_EQ(store.presets().size(), size_t{2});

    std::string long_name;
    for (int i = 0; i < 80; ++i) {
        long_name.push_back('A');
    }
    PGMP_ASSERT(store.save("  \t" + long_name + "\n", PvpMode::ModeA_Symmetric, custom, &err));
    PGMP_ASSERT_EQ(store.presets().size(), size_t{3});
    PGMP_ASSERT_EQ(store.presets()[2].name.size(), RoomPresetStore::kMaxNameBytes);

    RoomModel model;
    PGMP_ASSERT(model.set_mode(PvpMode::ModeA_Symmetric));
    PGMP_ASSERT(model.lock_for_invite());
    bool invalidated = false;
    PGMP_ASSERT(model.apply_room_preset(PvpMode::ModeB_ClientFam, custom, &err, &invalidated));
    PGMP_ASSERT(invalidated);
    PGMP_ASSERT_EQ(model.mode(), PvpMode::ModeB_ClientFam);
    PGMP_ASSERT(model.profile() == custom);
    PGMP_ASSERT_EQ(model.profile_hash(), compute_fair_profile_hash(custom));
    PGMP_ASSERT(!model.apply_room_preset(PvpMode::ModeA_Symmetric, invalid, &err, &invalidated));
    PGMP_ASSERT(!err.empty());

    PGMP_ASSERT(store.erase(u8"快攻规则", &err));
    PGMP_ASSERT_EQ(store.presets().size(), size_t{2});
    RoomPresetStore after_delete(file.string());
    PGMP_ASSERT(after_delete.load(&err));
    PGMP_ASSERT_EQ(after_delete.presets().size(), size_t{2});
    PGMP_ASSERT(!store.erase(u8"不存在的预设", &err));

    RoomPresetStore repaired(file.string());
    const std::string text =
        "; comment\n"
        "[Preset.1]\n"
        "Name=合法\n"
        "Mode=B\n"
        "StartingCoins=50\n"
        "FamStartingCoins=60\n"
        "PlayerLevel=2\n"
        "AlcoholMax=20\n"
        "BaseHandLimit=4\n"
        "InitialHandCount=2\n"
        "Drinks=10,20\n"
        "Cards=1,2,3\n"
        "Ranks=1:2,2:1,3:1\n"
        "[Preset.2]\n"
        "Name=非法\n"
        "Mode=A\n"
        "StartingCoins=9999\n"
        "[Preset.3]\n"
        "Name=坏模式\n"
        "Mode=Z\n";
    PGMP_ASSERT(repaired.load_from_string(text, &err));
    PGMP_ASSERT_EQ(repaired.presets().size(), size_t{1});
    PGMP_ASSERT_EQ(repaired.presets()[0].name, std::string(u8"合法"));
    PGMP_ASSERT_EQ(repaired.presets()[0].mode, PvpMode::ModeB_ClientFam);
    PGMP_ASSERT_EQ(repaired.presets()[0].profile.starting_coins, 50);
    PGMP_ASSERT_EQ(repaired.presets()[0].profile.unlocked_card_ids.size(), size_t{3});

    std::filesystem::remove(file, ec);
}

void run_fair_profile_tests() {
    test_presets_and_validation();
    test_hash();
    test_roundtrip();
    test_apply_mode_a();
    test_apply_mode_b();
    test_room_model_locks_and_drift();
    test_room_model_remote();
    test_summary_lines();
    test_custom_preset_store();
}

#ifdef PGMP_FAIR_PROFILE_STANDALONE
int main() {
    try {
        run_fair_profile_tests();
        std::printf("fair_profile: PASS\n");
        return 0;
    } catch (const std::exception& exc) {
        std::fprintf(stderr, "fair_profile: FAIL: %s\n", exc.what());
        return 1;
    }
}
#endif
