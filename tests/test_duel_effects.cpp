#include "test_support.hpp"

#include "../src/pvp/duel_cards.hpp"
#include "../src/pvp/duel_catalog.hpp"
#include "../src/pvp/duel_rules.hpp"
#include "../src/pvp/duel_state.hpp"
#include "../src/pvp/duel_types.hpp"
#include "../src/pvp/effect_ops.hpp"

#include <cstdio>
#include <cstdint>
#include <exception>
#include <limits>
#include <string>
#include <vector>

using namespace pgmp::pvp;

namespace {

CardInstance make_card(uint32_t instance_id,
                       uint32_t card_id,
                       uint8_t rank,
                       bool sealed = false,
                       uint8_t remaining_turns = 0) {
    CardInstance card;
    card.instance_id = instance_id;
    card.card_id = card_id;
    card.rank = rank;
    card.sealed = sealed;
    card.face_down = false;
    card.remaining_turns = remaining_turns;
    return card;
}

DuelState make_test_state(PvpMode mode = PvpMode::ModeA_Symmetric, uint64_t seed = 4242u) {
    DuelState s;
    s.match_id = "effects-test";
    s.mode = mode;
    s.phase = DuelPhase::CardPhaseFirst;
    s.round_number = 1;
    s.rng.reseed(seed);
    for (size_t i = 0; i < 2; ++i) {
        SeatState& seat = s.seats[i];
        seat.seat = static_cast<SeatId>(i);
        seat.name = i == 0 ? "Host" : "Client";
        seat.cap = make_seat_capability(seat.seat, mode);
        seat.drinker.alcohol_current = 20;
        seat.drinker.alcohol_previous = 15;
        seat.drinker.alcohol_max = 40;
        seat.drinker.total_tp = 0;
        seat.drinker.total_alcohol_consumed = 0;
        seat.drinker.busted = false;
        seat.drinker.overkill = false;
        seat.drinker.alcohol_state = classify_alcohol_state(20, 40);
        seat.drinker.last_drink_strong = false;
        seat.coins = 500;
        seat.base_hand_limit = 5;
        seat.initial_hand_count = 3;
        seat.unlocked_drink_ids = {10u, 20u, 30u, 40u};
        seat.unlocked_card_ids = {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u};
        seat.hand.clear();
        seat.discard_card_ids.clear();
        seat.played_cards_this_round.clear();
        seat.active_status_offset = 0;
        seat.glasses_drunk_this_match = 0;
        seat.locked_card_id_this_turn = 0;
    }
    s.board[0] = GlassState{0, 20u, 5, 5, 1, 0u, 0u, false, 0u};
    s.board[1] = GlassState{1, 10u, 1, 1, 1, 0u, 0u, false, 0u};
    s.board[2] = GlassState{2, 30u, -3, -3, 1, 0u, 0u, false, 0u};
    s.dish_drink_ids = {20u, 10u, 30u};
    return s;
}

CardPlayRequest make_request(SeatId actor,
                             uint32_t instance_id,
                             int8_t target_glass = -1,
                             uint8_t coin_choice = 0) {
    CardPlayRequest req;
    req.actor = actor;
    req.instance_id = instance_id;
    req.target_glass = target_glass;
    req.coin_choice = coin_choice;
    return req;
}

uint64_t seed_for_decision_roll(bool low, int threshold) {
    for (uint64_t seed = 1; seed < 100000u; ++seed) {
        DuelRng rng(seed);
        const int64_t roll = rng.uniform_int(RngStreamId::DecisionRoll, 0, 99);
        if ((roll < threshold) == low) {
            return seed;
        }
    }
    PGMP_ASSERT(false);
    return 1u;
}

void expect_valid(const DuelState& state, const char* label) {
    std::string err;
    if (!validate_invariants(state, &err)) {
        throw pgmp_test::AssertionFailure(std::string(label) + ": " + err);
    }
}

void check_required_alcohol_and_brain_fog() {
    DefaultEffectExecutor executor;
    DuelState s = make_test_state();
    const CardInstance check_r2 = make_card(1u, 1u, 2u);
    const CardInstance kiss_r1 = make_card(2u, 9u, 1u);
    const CardInstance kiss_r4 = make_card(3u, 9u, 4u);
    PGMP_ASSERT_EQ(executor.effective_card_required_alcohol(s, SeatId::Host, check_r2), 13);
    PGMP_ASSERT_EQ(executor.effective_card_required_alcohol(s, SeatId::Host, kiss_r1), 36);
    PGMP_ASSERT_EQ(executor.effective_card_required_alcohol(s, SeatId::Host, kiss_r4), 39);

    s.active_rules = {8u};
    PGMP_ASSERT_EQ(executor.effective_card_required_alcohol(s, SeatId::Host, check_r2), 33);
    const RuleEvaluationSummary fog_summary = executor.evaluate_active_rules(s);
    PGMP_ASSERT_EQ(fog_summary.brain_fog_req_bonus, 20);
    std::vector<DuelEvent> events;
    executor.on_round_rules_activated(s, events);
    PGMP_ASSERT_EQ(s.brain_fog_req_bonus, 20);
    executor.on_round_rules_activated(s, events);
    PGMP_ASSERT_EQ(s.brain_fog_req_bonus, 20);
    PGMP_ASSERT_EQ(executor.effective_card_required_alcohol(s, SeatId::Host, check_r2), 33);

    // Brain fog denies a card whose unmodified requirement would pass.
    s.seats[0].drinker.alcohol_current = 30;
    s.seats[0].hand.push_back(make_card(50u, 1u, 3u));
    const CardPlayRequest req = make_request(SeatId::Host, 50u, 0);
    PGMP_ASSERT_EQ(executor.can_play_card(s, req), TrickDenyReason::RequiredAlcohol);
    // 25 + 20 = 45 > 30. Disabling rule 8 while leaving field 20 still denies.
    s.active_rules.clear();
    PGMP_ASSERT_EQ(executor.can_play_card(s, req), TrickDenyReason::RequiredAlcohol);
    s.brain_fog_req_bonus = 0;
    PGMP_ASSERT_EQ(executor.can_play_card(s, req), TrickDenyReason::None);

    const CardInstance unknown = make_card(60u, 9999u, 1u);
    PGMP_ASSERT_EQ(executor.effective_card_required_alcohol(s, SeatId::Host, unknown),
                   std::numeric_limits<int32_t>::max());
}

void check_deny_reasons_and_helpers() {
    DefaultEffectExecutor executor;
    DuelState s = make_test_state();
    s.seats[0].hand.push_back(make_card(10u, 3u, 1u));
    s.seats[0].hand.push_back(make_card(11u, 101u, 2u));
    s.seats[0].hand.push_back(make_card(12u, 201u, 3u));
    s.seats[0].hand.push_back(make_card(13u, 3u, 1u, true));
    s.seats[0].hand.push_back(make_card(14u, 9999u, 1u));

    PGMP_ASSERT_EQ(executor.can_play_card(s, make_request(SeatId::Host, 777u)),
                   TrickDenyReason::InvalidItem);
    PGMP_ASSERT_EQ(executor.can_play_card(s, make_request(SeatId::Host, 11u)),
                   TrickDenyReason::NotSelectable);
    PGMP_ASSERT_EQ(executor.can_play_card(s, make_request(SeatId::Host, 12u)),
                   TrickDenyReason::NotSelectable);
    PGMP_ASSERT_EQ(executor.can_play_card(s, make_request(SeatId::Host, 13u)),
                   TrickDenyReason::Sealed);
    PGMP_ASSERT_EQ(executor.can_play_card(s, make_request(SeatId::Host, 14u)),
                   TrickDenyReason::InvalidItem);

    // TrickTypeLocked.
    s.seats[0].locked_card_id_this_turn = 2u;
    PGMP_ASSERT_EQ(executor.can_play_card(s, make_request(SeatId::Host, 10u)),
                   TrickDenyReason::TrickTypeLocked);
    s.seats[0].hand.push_back(make_card(15u, 2u, 1u));
    PGMP_ASSERT_EQ(executor.can_play_card(s, make_request(SeatId::Host, 15u)),
                   TrickDenyReason::None);
    s.seats[0].locked_card_id_this_turn = 0u;

    // NoTargetGlass: Check with no target / opened glass / destroyed target.
    s.seats[0].hand.push_back(make_card(16u, 1u, 1u));
    PGMP_ASSERT_EQ(executor.can_play_card(s, make_request(SeatId::Host, 16u, -1)),
                   TrickDenyReason::NoTargetGlass);
    s.board[0].opened_by_mask = 1u;
    PGMP_ASSERT_EQ(executor.can_play_card(s, make_request(SeatId::Host, 16u, 0)),
                   TrickDenyReason::NoTargetGlass);
    s.board[0].destroyed = true;
    s.seats[0].hand.push_back(make_card(17u, 4u, 1u));
    PGMP_ASSERT_EQ(executor.can_play_card(s, make_request(SeatId::Host, 17u, 0)),
                   TrickDenyReason::NoTargetGlass);
    s.board[0].destroyed = false;
    s.board[0].opened_by_mask = 0u;

    // RequiredAlcohol.
    s.seats[0].drinker.alcohol_current = 5;
    PGMP_ASSERT_EQ(executor.can_play_card(s, make_request(SeatId::Host, 17u, 0)),
                   TrickDenyReason::RequiredAlcohol);

    // CoinShortage via rule 15 and cached state field.
    s.seats[0].drinker.alcohol_current = 20;
    s.seats[0].coins = 10;
    s.active_rules = {15u};
    PGMP_ASSERT_EQ(executor.can_play_card(s, make_request(SeatId::Host, 15u)),
                   TrickDenyReason::CoinShortage);
    s.seats[0].coins = 25;
    std::vector<DuelEvent> events;
    const CardPlayResult paid =
        executor.execute_card(s, make_request(SeatId::Host, 15u), events);
    PGMP_ASSERT(paid.accepted);
    PGMP_ASSERT_EQ(s.seats[0].coins, 5);
    PGMP_ASSERT_EQ(events.size(), static_cast<size_t>(1));
}

void check_all_cards() {
    DefaultEffectExecutor executor;

    // Card 1 Check: opens target, rank 1 does not roll; rank 2/4 roll second.
    {
        DuelState s = make_test_state();
        s.seats[0].hand.push_back(make_card(1u, 1u, 1u));
        std::vector<DuelEvent> events;
        const CardPlayResult r =
            executor.execute_card(s, make_request(SeatId::Host, 1u, 0), events);
        PGMP_ASSERT(r.accepted);
        PGMP_ASSERT_EQ(s.board[0].opened_by_mask, 1u);
        PGMP_ASSERT_EQ(s.rng.cursor(RngStreamId::DecisionRoll), static_cast<uint64_t>(0));
        PGMP_ASSERT_EQ(events.size(), static_cast<size_t>(1));
        expect_valid(s, "check rank1");
    }
    {
        DuelState s = make_test_state(PvpMode::ModeA_Symmetric,
                                      seed_for_decision_roll(true, 30));
        s.seats[0].hand.push_back(make_card(2u, 1u, 2u));
        std::vector<DuelEvent> events;
        const CardPlayResult r =
            executor.execute_card(s, make_request(SeatId::Host, 2u, 0), events);
        PGMP_ASSERT(r.accepted);
        PGMP_ASSERT_EQ(s.board[0].opened_by_mask, 1u);
        int opened = 0;
        for (const GlassState& g : s.board) {
            if (g.opened_by_mask & 1u) {
                ++opened;
            }
        }
        PGMP_ASSERT_EQ(opened, 2);
        PGMP_ASSERT_EQ(s.rng.cursor(RngStreamId::DecisionRoll), static_cast<uint64_t>(1));
        PGMP_ASSERT_EQ(s.rng.cursor(RngStreamId::RandomTarget), static_cast<uint64_t>(1));
    }
    {
        DuelState s = make_test_state(PvpMode::ModeA_Symmetric,
                                      seed_for_decision_roll(false, 30));
        s.seats[0].hand.push_back(make_card(3u, 1u, 2u));
        std::vector<DuelEvent> events;
        executor.execute_card(s, make_request(SeatId::Host, 3u, 0), events);
        int opened = 0;
        for (const GlassState& g : s.board) {
            if (g.opened_by_mask & 1u) {
                ++opened;
            }
        }
        PGMP_ASSERT_EQ(opened, 1);
    }
    {
        DuelState s = make_test_state(PvpMode::ModeA_Symmetric,
                                      seed_for_decision_roll(true, 90));
        s.seats[0].drinker.alcohol_current = 60;
        s.seats[0].hand.push_back(make_card(4u, 1u, 4u));
        std::vector<DuelEvent> events;
        executor.execute_card(s, make_request(SeatId::Host, 4u, 2), events);
        int opened = 0;
        for (const GlassState& g : s.board) {
            if (g.opened_by_mask & 1u) {
                ++opened;
            }
        }
        PGMP_ASSERT_EQ(opened, 2);
        PGMP_ASSERT((s.board[2].opened_by_mask & 1u) != 0u);
    }

    // Card 2 DoubleFist: picks and halve roll.
    {
        DuelState s = make_test_state();
        s.seats[0].hand.push_back(make_card(10u, 2u, 1u));
        std::vector<DuelEvent> events;
        const CardPlayResult r =
            executor.execute_card(s, make_request(SeatId::Host, 10u), events);
        PGMP_ASSERT(r.accepted);
        PGMP_ASSERT(r.ends_card_phase);
        PGMP_ASSERT_EQ(r.actor_glass_picks, static_cast<uint8_t>(2));
        PGMP_ASSERT_EQ(executor.compute_drink_adjustments(s, SeatId::Host).halve_two_glass_gain,
                       false);
        PGMP_ASSERT_EQ(s.rng.cursor(RngStreamId::DecisionRoll), static_cast<uint64_t>(0));
    }
    {
        DuelState s = make_test_state(PvpMode::ModeA_Symmetric,
                                      seed_for_decision_roll(true, 50));
        s.seats[0].drinker.alcohol_current = 60;
        s.seats[0].hand.push_back(make_card(11u, 2u, 4u));
        std::vector<DuelEvent> events;
        executor.execute_card(s, make_request(SeatId::Host, 11u), events);
        PGMP_ASSERT(card_exec::has_halve_two_glass_gain(s.seats[0]));
        PGMP_ASSERT(executor.compute_drink_adjustments(s, SeatId::Host).halve_two_glass_gain);
        PGMP_ASSERT(!executor.compute_drink_adjustments(s, SeatId::Client).halve_two_glass_gain);
        expect_valid(s, "double fist success");
    }
    {
        DuelState s = make_test_state(PvpMode::ModeA_Symmetric,
                                      seed_for_decision_roll(false, 50));
        s.seats[0].hand.push_back(make_card(12u, 2u, 2u));
        std::vector<DuelEvent> events;
        executor.execute_card(s, make_request(SeatId::Host, 12u), events);
        PGMP_ASSERT(!card_exec::has_halve_two_glass_gain(s.seats[0]));
        PGMP_ASSERT(!executor.compute_drink_adjustments(s, SeatId::Host).halve_two_glass_gain);
    }
    {
        DuelState s = make_test_state(PvpMode::ModeA_Symmetric,
                                      seed_for_decision_roll(true, 10));
        s.seats[0].hand.push_back(make_card(13u, 2u, 2u));
        std::vector<DuelEvent> events;
        executor.execute_card(s, make_request(SeatId::Host, 13u), events);
        PGMP_ASSERT(card_exec::has_halve_two_glass_gain(s.seats[0]));
    }
    {
        DuelState s = make_test_state(PvpMode::ModeA_Symmetric,
                                      seed_for_decision_roll(false, 10));
        s.seats[0].hand.push_back(make_card(14u, 2u, 2u));
        std::vector<DuelEvent> events;
        executor.execute_card(s, make_request(SeatId::Host, 14u), events);
        PGMP_ASSERT(!card_exec::has_halve_two_glass_gain(s.seats[0]));
    }

    // Card 3 CoolOff: current and max scaling per rank + clamps.
    {
        const int cur_expected[4] = {32, 32, 32, 30};
        const int max_expected[4] = {37, 38, 39, 39};
        for (uint8_t rank = 1; rank <= 4; ++rank) {
            DuelState s = make_test_state();
            s.seats[0].drinker.alcohol_current = 40;
            s.seats[0].hand.push_back(make_card(20u, 3u, rank));
            std::vector<DuelEvent> events;
            const CardPlayResult r =
                executor.execute_card(s, make_request(SeatId::Host, 20u), events);
            PGMP_ASSERT(r.accepted);
            PGMP_ASSERT_EQ(s.seats[0].drinker.alcohol_current, cur_expected[rank - 1u]);
            PGMP_ASSERT_EQ(s.seats[0].drinker.alcohol_max, max_expected[rank - 1u]);
            expect_valid(s, "cool off");
        }
        DuelState low = make_test_state();
        low.seats[0].drinker.alcohol_current = 3;
        low.seats[0].drinker.alcohol_max = 2;
        low.seats[0].hand.push_back(make_card(21u, 3u, 1u));
        std::vector<DuelEvent> events;
        executor.execute_card(low, make_request(SeatId::Host, 21u), events);
        PGMP_ASSERT_EQ(low.seats[0].drinker.alcohol_current, 0);
        PGMP_ASSERT_EQ(low.seats[0].drinker.alcohol_max, 1);
    }

    // Card 4 DemonsBlessing: multiplier 2/3/4/5, blessed count, Water ignore.
    {
        const int expected_mult[4] = {2, 3, 4, 5};
        for (uint8_t rank = 1; rank <= 4; ++rank) {
            DuelState s = make_test_state();
            s.seats[0].drinker.alcohol_current = 60;
            s.seats[0].hand.push_back(make_card(30u, 4u, rank));
            std::vector<DuelEvent> events;
            const CardPlayResult r =
                executor.execute_card(s, make_request(SeatId::Host, 30u, 0), events);
            PGMP_ASSERT(r.accepted);
            PGMP_ASSERT_EQ(s.board[0].multiplier, expected_mult[rank - 1u]);
            PGMP_ASSERT_EQ(s.board[0].final_alcohol, 5 * expected_mult[rank - 1u]);
            PGMP_ASSERT_EQ(s.board[0].blessed_count, static_cast<uint32_t>(1));
            expect_valid(s, "demons blessing");
        }
        DuelState water = make_test_state();
        water.seats[0].drinker.alcohol_current = 60;
        water.seats[0].hand.push_back(make_card(31u, 4u, 4u));
        std::vector<DuelEvent> events;
        executor.execute_card(water, make_request(SeatId::Host, 31u, 2), events);
        PGMP_ASSERT_EQ(water.board[2].multiplier, 5);
        PGMP_ASSERT_EQ(water.board[2].final_alcohol, -3);
        water.glass_alcohol_mult = 3;
        water.seats[0].hand.push_back(make_card(32u, 4u, 1u));
        executor.execute_card(water, make_request(SeatId::Host, 32u, 0), events);
        PGMP_ASSERT_EQ(water.board[0].multiplier, 2);
        PGMP_ASSERT_EQ(water.board[0].final_alcohol, 5 * 2 * 3);
    }

    // Card 5 BellOfConfusion: fail rolls and success effect.
    {
        for (uint8_t rank = 1; rank <= 3; ++rank) {
            const int fail_chance = rank == 1u ? 50 : (rank == 2u ? 30 : 10);
            DuelState fail_state = make_test_state(
                PvpMode::ModeA_Symmetric, seed_for_decision_roll(true, fail_chance));
            fail_state.seats[0].drinker.alcohol_current = 50;
            fail_state.seats[0].hand.push_back(make_card(40u, 5u, rank));
            std::vector<DuelEvent> events;
            const CardPlayResult rf = executor.execute_card(
                fail_state, make_request(SeatId::Host, 40u), events);
            PGMP_ASSERT(rf.accepted);
            PGMP_ASSERT(rf.ends_card_phase);
            PGMP_ASSERT_EQ(rf.opponent_glass_picks, static_cast<uint8_t>(1));

            DuelState pass_state = make_test_state(
                PvpMode::ModeA_Symmetric, seed_for_decision_roll(false, fail_chance));
            pass_state.seats[0].drinker.alcohol_current = 50;
            pass_state.seats[0].hand.push_back(make_card(41u, 5u, rank));
            const CardPlayResult rp = executor.execute_card(
                pass_state, make_request(SeatId::Host, 41u), events);
            PGMP_ASSERT(rp.accepted);
            PGMP_ASSERT_EQ(rp.opponent_glass_picks, static_cast<uint8_t>(2));
        }
        DuelState auto_state = make_test_state();
        auto_state.seats[0].drinker.alcohol_current = 50;
        auto_state.seats[0].hand.push_back(make_card(42u, 5u, 4u));
        std::vector<DuelEvent> events;
        const CardPlayResult ra = executor.execute_card(
            auto_state, make_request(SeatId::Host, 42u), events);
        PGMP_ASSERT(ra.accepted);
        PGMP_ASSERT_EQ(ra.opponent_glass_picks, static_cast<uint8_t>(2));
        PGMP_ASSERT_EQ(auto_state.rng.cursor(RngStreamId::DecisionRoll),
                       static_cast<uint64_t>(0));
    }

    // Card 6 Breakthrough: destroy, skip pick, Check grants and cap.
    {
        DuelState s = make_test_state();
        s.seats[0].hand.push_back(make_card(50u, 6u, 1u));
        std::vector<DuelEvent> events;
        const CardPlayResult r =
            executor.execute_card(s, make_request(SeatId::Host, 50u, 0), events);
        PGMP_ASSERT(r.accepted);
        PGMP_ASSERT(r.ends_card_phase);
        PGMP_ASSERT(r.skips_actor_glass_pick);
        PGMP_ASSERT(s.board[0].destroyed);
        PGMP_ASSERT_EQ(s.seats[0].hand.size(), static_cast<size_t>(0));
    }
    {
        DuelState pass = make_test_state(PvpMode::ModeA_Symmetric,
                                         seed_for_decision_roll(true, 50));
        pass.seats[0].drinker.alcohol_current = 60;
        pass.seats[0].hand.push_back(make_card(51u, 6u, 2u));
        std::vector<DuelEvent> events;
        executor.execute_card(pass, make_request(SeatId::Host, 51u, 1), events);
        PGMP_ASSERT_EQ(pass.seats[0].hand.size(), static_cast<size_t>(1));
        PGMP_ASSERT_EQ(pass.seats[0].hand[0].card_id, 1u);

        DuelState fail = make_test_state(PvpMode::ModeA_Symmetric,
                                         seed_for_decision_roll(false, 50));
        fail.seats[0].drinker.alcohol_current = 60;
        fail.seats[0].hand.push_back(make_card(52u, 6u, 2u));
        executor.execute_card(fail, make_request(SeatId::Host, 52u, 1), events);
        PGMP_ASSERT_EQ(fail.seats[0].hand.size(), static_cast<size_t>(0));

        DuelState r3 = make_test_state();
        r3.seats[0].drinker.alcohol_current = 60;
        r3.seats[0].hand.push_back(make_card(53u, 6u, 3u));
        executor.execute_card(r3, make_request(SeatId::Host, 53u, 1), events);
        PGMP_ASSERT_EQ(r3.seats[0].hand.size(), static_cast<size_t>(1));

        DuelState r4 = make_test_state();
        r4.seats[0].drinker.alcohol_current = 60;
        r4.seats[0].hand.push_back(make_card(54u, 6u, 4u));
        executor.execute_card(r4, make_request(SeatId::Host, 54u, 1), events);
        PGMP_ASSERT_EQ(r4.seats[0].hand.size(), static_cast<size_t>(2));
        PGMP_ASSERT_EQ(r4.seats[0].hand[0].card_id, 1u);
        PGMP_ASSERT_EQ(r4.seats[0].hand[1].card_id, 1u);

        DuelState capped = make_test_state();
        capped.seats[0].drinker.alcohol_current = 60;
        capped.seats[0].base_hand_limit = 1;
        capped.seats[0].hand.push_back(make_card(55u, 3u, 1u));
        capped.seats[0].hand.push_back(make_card(56u, 6u, 4u));
        executor.execute_card(capped, make_request(SeatId::Host, 56u, 1), events);
        PGMP_ASSERT_EQ(capped.seats[0].hand.size(), static_cast<size_t>(1));
        PGMP_ASSERT_EQ(capped.seats[0].hand[0].card_id, 3u);
    }

    // Card 7 Doping: DemonLiver status cards at played rank, duration 2.
    {
        DuelState s = make_test_state();
        s.seats[0].drinker.alcohol_current = 60;
        s.seats[0].glasses_drunk_this_match = 3u;
        s.seats[0].hand.push_back(make_card(60u, 7u, 3u));
        std::vector<DuelEvent> events;
        const CardPlayResult r =
            executor.execute_card(s, make_request(SeatId::Host, 60u), events);
        PGMP_ASSERT(r.accepted);
        PGMP_ASSERT_EQ(s.seats[0].hand.size(), static_cast<size_t>(3));
        for (const CardInstance& card : s.seats[0].hand) {
            PGMP_ASSERT_EQ(card.card_id, 101u);
            PGMP_ASSERT_EQ(card.rank, static_cast<uint8_t>(3));
            PGMP_ASSERT_EQ(card.remaining_turns, static_cast<uint8_t>(2));
        }
        s.seats[0].glasses_drunk_this_match = 0u;
        s.seats[0].hand.clear();
        s.seats[0].hand.push_back(make_card(61u, 7u, 1u));
        executor.execute_card(s, make_request(SeatId::Host, 61u), events);
        PGMP_ASSERT_EQ(s.seats[0].hand.size(), static_cast<size_t>(1));
        PGMP_ASSERT_EQ(s.seats[0].hand[0].rank, static_cast<uint8_t>(1));
        PGMP_ASSERT_EQ(executor.compute_drink_adjustments(s, SeatId::Host).extra_alcohol_delta,
                       -1);
        PGMP_ASSERT_EQ(s.seats[0].active_status_offset, -1);

        // Passively both status cards adjust per cup.
        s.seats[0].hand.push_back(make_card(62u, 201u, 2u));
        effect_ops::recompute_active_status_offset(s.seats[0]);
        PGMP_ASSERT_EQ(executor.compute_drink_adjustments(s, SeatId::Host).extra_alcohol_delta,
                       1);
        PGMP_ASSERT_EQ(s.seats[0].active_status_offset, 1);
    }

    // Card 8 HeavenOrHell: Water or Hellspiritus transform.
    {
        DuelState s = make_test_state();
        s.seats[0].hand.push_back(make_card(70u, 8u, 1u));
        s.seats[0].hand.push_back(make_card(71u, 8u, 1u));
        std::vector<DuelEvent> events;
        const CardPlayResult water = executor.execute_card(
            s, make_request(SeatId::Host, 70u, 0, 0), events);
        PGMP_ASSERT(water.accepted);
        PGMP_ASSERT_EQ(s.board[0].drink_id, 30u);
        PGMP_ASSERT_EQ(s.board[0].base_alcohol, -3);
        PGMP_ASSERT_EQ(s.board[0].final_alcohol, -3);
        const CardPlayResult hell = executor.execute_card(
            s, make_request(SeatId::Host, 71u, 1, 1), events);
        PGMP_ASSERT(hell.accepted);
        PGMP_ASSERT_EQ(s.board[1].drink_id, 40u);
        PGMP_ASSERT_EQ(s.board[1].base_alcohol, 9);
        PGMP_ASSERT_EQ(s.board[1].final_alcohol, 9);
        expect_valid(s, "heaven or hell");
    }

    // Card 9 PukeyKiss: hand trimming and required alcohol.
    {
        const int keep_counts[4] = {0, 1, 2, 3};
        for (uint8_t rank = 1; rank <= 4; ++rank) {
            DuelState s = make_test_state();
            s.seats[0].drinker.alcohol_current = 40;
            for (uint32_t i = 0; i < 4; ++i) {
                s.seats[0].hand.push_back(make_card(80u + i, 1u, 1u));
            }
            s.seats[0].hand.push_back(make_card(90u, 3u, 1u));
            s.seats[0].hand.push_back(make_card(95u, 9u, rank));
            std::vector<DuelEvent> events;
            const CardPlayResult r =
                executor.execute_card(s, make_request(SeatId::Host, 95u), events);
            PGMP_ASSERT(r.accepted);
            PGMP_ASSERT(r.ends_card_phase);
            PGMP_ASSERT(r.transfer_turn_alcohol_to_opponent);
            PGMP_ASSERT_EQ(static_cast<int>(s.seats[0].hand.size()), keep_counts[rank - 1]);
            for (const CardInstance& card : s.seats[0].hand) {
                PGMP_ASSERT_EQ(card.card_id, 1u);
            }
            expect_valid(s, "pukey kiss");
        }
    }

    // Card 10 ResettingShot: non-status replacement, status kept, bonus Check.
    {
        DuelState s = make_test_state();
        s.seats[0].drinker.alcohol_current = 60;
        s.seats[0].hand.push_back(make_card(100u, 101u, 2u));
        s.seats[0].hand.push_back(make_card(101u, 3u, 1u));
        s.seats[0].hand.push_back(make_card(102u, 2u, 1u));
        s.seats[0].hand.push_back(make_card(103u, 10u, 1u));
        std::vector<DuelEvent> events;
        const CardPlayResult r =
            executor.execute_card(s, make_request(SeatId::Host, 103u), events);
        PGMP_ASSERT(r.accepted);
        PGMP_ASSERT_EQ(s.seats[0].hand.size(), static_cast<size_t>(3));
        bool saw_status = false;
        for (const CardInstance& card : s.seats[0].hand) {
            if (card.card_id == 101u) {
                saw_status = true;
                continue;
            }
            PGMP_ASSERT(card.card_id >= 1u && card.card_id <= 10u);
            PGMP_ASSERT(card.card_id != 101u && card.card_id != 201u);
            const CardDef* def = catalog::find_card(card.card_id);
            PGMP_ASSERT(def != nullptr && !def->is_status);
        }
        PGMP_ASSERT(saw_status);
        PGMP_ASSERT(s.rng.cursor(RngStreamId::CardDraw) > 0u);
        expect_valid(s, "resetting shot");
    }
    {
        DuelState s = make_test_state();
        s.seats[0].drinker.alcohol_current = 60;
        s.seats[0].hand.push_back(make_card(110u, 10u, 4u));
        std::vector<DuelEvent> events;
        const CardPlayResult r =
            executor.execute_card(s, make_request(SeatId::Host, 110u), events);
        PGMP_ASSERT(r.accepted);
        PGMP_ASSERT_EQ(s.seats[0].hand.size(), static_cast<size_t>(1));
        PGMP_ASSERT_EQ(s.seats[0].hand[0].card_id, 1u);
        PGMP_ASSERT_EQ(s.rng.cursor(RngStreamId::DecisionRoll), static_cast<uint64_t>(0));
    }
    {
        DuelState low_seed = make_test_state(PvpMode::ModeA_Symmetric,
                                             seed_for_decision_roll(true, 25));
        low_seed.seats[0].drinker.alcohol_current = 60;
        low_seed.seats[0].hand.push_back(make_card(111u, 10u, 2u));
        std::vector<DuelEvent> events;
        executor.execute_card(low_seed, make_request(SeatId::Host, 111u), events);
        PGMP_ASSERT_EQ(low_seed.seats[0].hand.size(), static_cast<size_t>(1));
        PGMP_ASSERT_EQ(low_seed.seats[0].hand[0].card_id, 1u);

        DuelState high_seed = make_test_state(PvpMode::ModeA_Symmetric,
                                              seed_for_decision_roll(false, 25));
        high_seed.seats[0].drinker.alcohol_current = 60;
        high_seed.seats[0].hand.push_back(make_card(112u, 10u, 2u));
        executor.execute_card(high_seed, make_request(SeatId::Host, 112u), events);
        PGMP_ASSERT_EQ(high_seed.seats[0].hand.size(), static_cast<size_t>(0));
    }
}

void check_all_rules() {
    DefaultEffectExecutor executor;

    // Rule 1 Double: global once, no stacking, Water ignores multiplier.
    {
        DuelState s = make_test_state();
        s.active_rules = {1u};
        RuleEvaluationSummary sum = executor.evaluate_active_rules(s);
        PGMP_ASSERT_EQ(sum.coin_gain_mult, 2);
        PGMP_ASSERT_EQ(sum.coin_used_mult, 2);
        PGMP_ASSERT_EQ(sum.glass_alcohol_mult, 2);
        PGMP_ASSERT_EQ(sum.fam_gauge_mult, 2);
        std::vector<DuelEvent> events;
        executor.on_round_rules_activated(s, events);
        PGMP_ASSERT_EQ(s.coin_gain_mult, 2);
        PGMP_ASSERT_EQ(s.coin_used_mult, 2);
        PGMP_ASSERT_EQ(s.glass_alcohol_mult, 2);
        PGMP_ASSERT_EQ(s.fam_gauge_mult, 2);
        PGMP_ASSERT_EQ(s.board[0].final_alcohol, 10);
        PGMP_ASSERT_EQ(s.board[2].final_alcohol, -3);
        executor.on_round_rules_activated(s, events);
        PGMP_ASSERT_EQ(s.coin_gain_mult, 2);
        PGMP_ASSERT_EQ(s.glass_alcohol_mult, 2);
        PGMP_ASSERT_EQ(s.board[0].final_alcohol, 10);
        expect_valid(s, "rule double");
    }

    // Rule 2 Triple.
    {
        DuelState s = make_test_state();
        s.active_rules = {2u};
        const RuleEvaluationSummary sum = executor.evaluate_active_rules(s);
        PGMP_ASSERT_EQ(sum.coin_gain_mult, 3);
        PGMP_ASSERT_EQ(sum.coin_used_mult, 3);
        PGMP_ASSERT_EQ(sum.glass_alcohol_mult, 3);
        PGMP_ASSERT_EQ(sum.fam_gauge_mult, 1);
        PGMP_ASSERT(sum.force_next_turn_rule_trigger);
        std::vector<DuelEvent> events;
        executor.on_round_rules_activated(s, events);
        PGMP_ASSERT_EQ(s.coin_gain_mult, 3);
        PGMP_ASSERT_EQ(s.coin_used_mult, 3);
        PGMP_ASSERT_EQ(s.glass_alcohol_mult, 3);
        PGMP_ASSERT_EQ(s.board[0].final_alcohol, 15);
        PGMP_ASSERT_EQ(s.board[2].final_alcohol, -3);
        executor.on_round_rules_activated(s, events);
        PGMP_ASSERT_EQ(s.coin_gain_mult, 3);
        PGMP_ASSERT_EQ(s.board[0].final_alcohol, 15);
        expect_valid(s, "rule triple");
    }

    // Rule 3 Water chaser and Rule 4 Hellspiritus.
    {
        DuelState s = make_test_state();
        s.board[0] = GlassState{};
        s.board[1] = GlassState{};
        s.board[1].slot = 1;
        s.board[2] = GlassState{};
        s.board[2].slot = 2;
        s.dish_drink_ids = {0u, 0u, 0u};
        s.active_rules = {3u, 4u};
        const RuleEvaluationSummary sum = executor.evaluate_active_rules(s);
        PGMP_ASSERT(sum.bottle_mix_water);
        PGMP_ASSERT(sum.bottle_mix_hellspiritus);
        std::vector<DuelEvent> events;
        executor.on_round_rules_activated(s, events);
        PGMP_ASSERT_EQ(s.board[0].drink_id, 30u);
        PGMP_ASSERT_EQ(s.board[0].base_alcohol, -3);
        PGMP_ASSERT_EQ(s.board[0].final_alcohol, -3);
        PGMP_ASSERT_EQ(s.dish_drink_ids[0], 30u);
        PGMP_ASSERT_EQ(s.board[1].drink_id, 40u);
        PGMP_ASSERT_EQ(s.board[1].base_alcohol, 9);
        PGMP_ASSERT_EQ(s.board[1].final_alcohol, 9);
        PGMP_ASSERT_EQ(s.dish_drink_ids[1], 40u);
        expect_valid(s, "rules 3 4");

        // Water keeps -3 even with double active; Hellspiritus doubles.
        s.active_rules = {1u, 3u, 4u};
        executor.on_round_rules_activated(s, events);
        PGMP_ASSERT_EQ(s.board[0].final_alcohol, -3);
        PGMP_ASSERT_EQ(s.board[1].final_alcohol, 18);
    }

    // Rule 5 Astaquila Mode A symmetric and Mode B Client-only.
    {
        DuelState a = make_test_state(PvpMode::ModeA_Symmetric);
        a.seats[0].drinker.alcohol_current = 21;
        a.seats[1].drinker.alcohol_current = 11;
        a.active_rules = {5u};
        const RuleEvaluationSummary sum = executor.evaluate_active_rules(a);
        PGMP_ASSERT(sum.bottle_mix_astarquila);
        std::vector<DuelEvent> events;
        executor.on_round_rules_activated(a, events);
        PGMP_ASSERT_EQ(a.seats[0].drinker.alcohol_current, 10);
        PGMP_ASSERT_EQ(a.seats[1].drinker.alcohol_current, 5);
        int asta_slot = -1;
        for (int i = 0; i < 3; ++i) {
            if (a.board[static_cast<size_t>(i)].drink_id == 120u) {
                asta_slot = i;
            }
        }
        PGMP_ASSERT(asta_slot >= 0);
        PGMP_ASSERT_EQ(a.board[static_cast<size_t>(asta_slot)].base_alcohol, 10);
        PGMP_ASSERT_EQ(a.board[static_cast<size_t>(asta_slot)].final_alcohol, 10);
        PGMP_ASSERT_EQ(a.dish_drink_ids[static_cast<size_t>(asta_slot)], 120u);
        expect_valid(a, "rule astaquila mode A");

        DuelState b = make_test_state(PvpMode::ModeB_ClientFam);
        b.seats[0].drinker.alcohol_current = 21;
        b.seats[1].drinker.alcohol_current = 11;
        b.active_rules = {5u};
        executor.on_round_rules_activated(b, events);
        PGMP_ASSERT_EQ(b.seats[0].drinker.alcohol_current, 21);
        PGMP_ASSERT_EQ(b.seats[1].drinker.alcohol_current, 5);
        asta_slot = -1;
        for (int i = 0; i < 3; ++i) {
            if (b.board[static_cast<size_t>(i)].drink_id == 120u) {
                asta_slot = i;
            }
        }
        PGMP_ASSERT(asta_slot >= 0);
        PGMP_ASSERT_EQ(b.board[static_cast<size_t>(asta_slot)].base_alcohol, 5);
        PGMP_ASSERT_EQ(b.board[static_cast<size_t>(asta_slot)].final_alcohol, 5);
        expect_valid(b, "rule astaquila mode B");
    }

    // Rule 6 Chaos Trick: replaces non-status cards via CardDraw, excludes status.
    {
        DuelState s = make_test_state();
        for (size_t i = 0; i < s.seats.size(); ++i) {
            s.seats[i].hand.push_back(make_card(200u + static_cast<uint32_t>(i), 3u, 1u));
            s.seats[i].hand.push_back(make_card(210u + static_cast<uint32_t>(i), 2u, 1u));
            s.seats[i].hand.push_back(make_card(220u + static_cast<uint32_t>(i), 101u, 2u));
            s.seats[i].unlocked_card_ids = {1u, 2u, 3u, 101u, 201u};
        }
        s.active_rules = {6u};
        std::vector<DuelEvent> events;
        executor.on_round_rules_activated(s, events);
        for (size_t i = 0; i < s.seats.size(); ++i) {
            PGMP_ASSERT_EQ(s.seats[i].hand.size(), static_cast<size_t>(3));
            bool status_seen = false;
            for (const CardInstance& card : s.seats[i].hand) {
                if (card.card_id == 101u) {
                    status_seen = true;
                    continue;
                }
                PGMP_ASSERT(card.card_id == 1u || card.card_id == 2u || card.card_id == 3u);
                PGMP_ASSERT(card.card_id != 101u && card.card_id != 201u);
            }
            PGMP_ASSERT(status_seen);
        }
        PGMP_ASSERT(s.rng.cursor(RngStreamId::CardDraw) > 0u);
        expect_valid(s, "rule chaos trick");
    }

    // Rules 7, 9 pool restriction flags; Rule 8 brain fog; Rule 11/12 per-seat.
    {
        DuelState s = make_test_state();
        s.active_rules = {7u, 9u};
        const RuleEvaluationSummary sum = executor.evaluate_active_rules(s);
        PGMP_ASSERT(sum.bottle_pool_strong_only);
        PGMP_ASSERT(sum.bottle_pool_armageddon);

        s.active_rules = {12u};
        const RuleEvaluationSummary lc = executor.evaluate_active_rules(s);
        PGMP_ASSERT(lc.overkill_only_active);

        // Rule 11 DemonsDecree Mode A both, Mode B client only.
        s.active_rules = {11u};
        PGMP_ASSERT(executor.compute_drink_adjustments(s, SeatId::Host).invert_alcohol);
        PGMP_ASSERT(executor.compute_drink_adjustments(s, SeatId::Client).invert_alcohol);
        DuelState b = make_test_state(PvpMode::ModeB_ClientFam);
        b.active_rules = {11u};
        PGMP_ASSERT(!executor.compute_drink_adjustments(b, SeatId::Host).invert_alcohol);
        PGMP_ASSERT(executor.compute_drink_adjustments(b, SeatId::Client).invert_alcohol);

        // Rule 12 LastCall Mode A both, Mode B client only.
        s.active_rules = {12u};
        for (SeatId seat : {SeatId::Host, SeatId::Client}) {
            const DrinkResolutionAdjustments adj = executor.compute_drink_adjustments(s, seat);
            PGMP_ASSERT(adj.overkill_only_finish);
            PGMP_ASSERT_EQ(adj.overkill_reset_below_max, 6);
        }
        b.active_rules = {12u};
        PGMP_ASSERT(!executor.compute_drink_adjustments(b, SeatId::Host).overkill_only_finish);
        const DrinkResolutionAdjustments bc = executor.compute_drink_adjustments(b, SeatId::Client);
        PGMP_ASSERT(bc.overkill_only_finish);
        PGMP_ASSERT_EQ(bc.overkill_reset_below_max, 6);
    }

    // Rule 8 brain fog applied once and affects effective requirement.
    {
        DuelState s = make_test_state();
        s.active_rules = {8u};
        std::vector<DuelEvent> events;
        executor.on_round_rules_activated(s, events);
        PGMP_ASSERT_EQ(s.brain_fog_req_bonus, 20);
        executor.on_round_rules_activated(s, events);
        PGMP_ASSERT_EQ(s.brain_fog_req_bonus, 20);
        s.seats[0].hand.push_back(make_card(300u, 1u, 2u));
        PGMP_ASSERT_EQ(executor.effective_card_required_alcohol(
                           s, SeatId::Host, s.seats[0].hand[0]),
                       33);
        PGMP_ASSERT_EQ(executor.can_play_card(s, make_request(SeatId::Host, 300u, 0)),
                       TrickDenyReason::RequiredAlcohol);
    }

    // Rule 10 Limit: locks one active type per seat, other types denied.
    {
        DuelState s = make_test_state();
        s.seats[0].hand.push_back(make_card(400u, 2u, 1u));
        s.seats[0].hand.push_back(make_card(401u, 3u, 1u));
        s.seats[1].hand.push_back(make_card(402u, 2u, 1u));
        s.active_rules = {10u};
        std::vector<DuelEvent> events;
        executor.on_round_rules_activated(s, events);
        PGMP_ASSERT(s.seats[0].locked_card_id_this_turn == 2u ||
                    s.seats[0].locked_card_id_this_turn == 3u);
        PGMP_ASSERT_EQ(s.seats[1].locked_card_id_this_turn, 2u);
        PGMP_ASSERT(s.rng.cursor(RngStreamId::RandomTarget) >= 1u);
        const uint32_t locked = s.seats[0].locked_card_id_this_turn;
        const uint32_t other = locked == 2u ? 3u : 2u;
        const uint32_t other_inst = other == 2u ? 400u : 401u;
        const uint32_t locked_inst = locked == 2u ? 400u : 401u;
        PGMP_ASSERT_EQ(executor.can_play_card(s, make_request(SeatId::Host, other_inst)),
                       TrickDenyReason::TrickTypeLocked);
        PGMP_ASSERT_EQ(executor.can_play_card(s, make_request(SeatId::Host, locked_inst)),
                       TrickDenyReason::None);
        expect_valid(s, "rule limit");
    }

    // Rule 13 Hangover: replaces one non-status card with Baddrunk at same rank.
    {
        DuelState s = make_test_state();
        s.seats[0].hand.push_back(make_card(500u, 2u, 2u));
        s.seats[0].hand.push_back(make_card(501u, 3u, 4u));
        s.seats[0].hand.push_back(make_card(502u, 101u, 1u));
        s.seats[1].hand.push_back(make_card(510u, 2u, 3u));
        s.active_rules = {13u};
        std::vector<DuelEvent> events;
        executor.on_round_rules_activated(s, events);
        PGMP_ASSERT_EQ(s.seats[0].hand.size(), static_cast<size_t>(3));
        int baddrunk_count = 0;
        uint8_t baddrunk_rank = 0;
        for (const CardInstance& card : s.seats[0].hand) {
            if (card.card_id == 201u) {
                ++baddrunk_count;
                baddrunk_rank = card.rank;
                PGMP_ASSERT_EQ(card.remaining_turns, static_cast<uint8_t>(2));
            }
        }
        PGMP_ASSERT_EQ(baddrunk_count, 1);
        PGMP_ASSERT(baddrunk_rank == 2u || baddrunk_rank == 4u);
        PGMP_ASSERT_EQ(s.seats[1].hand[0].card_id, 201u);
        PGMP_ASSERT_EQ(s.seats[1].hand[0].rank, static_cast<uint8_t>(3));
        PGMP_ASSERT_EQ(s.seats[1].hand[0].remaining_turns, static_cast<uint8_t>(2));
        expect_valid(s, "rule hangover");
    }

    // Rule 14 Femme's Blessing: Mode A strict compare, Mode B Host <= Fam.
    {
        DuelState a = make_test_state(PvpMode::ModeA_Symmetric);
        a.active_rules = {14u};
        std::vector<DuelEvent> events;
        executor.on_post_drink_rules(a, 5, 7, events);
        PGMP_ASSERT_EQ(a.seats[0].drinker.alcohol_max, 30);
        PGMP_ASSERT_EQ(a.seats[1].drinker.alcohol_max, 40);
        PGMP_ASSERT_EQ(events.size(), static_cast<size_t>(1));

        DuelState a2 = make_test_state(PvpMode::ModeA_Symmetric);
        a2.active_rules = {14u};
        events.clear();
        executor.on_post_drink_rules(a2, 7, 5, events);
        PGMP_ASSERT_EQ(a2.seats[0].drinker.alcohol_max, 40);
        PGMP_ASSERT_EQ(a2.seats[1].drinker.alcohol_max, 30);

        DuelState tie = make_test_state(PvpMode::ModeA_Symmetric);
        tie.active_rules = {14u};
        events.clear();
        executor.on_post_drink_rules(tie, 6, 6, events);
        PGMP_ASSERT_EQ(tie.seats[0].drinker.alcohol_max, 40);
        PGMP_ASSERT_EQ(tie.seats[1].drinker.alcohol_max, 40);
        PGMP_ASSERT(events.empty());

        DuelState low = make_test_state(PvpMode::ModeA_Symmetric);
        low.active_rules = {14u};
        low.seats[0].drinker.alcohol_max = 3;
        executor.on_post_drink_rules(low, 1, 9, events);
        PGMP_ASSERT_EQ(low.seats[0].drinker.alcohol_max, 1);

        DuelState b = make_test_state(PvpMode::ModeB_ClientFam);
        b.active_rules = {14u};
        executor.on_post_drink_rules(b, 5, 7, events);
        PGMP_ASSERT_EQ(b.seats[0].drinker.alcohol_max, 30);
        PGMP_ASSERT_EQ(b.seats[1].drinker.alcohol_max, 40);

        DuelState b_eq = make_test_state(PvpMode::ModeB_ClientFam);
        b_eq.active_rules = {14u};
        executor.on_post_drink_rules(b_eq, 7, 7, events);
        PGMP_ASSERT_EQ(b_eq.seats[0].drinker.alcohol_max, 30);
        PGMP_ASSERT_EQ(b_eq.seats[1].drinker.alcohol_max, 40);

        DuelState b_ok = make_test_state(PvpMode::ModeB_ClientFam);
        b_ok.active_rules = {14u};
        executor.on_post_drink_rules(b_ok, 8, 7, events);
        PGMP_ASSERT_EQ(b_ok.seats[0].drinker.alcohol_max, 40);
        PGMP_ASSERT_EQ(b_ok.seats[1].drinker.alcohol_max, 40);
    }

    // Rule 15 Trick tax: summary, deny, deduction, double interaction.
    {
        DuelState s = make_test_state();
        s.active_rules = {15u};
        RuleEvaluationSummary sum = executor.evaluate_active_rules(s);
        PGMP_ASSERT_EQ(sum.trick_tax_cost, 20);
        std::vector<DuelEvent> events;
        executor.on_round_rules_activated(s, events);
        PGMP_ASSERT_EQ(s.trick_tax_cost, 20);
        s.seats[0].coins = 25;
        s.seats[0].hand.push_back(make_card(600u, 3u, 1u));
        s.seats[0].hand.push_back(make_card(601u, 3u, 1u));
        const CardPlayResult first =
            executor.execute_card(s, make_request(SeatId::Host, 600u), events);
        PGMP_ASSERT(first.accepted);
        PGMP_ASSERT_EQ(s.seats[0].coins, 5);
        const CardPlayResult second =
            executor.execute_card(s, make_request(SeatId::Host, 601u), events);
        PGMP_ASSERT(!second.accepted);
        PGMP_ASSERT_EQ(second.deny_reason, TrickDenyReason::CoinShortage);
        PGMP_ASSERT_EQ(s.seats[0].coins, 5);

        DuelState d = make_test_state();
        d.active_rules = {1u, 15u};
        sum = executor.evaluate_active_rules(d);
        PGMP_ASSERT_EQ(sum.trick_tax_cost, 40);
        executor.on_round_rules_activated(d, events);
        PGMP_ASSERT_EQ(d.trick_tax_cost, 40);
        PGMP_ASSERT_EQ(d.coin_used_mult, 2);
        executor.on_round_rules_activated(d, events);
        PGMP_ASSERT_EQ(d.trick_tax_cost, 40);
        PGMP_ASSERT_EQ(d.coin_used_mult, 2);
        d.seats[0].coins = 45;
        d.seats[0].hand.push_back(make_card(602u, 3u, 1u));
        const CardPlayResult doubled =
            executor.execute_card(d, make_request(SeatId::Host, 602u), events);
        PGMP_ASSERT(doubled.accepted);
        PGMP_ASSERT_EQ(d.seats[0].coins, 5);
    }

    // Rule 16 Prohibition: seals random card per seat; sealed denies.
    {
        DuelState s = make_test_state();
        s.seats[0].hand.push_back(make_card(700u, 2u, 1u));
        s.seats[0].hand.push_back(make_card(701u, 3u, 1u));
        s.seats[1].hand.push_back(make_card(710u, 2u, 1u));
        s.active_rules = {16u};
        std::vector<DuelEvent> events;
        executor.on_round_rules_activated(s, events);
        int sealed_host = 0;
        for (const CardInstance& card : s.seats[0].hand) {
            if (card.sealed) {
                ++sealed_host;
            }
        }
        PGMP_ASSERT_EQ(sealed_host, 1);
        PGMP_ASSERT(s.seats[1].hand[0].sealed);
        uint32_t sealed_inst = 0;
        for (const CardInstance& card : s.seats[0].hand) {
            if (card.sealed) {
                sealed_inst = card.instance_id;
            }
        }
        PGMP_ASSERT(sealed_inst != 0u);
        PGMP_ASSERT_EQ(executor.can_play_card(s, make_request(SeatId::Host, sealed_inst)),
                       TrickDenyReason::Sealed);
        expect_valid(s, "rule prohibition");
    }
}

void check_paid_fam_rule_and_candidate() {
    DefaultEffectExecutor executor;

    // Mode B Client paid fam rule: cost scaled, deducted immediately, queued, event.
    {
        DuelState s = make_test_state(PvpMode::ModeB_ClientFam);
        s.active_rules = {1u};
        s.coin_used_mult = 2;
        s.seats[1].coins = 250;
        int32_t cost = -1;
        PGMP_ASSERT(executor.can_cast_paid_fam_rule(s, SeatId::Client, 6u, &cost));
        PGMP_ASSERT_EQ(cost, 200);
        std::vector<DuelEvent> events;
        PGMP_ASSERT(executor.cast_paid_fam_rule(s, SeatId::Client, 6u, events));
        PGMP_ASSERT_EQ(s.seats[1].coins, 50);
        PGMP_ASSERT_EQ(s.seats[0].coins, 500);
        PGMP_ASSERT_EQ(s.queued_rule_proposals.size(), static_cast<size_t>(1));
        PGMP_ASSERT_EQ(s.queued_rule_proposals[0], 6u);
        PGMP_ASSERT_EQ(events.size(), static_cast<size_t>(1));
        PGMP_ASSERT_EQ(events[0].kind, effect_ops::event_kind::PaidFamRuleCast);
        PGMP_ASSERT_EQ(events[0].arg0, 6);
        PGMP_ASSERT_EQ(events[0].arg1, 200);
        PGMP_ASSERT_EQ(events[0].arg2, 50);
        PGMP_ASSERT_EQ(s.last_event_id, static_cast<uint64_t>(1));
        expect_valid(s, "paid fam rule");

        // Non-refundable: clearing/changing the proposal does not refund coins.
        s.queued_rule_proposals.clear();
        s.queued_rule_proposals.push_back(8u);
        PGMP_ASSERT_EQ(s.seats[1].coins, 50);

        // Insufficient coins after first cast.
        const size_t before_queue = s.queued_rule_proposals.size();
        PGMP_ASSERT(!executor.can_cast_paid_fam_rule(s, SeatId::Client, 6u, &cost));
        PGMP_ASSERT_EQ(cost, 200);
        PGMP_ASSERT(!executor.cast_paid_fam_rule(s, SeatId::Client, 6u, events));
        PGMP_ASSERT_EQ(s.seats[1].coins, 50);
        PGMP_ASSERT_EQ(s.queued_rule_proposals.size(), before_queue);
        PGMP_ASSERT_EQ(events.size(), static_cast<size_t>(1));
    }
    {
        // Capability false, unknown rule, zero rule, mode A host.
        DuelState s = make_test_state(PvpMode::ModeB_ClientFam);
        s.seats[1].cap.can_cast_paid_fam_rule = false;
        s.seats[1].coins = 1000;
        int32_t cost = -1;
        PGMP_ASSERT(!executor.can_cast_paid_fam_rule(s, SeatId::Client, 6u, &cost));
        PGMP_ASSERT_EQ(cost, 100);
        std::vector<DuelEvent> events;
        PGMP_ASSERT(!executor.cast_paid_fam_rule(s, SeatId::Client, 6u, events));
        PGMP_ASSERT_EQ(s.seats[1].coins, 1000);
        PGMP_ASSERT(events.empty());

        s.seats[1].cap.can_cast_paid_fam_rule = true;
        cost = -1;
        PGMP_ASSERT(!executor.can_cast_paid_fam_rule(s, SeatId::Client, 9999u, &cost));
        PGMP_ASSERT_EQ(cost, 0);
        PGMP_ASSERT(!executor.cast_paid_fam_rule(s, SeatId::Client, 0u, events));
        PGMP_ASSERT(!executor.cast_paid_fam_rule(s, SeatId::Client, 9999u, events));
        PGMP_ASSERT_EQ(s.seats[1].coins, 1000);
        PGMP_ASSERT(s.queued_rule_proposals.empty());

        DuelState a = make_test_state(PvpMode::ModeA_Symmetric);
        a.seats[1].coins = 500;
        PGMP_ASSERT(executor.can_cast_paid_fam_rule(a, SeatId::Client, 9u, &cost));
        PGMP_ASSERT_EQ(cost, 200);
        PGMP_ASSERT(executor.cast_paid_fam_rule(a, SeatId::Client, 9u, events));
        PGMP_ASSERT_EQ(a.seats[1].coins, 300);
        PGMP_ASSERT_EQ(a.queued_rule_proposals.size(), static_cast<size_t>(1));
    }

    // Candidate selection determinism / exclusion / none eligible.
    {
        DuelState a = make_test_state(PvpMode::ModeA_Symmetric, 777u);
        DuelState b = make_test_state(PvpMode::ModeA_Symmetric, 777u);
        const uint32_t pick_a = executor.pick_rule_candidate(a, SeatId::Host, 0u);
        const uint32_t pick_b = executor.pick_rule_candidate(b, SeatId::Host, 0u);
        PGMP_ASSERT(pick_a >= 1u && pick_a <= 16u);
        PGMP_ASSERT_EQ(pick_a, pick_b);
        PGMP_ASSERT_EQ(a.rng.cursor(RngStreamId::RuleCandidate), static_cast<uint64_t>(1));

        DuelState excl = make_test_state(PvpMode::ModeA_Symmetric, 777u);
        const uint32_t pick_ex = executor.pick_rule_candidate(excl, SeatId::Host, pick_a);
        PGMP_ASSERT(pick_ex >= 1u && pick_ex <= 16u);
        PGMP_ASSERT(pick_ex != pick_a);

        DuelState none = make_test_state();
        for (uint32_t id = 1u; id <= 16u; ++id) {
            none.active_rules.push_back(id);
        }
        PGMP_ASSERT_EQ(executor.pick_rule_candidate(none, SeatId::Host, 0u), 0u);

        DuelState single = make_test_state();
        for (uint32_t id = 1u; id <= 16u; ++id) {
            if (id != 5u) {
                single.active_rules.push_back(id);
            }
        }
        PGMP_ASSERT_EQ(executor.pick_rule_candidate(single, SeatId::Host, 0u), 5u);
    }
}

void check_fail_closed() {
    DefaultEffectExecutor executor;
    DuelState s = make_test_state();
    std::vector<DuelEvent> events;
    s.active_rules = {99u, 100u};
    const RuleEvaluationSummary sum = executor.evaluate_active_rules(s);
    PGMP_ASSERT_EQ(sum.coin_gain_mult, 1);
    PGMP_ASSERT_EQ(sum.coin_used_mult, 1);
    PGMP_ASSERT_EQ(sum.glass_alcohol_mult, 1);
    PGMP_ASSERT_EQ(sum.fam_gauge_mult, 1);
    PGMP_ASSERT_EQ(sum.trick_tax_cost, 0);
    PGMP_ASSERT_EQ(sum.brain_fog_req_bonus, 0);
    PGMP_ASSERT(!sum.force_next_turn_rule_trigger);
    PGMP_ASSERT(!sum.bottle_mix_water);
    PGMP_ASSERT(!sum.bottle_pool_armageddon);
    executor.on_round_rules_activated(s, events);
    PGMP_ASSERT_EQ(s.coin_gain_mult, 1);
    PGMP_ASSERT_EQ(s.brain_fog_req_bonus, 0);
    PGMP_ASSERT(events.empty());
    s.active_rules.clear();
    expect_valid(s, "unknown rules ignored");

    DuelState unknown_card = make_test_state();
    unknown_card.seats[0].hand.push_back(make_card(900u, 9999u, 1u));
    PGMP_ASSERT_EQ(executor.can_play_card(unknown_card, make_request(SeatId::Host, 900u)),
                   TrickDenyReason::InvalidItem);
    const CardPlayResult r =
        executor.execute_card(unknown_card, make_request(SeatId::Host, 900u), events);
    PGMP_ASSERT(!r.accepted);
    PGMP_ASSERT_EQ(r.deny_reason, TrickDenyReason::InvalidItem);
    PGMP_ASSERT_EQ(unknown_card.seats[0].hand.size(), static_cast<size_t>(1));
    PGMP_ASSERT(unknown_card.seats[0].played_cards_this_round.empty());

    DuelState glass = make_test_state();
    PGMP_ASSERT(!effect_ops::modify_glass_multiplier(glass, 7u, 2, true));
    PGMP_ASSERT(!effect_ops::destroy_glass(glass, 9u));
    PGMP_ASSERT(!effect_ops::reveal_glass(glass, 9u, SeatId::Host));
    PGMP_ASSERT(!effect_ops::transform_glass_drink(glass, 0u, 9999u));
    glass.board[0].destroyed = true;
    PGMP_ASSERT(!effect_ops::modify_glass_multiplier(glass, 0u, 2, true));
    PGMP_ASSERT(!effect_ops::transform_glass_drink(glass, 0u, 30u));
    glass.board[0].destroyed = false;

    PGMP_ASSERT_EQ(effect_ops::clamp_glass_alcohol(200), 99);
    PGMP_ASSERT_EQ(effect_ops::clamp_glass_alcohol(-200), -99);
    PGMP_ASSERT_EQ(effect_ops::clamp_alcohol_nonnegative(-5), 0);

    PGMP_ASSERT(!effect_ops::deduct_coins(glass.seats[0], 100000));
    PGMP_ASSERT_EQ(glass.seats[0].coins, 500);
    PGMP_ASSERT(effect_ops::deduct_coins(glass.seats[0], 100));
    PGMP_ASSERT_EQ(glass.seats[0].coins, 400);
    PGMP_ASSERT(!effect_ops::seal_card(glass.seats[0], 999999u, true));
    PGMP_ASSERT_EQ(effect_ops::add_status_card(glass.seats[0], 9999u, 1u, 2u), 0u);
}

} // namespace

void run_duel_effects_tests() {
    check_required_alcohol_and_brain_fog();
    check_deny_reasons_and_helpers();
    check_all_cards();
    check_all_rules();
    check_paid_fam_rule_and_candidate();
    check_fail_closed();
}

#ifdef PGMP_DUEL_EFFECTS_STANDALONE
int main() {
    try {
        run_duel_effects_tests();
        std::printf("duel_effects: PASS\n");
        return 0;
    } catch (const std::exception& exc) {
        std::fprintf(stderr, "duel_effects: FAIL: %s\n", exc.what());
        return 1;
    }
}
#endif
