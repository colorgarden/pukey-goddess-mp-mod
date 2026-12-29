#pragma once

#include "duel_core_fixtures.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace duel_test {

using namespace pgmp::pvp;

inline void check_state_codec_hash() {
    DuelState state = make_state();
    std::string err;
    PGMP_ASSERT(validate_invariants(state, &err));
    std::vector<uint8_t> bytes;
    serialize_state(state, bytes);
    PGMP_ASSERT(!bytes.empty());
    DuelState decoded;
    PGMP_ASSERT(deserialize_state(bytes.data(), bytes.size(), decoded));
    std::vector<uint8_t> bytes2;
    serialize_state(decoded, bytes2);
    PGMP_ASSERT(bytes == bytes2);
    PGMP_ASSERT_EQ(compute_duel_hash(state), compute_duel_hash(decoded));
    PGMP_ASSERT_EQ(decoded.match_id, state.match_id);
    PGMP_ASSERT_EQ(decoded.phase, state.phase);
    PGMP_ASSERT_EQ(decoded.seats[1].hand[0].rank, static_cast<uint8_t>(2));
    PGMP_ASSERT_EQ(decoded.board[1].drink_id, static_cast<uint32_t>(20));
    PGMP_ASSERT(decoded.active_rules == state.active_rules);
    PGMP_ASSERT(decoded.pending_decision.option_ids == state.pending_decision.option_ids);

    DuelState state2 = make_state();
    PGMP_ASSERT_EQ(compute_duel_hash(state), compute_duel_hash(state2));
    std::vector<uint8_t> bytes3;
    serialize_state(state2, bytes3);
    PGMP_ASSERT(bytes == bytes3);
    PGMP_ASSERT(!deserialize_state(bytes.data(), bytes.size() - 1, decoded));
    std::vector<uint8_t> extra = bytes;
    extra.push_back(0u);
    PGMP_ASSERT(!deserialize_state(extra.data(), extra.size(), decoded));
    std::vector<uint8_t> bad = bytes;
    bad[0] = static_cast<uint8_t>(bad[0] ^ 0xFFu);
    PGMP_ASSERT(!deserialize_state(bad.data(), bad.size(), decoded));
    PGMP_ASSERT_EQ(compute_duel_hash(decoded), compute_duel_hash(state));

    const DuelState& base = state;
    const uint64_t base_hash = compute_duel_hash(base);
#define EXPECT_HASH(field, mutation)                                                \
    expect_hash_change(base, base_hash, field, [](DuelState& s) { mutation; })
    EXPECT_HASH("match_id", s.match_id += "x");
    EXPECT_HASH("epoch", s.epoch += 1u);
    EXPECT_HASH("revision", s.revision += 1u);
    EXPECT_HASH("mode", s.mode = PvpMode::ModeA_Symmetric);
    EXPECT_HASH("phase", s.phase = DuelPhase::RoundEnd);
    EXPECT_HASH("round_number", s.round_number += 1u);
    EXPECT_HASH("first_seat", s.first_seat = SeatId::Client);
    EXPECT_HASH("rng", s.rng.next_u64(RngStreamId::DecisionRoll));
    EXPECT_HASH("dish_drink_ids", s.dish_drink_ids[0] = 20u);
    EXPECT_HASH("active_rules", s.active_rules.push_back(5u));
    EXPECT_HASH("pending_next_round_rules", s.pending_next_round_rules.push_back(5u));
    EXPECT_HASH("queued_rule_proposals", s.queued_rule_proposals.push_back(9u));
    EXPECT_HASH("active_rule_proposal_seat", s.active_rule_proposal_seat = SeatId::Host);
    EXPECT_HASH("active_rule_proposal_id", s.active_rule_proposal_id = 8u);
    EXPECT_HASH("coin_gain_mult", s.coin_gain_mult += 1);
    EXPECT_HASH("coin_used_mult", s.coin_used_mult += 1);
    EXPECT_HASH("glass_alcohol_mult", s.glass_alcohol_mult += 1);
    EXPECT_HASH("fam_gauge_mult", s.fam_gauge_mult += 1);
    EXPECT_HASH("trick_tax_cost", s.trick_tax_cost += 1);
    EXPECT_HASH("brain_fog_req_bonus", s.brain_fog_req_bonus += 1);
    EXPECT_HASH("pending_decision.decision_id", s.pending_decision.decision_id += 1u);
    EXPECT_HASH("pending_decision.seat", s.pending_decision.seat = SeatId::Host);
    EXPECT_HASH("pending_decision.kind", s.pending_decision.kind += 1u);
    EXPECT_HASH("pending_decision.context_hash", s.pending_decision.context_hash += 1u);
    EXPECT_HASH("pending_decision.option_ids", s.pending_decision.option_ids.push_back(3u));
    EXPECT_HASH("pending_decision.active", s.pending_decision.active = false);
    EXPECT_HASH("last_event_id", s.last_event_id += 1u);
    EXPECT_HASH("paused", s.paused = true);
    EXPECT_HASH("outcome", s.outcome = MatchOutcome::HostWin);
    EXPECT_HASH("glass_commit_seat0", s.glass_commit_seat0 = 0);
    EXPECT_HASH("glass_commit_seat1", s.glass_commit_seat1 = 2);
    EXPECT_HASH("seats[0].seat", s.seats[0].seat = SeatId::Client);
    EXPECT_HASH("seats[0].name", s.seats[0].name += "x");
    EXPECT_HASH("seats[0].cap.has_player_kit", s.seats[0].cap.has_player_kit = false);
    EXPECT_HASH("seats[0].cap.can_play_cards", s.seats[0].cap.can_play_cards = false);
    EXPECT_HASH("seats[0].cap.can_reroll_dish", s.seats[0].cap.can_reroll_dish = false);
    EXPECT_HASH("seats[0].cap.can_accept_or_change_rule",
                s.seats[0].cap.can_accept_or_change_rule = false);
    EXPECT_HASH("seats[0].cap.can_cast_paid_fam_rule",
                s.seats[0].cap.can_cast_paid_fam_rule = false);
    EXPECT_HASH("seats[0].cap.can_pick_glass", s.seats[0].cap.can_pick_glass = false);
    EXPECT_HASH("seats[0].drinker.alcohol_current",
                s.seats[0].drinker.alcohol_current += 1);
    EXPECT_HASH("seats[0].drinker.alcohol_previous",
                s.seats[0].drinker.alcohol_previous += 1);
    EXPECT_HASH("seats[0].drinker.alcohol_max", s.seats[0].drinker.alcohol_max += 1);
    EXPECT_HASH("seats[0].drinker.total_tp", s.seats[0].drinker.total_tp += 1u);
    EXPECT_HASH("seats[0].drinker.total_alcohol_consumed",
                s.seats[0].drinker.total_alcohol_consumed += 1);
    EXPECT_HASH("seats[0].drinker.busted", s.seats[0].drinker.busted = true);
    EXPECT_HASH("seats[0].drinker.overkill", s.seats[0].drinker.overkill = true);
    EXPECT_HASH("seats[0].drinker.alcohol_state",
                s.seats[0].drinker.alcohol_state = AlcoholState::Large);
    EXPECT_HASH("seats[0].drinker.last_drink_strong",
                s.seats[0].drinker.last_drink_strong = true);
    EXPECT_HASH("seats[0].coins", s.seats[0].coins += 1);
    EXPECT_HASH("seats[0].level", s.seats[0].level += 1u);
    EXPECT_HASH("seats[0].xp", s.seats[0].xp += 1u);
    EXPECT_HASH("seats[0].base_hand_limit", s.seats[0].base_hand_limit += 1);
    EXPECT_HASH("seats[0].initial_hand_count", s.seats[0].initial_hand_count += 1);
    EXPECT_HASH("seats[0].cup_counter", s.seats[0].cup_counter += 1u);
    EXPECT_HASH("seats[0].unlocked_drink_ids",
                s.seats[0].unlocked_drink_ids.push_back(40u));
    EXPECT_HASH("seats[0].unlocked_card_ids",
                s.seats[0].unlocked_card_ids.push_back(4u));
    EXPECT_HASH("seats[0].card_ranks[0].card_id",
                s.seats[0].card_ranks[0].card_id = 5u);
    EXPECT_HASH("seats[0].card_ranks[0].rank", s.seats[0].card_ranks[0].rank = 4u);
    EXPECT_HASH("seats[0].hand[0].instance_id",
                s.seats[0].hand[0].instance_id += 1u);
    EXPECT_HASH("seats[0].hand[0].card_id", s.seats[0].hand[0].card_id = 2u);
    EXPECT_HASH("seats[0].hand[0].rank", s.seats[0].hand[0].rank = 4u);
    EXPECT_HASH("seats[0].hand[0].sealed", s.seats[0].hand[0].sealed = true);
    EXPECT_HASH("seats[0].hand[0].face_down", s.seats[0].hand[0].face_down = true);
    EXPECT_HASH("seats[0].hand[0].remaining_turns",
                s.seats[0].hand[0].remaining_turns = 3u);
    EXPECT_HASH("seats[0].discard_card_ids", s.seats[0].discard_card_ids.push_back(4u));
    EXPECT_HASH("seats[0].played_cards_this_round",
                s.seats[0].played_cards_this_round.push_back(2u));
    EXPECT_HASH("seats[0].active_status_offset", s.seats[0].active_status_offset += 1);
    EXPECT_HASH("seats[0].glasses_drunk_this_match",
                s.seats[0].glasses_drunk_this_match += 1u);
    EXPECT_HASH("seats[0].free_rerolls_used_this_turn",
                s.seats[0].free_rerolls_used_this_turn += 1u);
    EXPECT_HASH("seats[0].rerolls_this_turn", s.seats[0].rerolls_this_turn += 1u);
    EXPECT_HASH("seats[0].locked_card_id_this_turn",
                s.seats[0].locked_card_id_this_turn = 2u);
    EXPECT_HASH("seats[1].cup_counter", s.seats[1].cup_counter += 1u);
    EXPECT_HASH("board[0].slot", s.board[0].slot = 7u);
    EXPECT_HASH("board[0].drink_id", s.board[0].drink_id = 20u);
    EXPECT_HASH("board[0].base_alcohol", s.board[0].base_alcohol = 2);
    EXPECT_HASH("board[0].final_alcohol", s.board[0].final_alcohol = 2);
    EXPECT_HASH("board[0].multiplier", s.board[0].multiplier = 2);
    EXPECT_HASH("board[0].opened_by_mask", s.board[0].opened_by_mask = 2u);
    EXPECT_HASH("board[0].selected_by_mask", s.board[0].selected_by_mask = 2u);
    EXPECT_HASH("board[0].destroyed", s.board[0].destroyed = true);
    EXPECT_HASH("board[0].blessed_count", s.board[0].blessed_count = 1u);
    EXPECT_HASH("board[2].drink_id", s.board[2].drink_id = 30u);
#undef EXPECT_HASH
}

} // namespace duel_test
