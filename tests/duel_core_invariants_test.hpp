#pragma once

#include "duel_core_fixtures.hpp"

#include <string>

namespace duel_test {

using namespace pgmp::pvp;

inline void check_invariants() {
    DuelState valid = make_state();
    std::string err;
    PGMP_ASSERT(validate_invariants(valid, &err));

    DuelState edge = valid;
    edge.seats[0].drinker.alcohol_current = 0;
    edge.seats[0].drinker.alcohol_max = 0;
    edge.seats[0].drinker.total_tp = 3;
    edge.board[0].base_alcohol = -99;
    edge.board[0].final_alcohol = 99;
    edge.board[0].opened_by_mask = 3;
    PGMP_ASSERT(validate_invariants(edge, &err));

    DuelState s = valid;
    s.seats[0].drinker.alcohol_current = -1;
    expect_invalid(s, "negative alcohol_current");
    s = valid;
    s.seats[0].drinker.alcohol_max = -1;
    expect_invalid(s, "negative alcohol_max");
    s = valid;
    s.seats[0].drinker.total_tp = 4;
    expect_invalid(s, "tp > 3");
    s = valid;
    s.board[0].drink_id = 9999u;
    expect_invalid(s, "unknown board drink");
    s = valid;
    s.dish_drink_ids[1] = 9999u;
    expect_invalid(s, "unknown dish drink");
    s = valid;
    s.active_rules = {1u, 9999u};
    expect_invalid(s, "unknown active rule");
    s = valid;
    s.active_rules = {3u, 1u};
    expect_invalid(s, "unsorted active rules");
    s = valid;
    s.queued_rule_proposals.push_back(9999u);
    expect_invalid(s, "unknown queued rule");
    s = valid;
    s.seats[0].hand[0].card_id = 9999u;
    expect_invalid(s, "unknown hand card");
    s = valid;
    s.seats[0].hand[0].rank = 0;
    expect_invalid(s, "hand rank 0");
    s = valid;
    s.seats[0].hand[0].rank = 5;
    expect_invalid(s, "hand rank 5");
    s = valid;
    s.seats[0].hand[0].instance_id = 0;
    expect_invalid(s, "hand instance id 0");
    s = valid;
    s.seats[0].hand.push_back(s.seats[0].hand[0]);
    expect_invalid(s, "duplicate hand instance id");
    s = valid;
    s.seats[0].unlocked_drink_ids = {20u, 10u};
    expect_invalid(s, "unsorted unlocked drinks");
    s = valid;
    s.seats[0].unlocked_card_ids.push_back(9999u);
    expect_invalid(s, "unknown unlocked card");
    s = valid;
    s.seats[0].card_ranks[0].rank = 0;
    expect_invalid(s, "card rank 0");
    s = valid;
    s.seats[0].coins = -1;
    expect_invalid(s, "negative coins");
    s = valid;
    s.seats[0].base_hand_limit = -1;
    expect_invalid(s, "negative base_hand_limit");
    s = valid;
    s.board[0].base_alcohol = -100;
    expect_invalid(s, "glass alcohol below -99");
    s = valid;
    s.board[1].final_alcohol = 100;
    expect_invalid(s, "glass alcohol above 99");
    s = valid;
    s.board[0].multiplier = -1;
    expect_invalid(s, "negative glass multiplier");
    s = valid;
    s.board[0].opened_by_mask = 4;
    expect_invalid(s, "glass mask out of range");
    s = valid;
    s.board[0].slot = 1;
    expect_invalid(s, "glass slot mismatch");
    s = valid;
    s.glass_commit_seat0 = 3;
    expect_invalid(s, "glass commit out of range");
    s = valid;
    s.coin_gain_mult = -1;
    expect_invalid(s, "negative coin multiplier");
    s = valid;
    s.trick_tax_cost = -1;
    expect_invalid(s, "negative trick tax");
    s = valid;
    s.seats[0].seat = SeatId::Client;
    expect_invalid(s, "seat index mismatch");
    s = valid;
    s.outcome = static_cast<MatchOutcome>(9);
    expect_invalid(s, "invalid outcome enum");
    s = valid;
    s.seats[0].drinker.alcohol_state = static_cast<AlcoholState>(9);
    expect_invalid(s, "invalid alcohol state enum");
}

inline void check_capabilities() {
    const SeatCapability host_b = make_seat_capability(SeatId::Host, PvpMode::ModeB_ClientFam);
    PGMP_ASSERT(host_b.has_player_kit);
    PGMP_ASSERT(host_b.can_play_cards);
    PGMP_ASSERT(host_b.can_reroll_dish);
    PGMP_ASSERT(host_b.can_accept_or_change_rule);
    PGMP_ASSERT(host_b.can_cast_paid_fam_rule);
    PGMP_ASSERT(host_b.can_pick_glass);
    const SeatCapability client_b =
        make_seat_capability(SeatId::Client, PvpMode::ModeB_ClientFam);
    PGMP_ASSERT(!client_b.has_player_kit);
    PGMP_ASSERT(!client_b.can_play_cards);
    PGMP_ASSERT(!client_b.can_reroll_dish);
    PGMP_ASSERT(!client_b.can_accept_or_change_rule);
    PGMP_ASSERT(client_b.can_cast_paid_fam_rule);
    PGMP_ASSERT(client_b.can_pick_glass);
    for (SeatId seat : {SeatId::Host, SeatId::Client}) {
        const SeatCapability cap_a = make_seat_capability(seat, PvpMode::ModeA_Symmetric);
        PGMP_ASSERT(cap_a.has_player_kit);
        PGMP_ASSERT(cap_a.can_play_cards);
        PGMP_ASSERT(cap_a.can_reroll_dish);
        PGMP_ASSERT(cap_a.can_accept_or_change_rule);
        PGMP_ASSERT(cap_a.can_cast_paid_fam_rule);
        PGMP_ASSERT(cap_a.can_pick_glass);
    }
    PGMP_ASSERT_EQ(other_seat(SeatId::Host), SeatId::Client);
    PGMP_ASSERT_EQ(other_seat(SeatId::Client), SeatId::Host);
    PGMP_ASSERT_EQ(classify_alcohol_state(0, 10), AlcoholState::Small);
    PGMP_ASSERT_EQ(classify_alcohol_state(2, 10), AlcoholState::Small);
    PGMP_ASSERT_EQ(classify_alcohol_state(3, 10), AlcoholState::Middle);
    PGMP_ASSERT_EQ(classify_alcohol_state(6, 10), AlcoholState::Middle);
    PGMP_ASSERT_EQ(classify_alcohol_state(7, 10), AlcoholState::Large);
    PGMP_ASSERT(!is_strong_drink_delta(4));
    PGMP_ASSERT(is_strong_drink_delta(5));
}

} // namespace duel_test
