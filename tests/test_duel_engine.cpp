#include "test_support.hpp"

#include "../src/pvp/duel_engine.hpp"
#include "../src/pvp/duel_hash.hpp"
#include "../src/pvp/duel_rules.hpp"
#include "../src/pvp/duel_state.hpp"

#include <cstdio>
#include <vector>

namespace {

using namespace pgmp::pvp;

DuelState make_ready_state(int32_t alc_max, int32_t coins) {
    DuelState s;
    s.match_id = "test_match";
    s.epoch = 1;
    for (size_t i = 0; i < 2; ++i) {
        s.seats[i].name = (i == 0) ? "Host" : "Client";
        s.seats[i].drinker.alcohol_max = alc_max;
        s.seats[i].coins = coins;
        s.seats[i].base_hand_limit = 3;
        s.seats[i].initial_hand_count = 1;
        s.seats[i].unlocked_drink_ids = {10u, 20u};
        s.seats[i].unlocked_card_ids = {1u, 2u, 3u};
    }
    return s;
}

DuelIntent make_intent(const DuelState& s, SeatId seat, DuelIntentKind kind, int32_t a0 = 0) {
    DuelIntent i{};
    i.seat = seat;
    i.expected_revision = s.revision;
    i.decision_id = s.pending_decision.decision_id;
    i.kind = kind;
    i.arg0 = a0;
    return i;
}

void test_mode_a_full_round_and_secret_pick() {
    DefaultEffectExecutor exec;
    DuelEngine eng(&exec);
    DuelState s = make_ready_state(50, 100);
    std::vector<DuelEvent> ev;
    PGMP_ASSERT(eng.start_match(s, 0xCAFEBABEULL, PvpMode::ModeA_Symmetric, ev));
    PGMP_ASSERT_EQ(s.phase, DuelPhase::DishDecision);
    PGMP_ASSERT_EQ(s.round_number, 1u);
    PGMP_ASSERT_EQ(s.seats[0].hand.size(), 1u);
    PGMP_ASSERT_EQ(s.seats[1].hand.size(), 1u);

    const SeatId first = s.first_seat;
    const SeatId second = other_seat(first);

    // Rejected intent (wrong seat) must NOT alter hash or RNG cursors.
    const uint64_t hash_before = compute_duel_hash(s);
    const uint64_t dish_cur_before = s.rng.cursor(RngStreamId::Dish);
    auto bad = eng.submit_intent(s, make_intent(s, second, DuelIntentKind::AcceptDish));
    PGMP_ASSERT(!bad.accepted);
    PGMP_ASSERT_EQ(compute_duel_hash(s), hash_before);
    PGMP_ASSERT_EQ(s.rng.cursor(RngStreamId::Dish), dish_cur_before);

    // First reroll free, second reroll costs 20.
    const int32_t coins_start = s.seats[static_cast<size_t>(first)].coins;
    auto r1 = eng.submit_intent(s, make_intent(s, first, DuelIntentKind::RerollDish));
    PGMP_ASSERT(r1.accepted);
    PGMP_ASSERT_EQ(s.seats[static_cast<size_t>(first)].coins, coins_start);
    auto r2 = eng.submit_intent(s, make_intent(s, first, DuelIntentKind::RerollDish));
    PGMP_ASSERT(r2.accepted);
    PGMP_ASSERT_EQ(s.seats[static_cast<size_t>(first)].coins, coins_start - 20);

    // Accept dish -> CardPhaseFirst -> CardPhaseSecond -> GlassCommitFirst.
    PGMP_ASSERT(eng.submit_intent(s, make_intent(s, first, DuelIntentKind::AcceptDish)).accepted);
    PGMP_ASSERT_EQ(s.phase, DuelPhase::CardPhaseFirst);
    PGMP_ASSERT(eng.submit_intent(s, make_intent(s, first, DuelIntentKind::PassCardPhase)).accepted);
    PGMP_ASSERT_EQ(s.phase, DuelPhase::CardPhaseSecond);
    PGMP_ASSERT(eng.submit_intent(s, make_intent(s, second, DuelIntentKind::PassCardPhase)).accepted);
    PGMP_ASSERT_EQ(s.phase, DuelPhase::GlassCommitFirst);

    // First commits slot 0 -> hidden until second commits!
    PGMP_ASSERT(eng.submit_intent(s, make_intent(s, first, DuelIntentKind::CommitGlassPick, 0)).accepted);
    PGMP_ASSERT_EQ(s.phase, DuelPhase::GlassCommitSecond);
    PGMP_ASSERT_EQ(s.board[0].selected_by_mask, 0u);

    // Second cannot claim slot 0.
    PGMP_ASSERT(!eng.submit_intent(s, make_intent(s, second, DuelIntentKind::CommitGlassPick, 0)).accepted);

    // Second commits slot 1 -> reveal, drink, round 2 begins, third glass cleared.
    PGMP_ASSERT(eng.submit_intent(s, make_intent(s, second, DuelIntentKind::CommitGlassPick, 1)).accepted);
    PGMP_ASSERT_EQ(s.outcome, MatchOutcome::Ongoing);
    PGMP_ASSERT_EQ(s.round_number, 2u);
    PGMP_ASSERT_EQ(s.phase, DuelPhase::DishDecision);
    PGMP_ASSERT_EQ(s.board[2].drink_id, 0u);
    PGMP_ASSERT_EQ(s.seats[0].glasses_drunk_this_match, 1u);
    PGMP_ASSERT_EQ(s.seats[1].glasses_drunk_this_match, 1u);
}

void test_bust_draw_and_last_call_reset() {
    DefaultEffectExecutor exec;
    DuelEngine eng(&exec);
    DuelState s = make_ready_state(1, 100); // Both bust on any >=1 drink -> Draw (no LP).
    std::vector<DuelEvent> ev;
    PGMP_ASSERT(eng.start_match(s, 42ULL, PvpMode::ModeA_Symmetric, ev));
    const SeatId first = s.first_seat;
    const SeatId second = other_seat(first);
    PGMP_ASSERT(eng.submit_intent(s, make_intent(s, first, DuelIntentKind::AcceptDish)).accepted);
    PGMP_ASSERT(eng.submit_intent(s, make_intent(s, first, DuelIntentKind::PassCardPhase)).accepted);
    PGMP_ASSERT(eng.submit_intent(s, make_intent(s, second, DuelIntentKind::PassCardPhase)).accepted);
    PGMP_ASSERT(eng.submit_intent(s, make_intent(s, first, DuelIntentKind::CommitGlassPick, 0)).accepted);
    PGMP_ASSERT(eng.submit_intent(s, make_intent(s, second, DuelIntentKind::CommitGlassPick, 1)).accepted);
    PGMP_ASSERT_EQ(s.phase, DuelPhase::MatchEnd);
    PGMP_ASSERT_EQ(s.outcome, MatchOutcome::Draw);

    // Last Call (rule 12): non-overkill bust resets to alcohol_max - 6.
    DuelState lc = make_ready_state(10, 100);
    PGMP_ASSERT(eng.start_match(lc, 77ULL, PvpMode::ModeA_Symmetric, ev));
    lc.active_rules = {12u};
    lc.seats[0].drinker.alcohol_current = 9;
    lc.seats[1].drinker.alcohol_current = 0;
    const SeatId f2 = lc.first_seat;
    const SeatId s2 = other_seat(f2);
    PGMP_ASSERT(eng.submit_intent(lc, make_intent(lc, f2, DuelIntentKind::AcceptDish)).accepted);
    // Force slot 0 to Hellmouth (+1) -> Host hits 10 (max, not overkill +10) -> resets to 4.
    lc.board[0].drink_id = 10u;
    lc.board[0].base_alcohol = 1;
    lc.board[0].final_alcohol = 1;
    lc.board[1].drink_id = 10u;
    lc.board[1].base_alcohol = 1;
    lc.board[1].final_alcohol = 1;
    PGMP_ASSERT(eng.submit_intent(lc, make_intent(lc, f2, DuelIntentKind::PassCardPhase)).accepted);
    PGMP_ASSERT(eng.submit_intent(lc, make_intent(lc, s2, DuelIntentKind::PassCardPhase)).accepted);
    const int32_t host_slot = (f2 == SeatId::Host) ? 0 : 1;
    const int32_t client_slot = 1 - host_slot;
    PGMP_ASSERT(eng.submit_intent(lc, make_intent(lc, f2, DuelIntentKind::CommitGlassPick, f2 == SeatId::Host ? host_slot : client_slot)).accepted);
    PGMP_ASSERT(eng.submit_intent(lc, make_intent(lc, s2, DuelIntentKind::CommitGlassPick, s2 == SeatId::Host ? host_slot : client_slot)).accepted);
    PGMP_ASSERT_EQ(lc.outcome, MatchOutcome::Ongoing);
    PGMP_ASSERT(!lc.seats[0].drinker.busted);
    PGMP_ASSERT_EQ(lc.seats[0].drinker.alcohol_current, 4);
}

void test_three_cup_proposal_next_round_and_replay_determinism() {
    DefaultEffectExecutor exec;
    auto run_script = [&](DuelState& s) {
        DuelEngine eng(&exec);
        std::vector<DuelEvent> ev;
        PGMP_ASSERT(eng.start_match(s, 0x12345678ULL, PvpMode::ModeA_Symmetric, ev));
        s.seats[0].cup_counter = 2u;
        s.seats[1].cup_counter = 2u;
        const SeatId f = s.first_seat;
        const SeatId o = other_seat(f);
        PGMP_ASSERT(eng.submit_intent(s, make_intent(s, f, DuelIntentKind::AcceptDish)).accepted);
        PGMP_ASSERT(eng.submit_intent(s, make_intent(s, f, DuelIntentKind::PassCardPhase)).accepted);
        PGMP_ASSERT(eng.submit_intent(s, make_intent(s, o, DuelIntentKind::PassCardPhase)).accepted);
        PGMP_ASSERT(eng.submit_intent(s, make_intent(s, f, DuelIntentKind::CommitGlassPick, 0)).accepted);
        PGMP_ASSERT(eng.submit_intent(s, make_intent(s, o, DuelIntentKind::CommitGlassPick, 1)).accepted);
        // Both reached 3 -> sequential RuleProposal in initiative order!
        PGMP_ASSERT_EQ(s.phase, DuelPhase::RuleProposal);
        PGMP_ASSERT_EQ(s.active_rule_proposal_seat, f);
        const uint32_t r1_id = s.active_rule_proposal_id;
        PGMP_ASSERT(r1_id != 0u);
        PGMP_ASSERT(s.active_rules.empty()); // not active in current round!
        PGMP_ASSERT(eng.submit_intent(s, make_intent(s, f, DuelIntentKind::AcceptRuleProposal)).accepted);
        PGMP_ASSERT_EQ(s.phase, DuelPhase::RuleProposal);
        PGMP_ASSERT_EQ(s.active_rule_proposal_seat, o);
        const uint32_t r2_id = s.active_rule_proposal_id;
        PGMP_ASSERT(eng.submit_intent(s, make_intent(s, o, DuelIntentKind::AcceptRuleProposal)).accepted);
        // Round 2 started and promoted pending rules into active_rules!
        PGMP_ASSERT_EQ(s.round_number, 2u);
        PGMP_ASSERT(!s.active_rules.empty());
        PGMP_ASSERT(s.pending_next_round_rules.empty());
        bool found_r1 = false;
        bool found_r2 = false;
        for (uint32_t id : s.active_rules) {
            if (id == r1_id) found_r1 = true;
            if (id == r2_id) found_r2 = true;
        }
        PGMP_ASSERT(found_r1 && found_r2);
        return compute_duel_hash(s);
    };

    DuelState a = make_ready_state(80, 500);
    DuelState b = make_ready_state(80, 500);
    const uint64_t ha = run_script(a);
    const uint64_t hb = run_script(b);
    PGMP_ASSERT_EQ(ha, hb);
}

void test_mode_b_dish_owner_and_paid_fam_rule_nonrefundable() {
    DefaultEffectExecutor exec;
    DuelEngine eng(&exec);
    DuelState s = make_ready_state(80, 500);
    std::vector<DuelEvent> ev;
    PGMP_ASSERT(eng.start_match(s, 0x999ULL, PvpMode::ModeB_ClientFam, ev));
    PGMP_ASSERT_EQ(s.phase, DuelPhase::DishDecision);
    // In Mode B, ONLY Host owns DishDecision even if Client won coin flip!
    PGMP_ASSERT_EQ(s.pending_decision.seat, SeatId::Host);
    PGMP_ASSERT(!eng.submit_intent(s, make_intent(s, SeatId::Client, DuelIntentKind::RerollDish)).accepted);

    // Client (Fam) pays own coins to cast Fam rule 3 (Water Chaser, cost 50).
    const int32_t client_coins_before = s.seats[1].coins;
    auto cast = eng.submit_intent(s, make_intent(s, SeatId::Client, DuelIntentKind::CastPaidFamRule, 3));
    PGMP_ASSERT(cast.accepted);
    PGMP_ASSERT_EQ(s.seats[1].coins, client_coins_before - 50);

    // Host accepts dish, passes cards, both pick -> RuleProposal goes to Host, Host rerolls it.
    PGMP_ASSERT(eng.submit_intent(s, make_intent(s, SeatId::Host, DuelIntentKind::AcceptDish)).accepted);
    PGMP_ASSERT(eng.submit_intent(s, make_intent(s, SeatId::Host, DuelIntentKind::PassCardPhase)).accepted);
    const SeatId f = s.first_seat;
    const SeatId o = other_seat(f);
    PGMP_ASSERT(eng.submit_intent(s, make_intent(s, f, DuelIntentKind::CommitGlassPick, 0)).accepted);
    PGMP_ASSERT(eng.submit_intent(s, make_intent(s, o, DuelIntentKind::CommitGlassPick, 1)).accepted);
    PGMP_ASSERT_EQ(s.phase, DuelPhase::RuleProposal);
    PGMP_ASSERT_EQ(s.active_rule_proposal_seat, SeatId::Host);
    PGMP_ASSERT_EQ(s.active_rule_proposal_id, 3u);

    // Host pays to reroll -> Client's 50 coins are NOT refunded!
    const int32_t host_coins_before_reroll = s.seats[0].coins;
    PGMP_ASSERT(eng.submit_intent(s, make_intent(s, SeatId::Host, DuelIntentKind::RerollRuleProposal)).accepted);
    PGMP_ASSERT(s.active_rule_proposal_id != 3u);
    PGMP_ASSERT_EQ(s.seats[0].coins, host_coins_before_reroll - 50);
    PGMP_ASSERT_EQ(s.seats[1].coins, client_coins_before - 50);

    // Null-executor fallback smoke test + paused rejection.
    DuelEngine null_eng(nullptr);
    DuelState ns = make_ready_state(50, 100);
    PGMP_ASSERT(null_eng.start_match(ns, 1ULL, PvpMode::ModeA_Symmetric, ev));
    ns.paused = true;
    PGMP_ASSERT(!null_eng.submit_intent(ns, make_intent(ns, ns.first_seat, DuelIntentKind::AcceptDish)).accepted);
}

} // namespace

void run_duel_engine_tests() {
    test_mode_a_full_round_and_secret_pick();
    test_bust_draw_and_last_call_reset();
    test_three_cup_proposal_next_round_and_replay_determinism();
    test_mode_b_dish_owner_and_paid_fam_rule_nonrefundable();
    std::printf("duel_engine: PASS\n");
}
