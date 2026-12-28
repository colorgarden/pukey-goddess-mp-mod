#include "../src/sync_state.hpp"

#include <cassert>
#include <cstdio>
#include <vector>

using namespace pgmp;

namespace {

GlassSlotEntry make_glass(int32_t drink_id, int32_t alcohol, float multiplier, uint8_t flags) {
    GlassSlotEntry glass{};
    glass.drink_id = drink_id;
    glass.alcohol = alcohol;
    glass.multiplier = multiplier;
    glass.flags = flags;
    return glass;
}

CanonicalMatchState make_full_state() {
    CanonicalMatchState state{};
    state.match_id = 0xABCD1234u;
    state.revision = 17;
    state.session_seed = 0x99887766u;
    state.round_num = 3;
    state.host_alc_max = 180;
    state.client_alc_max = 160;
    state.host_goes_first = 1;
    state.coin_flip_host_won = 1;
    state.cool_off_override = 1;
    state.is_recover_coin_flip = 1;
    state.is_reverse_glass_select = 1;
    state.is_finished_1st_cheer = 0;

    state.deck.turn = 5;
    state.deck.deck_drink_ids = {101, 102, 103, 104, 105};
    state.deck.discard_drink_ids = {201, 202};

    state.board.turn = 5;
    state.board.phase = 3;
    state.board.glass_count = 3;
    state.board.reason = 2;
    state.board.glasses[0] = make_glass(301, 20, 1.5f, 1);
    state.board.glasses[1] = make_glass(302, 35, 2.25f, 3);
    state.board.glasses[2] = make_glass(303, 12, 0.75f, 7);

    state.inventory.turn = 5;
    state.inventory.equipped_skill_ids = {501, 502};
    state.inventory.equipped_ranks = {2, 4};
    state.inventory.drink_hand_ids = {601, 602, 603};
    state.inventory.sealed_skill_ids = {701, 702};
    state.inventory.face_down_skill_ids = {801, 802, 803};

    state.economy.host_balance = 1234567890123LL;
    state.economy.client_balance = -5000;
    state.economy.last_delta = 250;
    state.economy.last_slot = static_cast<uint8_t>(PlayerSlot::Client);
    state.economy.fair_pvp_baseline = 1;
    state.economy.last_reason = 9;
    state.economy.coin_gain_mult = 1.25f;
    state.economy.coin_used_mult = 0.5f;
    state.economy.fam_coin_gain_mult = 2.0f;

    state.rule.turn = 5;
    state.rule.gauge = 4;
    state.rule.gauge_max = 8;
    state.rule.primary_id = 9001;
    state.rule.partner_id = 9002;
    state.rule.last_suggested_id = 9001;
    state.rule.last_suggested_partner_id = 9002;
    state.rule.reroll_cost_paid = 30;
    state.rule.is_reroll = true;
    state.rule.active_skill_ids = {9001, 9002, 9003};

    state.host_drinker.busted = true;
    state.host_drinker.alcohol_current = 77;
    state.host_drinker.alcohol_previous = 70;
    state.host_drinker.alcohol_max = 100;
    state.host_drinker.alcohol_percent = 77.5f;
    state.host_drinker.level = 3;
    state.host_drinker.total_tp = 44;
    state.host_drinker.total_alcohol_consumed = 120;
    state.host_drinker.alcohol_state = 4;
    state.host_drinker.last_drink_power = 15;
    state.host_drinker.lp = 2;
    state.host_drinker.max_lp = 5;

    state.client_drinker.busted = false;
    state.client_drinker.alcohol_current = 33;
    state.client_drinker.alcohol_previous = 25;
    state.client_drinker.alcohol_max = 110;
    state.client_drinker.alcohol_percent = 30.0f;
    state.client_drinker.level = 1;
    state.client_drinker.total_tp = 18;
    state.client_drinker.total_alcohol_consumed = 65;
    state.client_drinker.alcohol_state = 2;
    state.client_drinker.last_drink_power = 9;
    state.client_drinker.lp = 1;
    state.client_drinker.max_lp = 4;

    state.host_soul.alcohol_max_bonus = 40;
    state.host_soul.free_change_count_bonus = 2;
    state.host_soul.hand_limit_bonus = 1;
    state.host_soul.required_alcohol_offset = -10;
    state.host_soul.coin_gained_multiplier = 1.5f;
    for (size_t i = 0; i < SOUL_RAW_STATE_BYTES; ++i) {
        state.host_soul.raw_passive_bytes[i] = static_cast<uint8_t>((i * 7u + 3u) & 0xFFu);
        state.host_soul.raw_round_bytes[i] = static_cast<uint8_t>((i * 11u + 5u) & 0xFFu);
    }
    state.host_soul.acquired_soul_ids = {11001, 11002};
    state.host_soul.acquired_soul_counts = {1, 2};
    state.host_soul.is_reset = true;
    state.host_soul.fair_pvp_baseline = false;

    state.client_soul.alcohol_max_bonus = 15;
    state.client_soul.free_change_count_bonus = 1;
    state.client_soul.hand_limit_bonus = 0;
    state.client_soul.required_alcohol_offset = 5;
    state.client_soul.coin_gained_multiplier = 0.75f;
    for (size_t i = 0; i < SOUL_RAW_STATE_BYTES; ++i) {
        state.client_soul.raw_passive_bytes[i] = static_cast<uint8_t>((i * 3u + 1u) & 0xFFu);
        state.client_soul.raw_round_bytes[i] = static_cast<uint8_t>((i * 13u + 9u) & 0xFFu);
    }
    state.client_soul.acquired_soul_ids = {22001};
    state.client_soul.acquired_soul_counts = {3};
    state.client_soul.is_reset = false;
    state.client_soul.fair_pvp_baseline = true;
    return state;
}

void test_snapshot_roundtrip() {
    const CanonicalMatchState state = make_full_state();
    const std::vector<uint8_t> payload = encode_full_snapshot(state);
    assert(!payload.empty());
    assert(payload.size() <= MAX_PAYLOAD_LEN);

    std::vector<uint8_t> wire;
    encode_frame(MsgType::FullStateSnapshot, 42, payload.data(),
                 static_cast<uint32_t>(payload.size()), wire);

    StreamDecoder decoder;
    decoder.feed(wire.data(), wire.size());
    DecodedPacket pkt;
    uint64_t crc_errors = 0;
    assert(decoder.next(pkt, &crc_errors));
    assert(pkt.type == MsgType::FullStateSnapshot);
    assert(pkt.seq == 42);
    assert(crc_errors == 0);

    CanonicalMatchState decoded{};
    assert(decode_full_snapshot(pkt, decoded));
    assert(decoded == state);
    assert(compute_state_hash(decoded) == compute_state_hash(state));

    CanonicalMatchState bad{};
    assert(!decode_full_snapshot(payload.data(), payload.size() - 1u, bad));
    std::vector<uint8_t> extended = payload;
    extended.push_back(0u);
    assert(!decode_full_snapshot(extended.data(), extended.size(), bad));

    DecodedPacket wrong_type = pkt;
    wrong_type.type = MsgType::ResyncRequest;
    assert(!decode_full_snapshot(wrong_type, bad));
}

void test_state_equality_and_hash() {
    const CanonicalMatchState base = make_full_state();
    CanonicalMatchState copy = base;
    assert(copy == base);
    assert(compute_state_hash(copy) == compute_state_hash(base));

    CanonicalMatchState changed = base;
    changed.deck.deck_drink_ids.push_back(999);
    assert(!(changed == base));
    assert(compute_state_hash(changed) != compute_state_hash(base));

    changed = base;
    changed.board.glasses[0].flags ^= 1u;
    assert(!(changed == base));
    assert(compute_state_hash(changed) != compute_state_hash(base));

    changed = base;
    changed.board.phase += 1;
    assert(!(changed == base));
    assert(compute_state_hash(changed) != compute_state_hash(base));

    changed = base;
    changed.inventory.sealed_skill_ids.clear();
    assert(!(changed == base));

    changed = base;
    changed.economy.host_balance += 1;
    assert(!(changed == base));

    changed = base;
    changed.economy.client_balance -= 1;
    assert(!(changed == base));
    assert(compute_state_hash(changed) != compute_state_hash(base));

    changed = base;
    changed.rule.gauge += 1;
    assert(!(changed == base));

    changed = base;
    changed.rule.active_skill_ids.push_back(1);
    assert(!(changed == base));
    assert(compute_state_hash(changed) != compute_state_hash(base));

    changed = base;
    changed.host_drinker.alcohol_current += 1;
    assert(!(changed == base));

    changed = base;
    changed.client_drinker.lp += 1;
    assert(!(changed == base));

    changed = base;
    changed.host_soul.raw_passive_bytes[0] ^= 0x1u;
    assert(!(changed == base));

    changed = base;
    changed.client_soul.acquired_soul_ids.push_back(5);
    assert(!(changed == base));

    changed = base;
    changed.client_soul.fair_pvp_baseline = false;
    assert(!(changed == base));
    assert(compute_state_hash(changed) != compute_state_hash(base));

    changed = base;
    changed.is_finished_1st_cheer = 1;
    assert(!(changed == base));
}

void test_event_deduplicator() {
    EventDeduplicator dedup;
    assert(dedup.accept(1, PlayerSlot::Host, 1));
    assert(dedup.last_seq(1, PlayerSlot::Host) == 1);
    assert(!dedup.accept(1, PlayerSlot::Host, 1));
    assert(!dedup.accept(1, PlayerSlot::Host, 0));
    assert(dedup.is_stale(1, PlayerSlot::Host, 1));
    assert(dedup.accept(1, PlayerSlot::Host, 5));
    assert(dedup.accept(1, PlayerSlot::Host, 9));
    assert(!dedup.accept(1, PlayerSlot::Host, 8));
    assert(dedup.last_seq(1, PlayerSlot::Host) == 9);

    assert(dedup.accept(1, PlayerSlot::Client, 1));
    assert(!dedup.accept(1, PlayerSlot::Client, 1));
    assert(dedup.accept(1, PlayerSlot::Client, 2));
    assert(dedup.last_seq(1, PlayerSlot::Client) == 2);
    assert(dedup.last_seq(1, PlayerSlot::Host) == 9);

    assert(dedup.accept(2, PlayerSlot::Host, 1));
    assert(dedup.accept(2, PlayerSlot::Client, 1));

    assert(dedup.accept(9, PlayerSlot::Client, 0));
    assert(!dedup.accept(9, PlayerSlot::Client, 0));
    assert(dedup.accept(9, PlayerSlot::Client, 1));

    assert(dedup.accept_revision(1, 10));
    assert(dedup.last_revision(1) == 10);
    assert(!dedup.accept_revision(1, 10));
    assert(!dedup.accept_revision(1, 9));
    assert(dedup.accept_revision(1, 11));
    assert(dedup.accept_revision(2, 1));
    assert(dedup.last_revision(2) == 1);

    dedup.reset();
    assert(dedup.accept(1, PlayerSlot::Host, 1));
    assert(dedup.accept_revision(1, 1));
    assert(dedup.last_seq(3, PlayerSlot::Host) == 0);
}

void test_player_slot_values() {
    assert(static_cast<uint8_t>(PlayerSlot::Host) == 0);
    assert(static_cast<uint8_t>(PlayerSlot::Client) == 1);
}

} // namespace

void run_sync_state_tests() {
    test_player_slot_values();
    test_snapshot_roundtrip();
    test_state_equality_and_hash();
    test_event_deduplicator();
    std::printf("[PASS] sync_state tests\n");
}
