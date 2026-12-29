// allow: SIZE_OK — comprehensive Mode B seat policy and end-to-end regression suite
#include "test_support.hpp"

#include "../src/pvp/duel_catalog.hpp"
#include "../src/pvp/duel_engine.hpp"
#include "../src/pvp/duel_hash.hpp"
#include "../src/pvp/duel_mode_b.hpp"
#include "../src/pvp/duel_rules.hpp"
#include "../src/pvp/duel_state.hpp"
#include "../src/pvp/duel_types.hpp"
#include "../src/pvp/effect_ops.hpp"

#include <algorithm>
#include <cstdio>
#include <exception>
#include <string>
#include <vector>

namespace {

using namespace pgmp::pvp;

DuelState make_ready_state(int32_t alcohol_max = 80,
                           int32_t host_coins = 200,
                           int32_t client_coins = 500) {
    DuelState s;
    s.match_id = "mode-b-test";
    s.epoch = 1;
    for (size_t i = 0; i < 2; ++i) {
        s.seats[i].name = (i == 0) ? "Host" : "Client";
        s.seats[i].drinker.alcohol_max = alcohol_max;
        s.seats[i].coins = (i == 0) ? host_coins : client_coins;
        s.seats[i].base_hand_limit = 3;
        s.seats[i].initial_hand_count = 1;
        s.seats[i].unlocked_drink_ids = {10u, 20u};
        s.seats[i].unlocked_card_ids = {1u, 2u, 3u};
    }
    return s;
}

DuelIntent make_intent(const DuelState& s,
                       SeatId seat,
                       DuelIntentKind kind,
                       int32_t arg0 = 0,
                       int32_t arg1 = -1) {
    DuelIntent intent;
    intent.seat = seat;
    intent.expected_revision = s.revision;
    intent.decision_id = s.pending_decision.decision_id;
    intent.kind = kind;
    intent.arg0 = arg0;
    intent.arg1 = arg1;
    return intent;
}

bool start_mode_b_with_first(DuelEngine& engine,
                             DuelState& out_state,
                             SeatId desired_first,
                             int32_t alcohol_max = 80) {
    for (uint64_t seed = 1; seed < 500; ++seed) {
        DuelState candidate = make_ready_state(alcohol_max);
        std::vector<DuelEvent> events;
        if (!engine.start_match(candidate, seed, PvpMode::ModeB_ClientFam, events)) {
            return false;
        }
        if (candidate.first_seat == desired_first) {
            out_state = candidate;
            return true;
        }
    }
    return false;
}

void pass_to_glass_phase(DuelEngine& engine,
                         const ModeBPolicy& policy,
                         DuelState& state) {
    PGMP_ASSERT_EQ(state.phase, DuelPhase::DishDecision);
    PGMP_ASSERT(policy
                    .submit_checked(engine, state,
                                    make_intent(state, SeatId::Host,
                                                DuelIntentKind::AcceptDish))
                    .accepted);
    PGMP_ASSERT(state.phase == DuelPhase::CardPhaseFirst ||
                state.phase == DuelPhase::CardPhaseSecond);
    PGMP_ASSERT(policy
                    .submit_checked(engine, state,
                                    make_intent(state, SeatId::Host,
                                                DuelIntentKind::PassCardPhase))
                    .accepted);
    PGMP_ASSERT_EQ(state.phase, DuelPhase::GlassCommitFirst);
}

bool option_available(const DuelState& state, int32_t slot) {
    if (slot < 0 || static_cast<size_t>(slot) >= state.board.size()) {
        return false;
    }
    if (state.board[static_cast<size_t>(slot)].destroyed ||
        state.board[static_cast<size_t>(slot)].drink_id == 0u) {
        return false;
    }
    return std::find(state.pending_decision.option_ids.begin(),
                     state.pending_decision.option_ids.end(),
                     static_cast<uint32_t>(slot)) != state.pending_decision.option_ids.end();
}

int32_t first_available_option(const DuelState& state) {
    for (uint32_t slot : state.pending_decision.option_ids) {
        if (option_available(state, static_cast<int32_t>(slot))) {
            return static_cast<int32_t>(slot);
        }
    }
    return -1;
}

void commit_all_glasses(DuelEngine& engine,
                        const ModeBPolicy& policy,
                        DuelState& state,
                        int32_t host_slot = -1,
                        int32_t client_slot = -1) {
    while (state.phase == DuelPhase::GlassCommitFirst ||
           state.phase == DuelPhase::GlassCommitSecond) {
        const SeatId picker = state.pending_decision.seat;
        int32_t slot = (picker == SeatId::Host) ? host_slot : client_slot;
        if (!option_available(state, slot)) {
            slot = first_available_option(state);
        }
        PGMP_ASSERT(slot >= 0);
        PGMP_ASSERT(policy
                        .submit_checked(engine, state,
                                        make_intent(state, picker,
                                                    DuelIntentKind::CommitGlassPick, slot))
                        .accepted);
    }
}

void accept_rule_proposals(DuelEngine& engine,
                           const ModeBPolicy& policy,
                           DuelState& state) {
    while (state.phase == DuelPhase::RuleProposal) {
        PGMP_ASSERT_EQ(state.pending_decision.seat, SeatId::Host);
        PGMP_ASSERT_EQ(state.active_rule_proposal_seat, SeatId::Host);
        PGMP_ASSERT(policy
                        .submit_checked(engine, state,
                                        make_intent(state, SeatId::Host,
                                                    DuelIntentKind::AcceptRuleProposal))
                        .accepted);
    }
}

void finish_round(DuelEngine& engine,
                  const ModeBPolicy& policy,
                  DuelState& state,
                  int32_t host_slot = -1,
                  int32_t client_slot = -1) {
    commit_all_glasses(engine, policy, state, host_slot, client_slot);
    accept_rule_proposals(engine, policy, state);
}

void play_mode_b_round(DuelEngine& engine,
                       const ModeBPolicy& policy,
                       DuelState& state) {
    pass_to_glass_phase(engine, policy, state);
    finish_round(engine, policy, state);
}

void expect_rejected(const ModeBPolicy& policy,
                     DuelEngine& engine,
                     DuelState& state,
                     const DuelIntent& intent,
                     const char* expected_substring) {
    std::string reason = "sentinel";
    PGMP_ASSERT(!policy.validate_intent(state, intent, &reason));
    PGMP_ASSERT(!reason.empty());
    PGMP_ASSERT(reason.find(expected_substring) != std::string::npos);
    const uint64_t revision = state.revision;
    const uint64_t hash = compute_duel_hash(state);
    const TransitionResult result = policy.submit_checked(engine, state, intent);
    PGMP_ASSERT(!result.accepted);
    PGMP_ASSERT_EQ(result.new_revision, revision);
    PGMP_ASSERT_EQ(result.state_hash, hash);
    PGMP_ASSERT_EQ(state.revision, revision);
    PGMP_ASSERT_EQ(compute_duel_hash(state), hash);
}

int32_t find_rule_option(const std::vector<FamRuleCastOption>& options, uint32_t rule_id) {
    for (size_t i = 0; i < options.size(); ++i) {
        if (options[i].rule_id == rule_id) {
            return static_cast<int32_t>(i);
        }
    }
    return -1;
}

bool all_options_are(const std::vector<ModeBDecisionOption>& options, ModeBOptionKind kind) {
    for (const ModeBDecisionOption& option : options) {
        if (option.kind != kind) {
            return false;
        }
    }
    return true;
}

bool has_option_kind(const std::vector<ModeBDecisionOption>& options, ModeBOptionKind kind) {
    for (const ModeBDecisionOption& option : options) {
        if (option.kind == kind) {
            return true;
        }
    }
    return false;
}

void test_client_is_rejected_from_player_actions() {
    DefaultEffectExecutor exec;
    DuelEngine engine(&exec);
    ModeBPolicy policy(&exec);
    DuelState state = make_ready_state();
    std::vector<DuelEvent> events;
    PGMP_ASSERT(engine.start_match(state, 7ULL, PvpMode::ModeB_ClientFam, events));

    expect_rejected(policy, engine, state,
                    make_intent(state, SeatId::Client, DuelIntentKind::AcceptDish),
                    "Client (Fam) cannot accept dish");
    expect_rejected(policy, engine, state,
                    make_intent(state, SeatId::Client, DuelIntentKind::RerollDish),
                    "Client (Fam) cannot reroll dish");

    PGMP_ASSERT(policy
                    .submit_checked(engine, state,
                                    make_intent(state, SeatId::Host,
                                                DuelIntentKind::AcceptDish))
                    .accepted);
    PGMP_ASSERT(state.phase == DuelPhase::CardPhaseFirst ||
                state.phase == DuelPhase::CardPhaseSecond);
    expect_rejected(policy, engine, state,
                    make_intent(state, SeatId::Client, DuelIntentKind::PassCardPhase),
                    "Client (Fam) cannot act in the card phase");
    expect_rejected(policy, engine, state,
                    make_intent(state, SeatId::Client, DuelIntentKind::PlayCard, 0),
                    "Client (Fam) cannot play cards");

    DuelState proposal_state = make_ready_state();
    PGMP_ASSERT(engine.start_match(proposal_state, 11ULL, PvpMode::ModeB_ClientFam, events));
    proposal_state.seats[0].cup_counter = 2u;
    proposal_state.seats[1].cup_counter = 2u;
    pass_to_glass_phase(engine, policy, proposal_state);
    commit_all_glasses(engine, policy, proposal_state);
    PGMP_ASSERT_EQ(proposal_state.phase, DuelPhase::RuleProposal);
    PGMP_ASSERT_EQ(proposal_state.pending_decision.seat, SeatId::Host);
    expect_rejected(policy, engine, proposal_state,
                    make_intent(proposal_state, SeatId::Client,
                                DuelIntentKind::AcceptRuleProposal),
                    "Client (Fam) cannot accept rule proposals");
    expect_rejected(policy, engine, proposal_state,
                    make_intent(proposal_state, SeatId::Client,
                                DuelIntentKind::RerollRuleProposal),
                    "Client (Fam) cannot reroll rule proposals");
}

void test_host_cannot_take_fam_glass_and_client_picks_remaining() {
    DefaultEffectExecutor exec;
    DuelEngine engine(&exec);
    ModeBPolicy policy(&exec);
    DuelState state;
    PGMP_ASSERT(start_mode_b_with_first(engine, state, SeatId::Host));
    pass_to_glass_phase(engine, policy, state);
    PGMP_ASSERT_EQ(state.pending_decision.seat, SeatId::Host);

    PGMP_ASSERT(policy
                    .submit_checked(engine, state,
                                    make_intent(state, SeatId::Host,
                                                DuelIntentKind::CommitGlassPick, 0))
                    .accepted);
    PGMP_ASSERT_EQ(state.phase, DuelPhase::GlassCommitSecond);
    PGMP_ASSERT_EQ(state.pending_decision.seat, SeatId::Client);

    expect_rejected(policy, engine, state,
                    make_intent(state, SeatId::Host, DuelIntentKind::CommitGlassPick, 1),
                    "Host cannot pick Fam's glass");

    const std::vector<ModeBDecisionOption> host_options =
        policy.build_mode_b_decision_options(state, SeatId::Host);
    PGMP_ASSERT(host_options.empty());
    const std::vector<ModeBDecisionOption> client_options =
        policy.build_mode_b_decision_options(state, SeatId::Client);
    PGMP_ASSERT_EQ(client_options.size(), static_cast<size_t>(2));
    PGMP_ASSERT(all_options_are(client_options, ModeBOptionKind::GlassPick));
    for (const ModeBDecisionOption& option : client_options) {
        PGMP_ASSERT(option.option_id != 0);
        PGMP_ASSERT(option.enabled);
    }

    // Native Bartender AI is disabled for both modes.
    PGMP_ASSERT(!ModeBPolicy::native_ai_allowed(state));
    PGMP_ASSERT(!policy.native_ai_allowed(state));
    DuelState mode_a = state;
    mode_a.mode = PvpMode::ModeA_Symmetric;
    PGMP_ASSERT(!ModeBPolicy::native_ai_allowed(mode_a));

    const int32_t chosen = client_options.front().option_id;
    const TransitionResult pick = policy.submit_checked(
        engine, state,
        make_intent(state, SeatId::Client, DuelIntentKind::CommitGlassPick, chosen));
    PGMP_ASSERT(pick.accepted);
    bool client_committed_event = false;
    for (const DuelEvent& event : pick.events) {
        if (event.kind == engine_event::GlassCommitted &&
            event.actor_seat == SeatId::Client) {
            client_committed_event = true;
        }
    }
    PGMP_ASSERT(client_committed_event);
    PGMP_ASSERT_EQ(state.seats[1].glasses_drunk_this_match, 1u);
    PGMP_ASSERT_EQ(state.round_number, 2u);
}

void test_host_owns_dish_when_client_wins_coin_flip() {
    DefaultEffectExecutor exec;
    DuelEngine engine(&exec);
    ModeBPolicy policy(&exec);
    DuelState state;
    PGMP_ASSERT(start_mode_b_with_first(engine, state, SeatId::Client));
    PGMP_ASSERT_EQ(state.phase, DuelPhase::DishDecision);
    PGMP_ASSERT_EQ(state.pending_decision.seat, SeatId::Host);

    const std::vector<ModeBDecisionOption> host_options =
        policy.build_mode_b_decision_options(state, SeatId::Host);
    PGMP_ASSERT(has_option_kind(host_options, ModeBOptionKind::DishAccept));
    PGMP_ASSERT(has_option_kind(host_options, ModeBOptionKind::DishReroll));
    PGMP_ASSERT(policy.build_mode_b_decision_options(state, SeatId::Client).empty());

    const int32_t host_coins = state.seats[0].coins;
    PGMP_ASSERT(policy
                    .submit_checked(engine, state,
                                    make_intent(state, SeatId::Host,
                                                DuelIntentKind::RerollDish))
                    .accepted);
    PGMP_ASSERT_EQ(state.pending_decision.seat, SeatId::Host);
    PGMP_ASSERT_EQ(state.seats[0].coins, host_coins);
    PGMP_ASSERT_EQ(state.seats[0].rerolls_this_turn, 1u);

    PGMP_ASSERT(policy
                    .submit_checked(engine, state,
                                    make_intent(state, SeatId::Host,
                                                DuelIntentKind::RerollDish))
                    .accepted);
    PGMP_ASSERT_EQ(state.seats[0].coins, host_coins - 20);
}

void test_paid_fam_rule_cast_and_nonrefundable_reroll() {
    DefaultEffectExecutor exec;
    DuelEngine engine(&exec);
    ModeBPolicy policy(&exec);
    DuelState state = make_ready_state(80, 500, 500);
    std::vector<DuelEvent> events;
    PGMP_ASSERT(engine.start_match(state, 21ULL, PvpMode::ModeB_ClientFam, events));

    const int32_t host_coins_before = state.seats[0].coins;
    const int32_t client_coins_before = state.seats[1].coins;
    const TransitionResult cast = policy.submit_checked(
        engine, state,
        make_intent(state, SeatId::Client, DuelIntentKind::CastPaidFamRule, 3));
    PGMP_ASSERT(cast.accepted);
    PGMP_ASSERT_EQ(state.seats[0].coins, host_coins_before);
    PGMP_ASSERT_EQ(state.seats[1].coins, client_coins_before - 50);
    PGMP_ASSERT_EQ(state.queued_rule_proposals.size(), static_cast<size_t>(1));
    PGMP_ASSERT_EQ(state.queued_rule_proposals.front(), 3u);
    bool paid_event = false;
    for (const DuelEvent& event : cast.events) {
        if (event.kind == effect_ops::event_kind::PaidFamRuleCast) {
            paid_event = true;
            PGMP_ASSERT_EQ(event.actor_seat, SeatId::Client);
            PGMP_ASSERT_EQ(event.arg0, 3);
            PGMP_ASSERT_EQ(event.arg1, 50);
            PGMP_ASSERT_EQ(event.arg2, static_cast<int64_t>(client_coins_before - 50));
        }
    }
    PGMP_ASSERT(paid_event);

    pass_to_glass_phase(engine, policy, state);
    commit_all_glasses(engine, policy, state);
    PGMP_ASSERT_EQ(state.phase, DuelPhase::RuleProposal);
    PGMP_ASSERT_EQ(state.pending_decision.seat, SeatId::Host);
    PGMP_ASSERT_EQ(state.active_rule_proposal_seat, SeatId::Host);
    PGMP_ASSERT_EQ(state.active_rule_proposal_id, 3u);

    const int32_t host_coins_before_reroll = state.seats[0].coins;
    const TransitionResult reroll = policy.submit_checked(
        engine, state,
        make_intent(state, SeatId::Host, DuelIntentKind::RerollRuleProposal));
    PGMP_ASSERT(reroll.accepted);
    const uint32_t replacement = state.active_rule_proposal_id;
    PGMP_ASSERT(replacement != 0u);
    PGMP_ASSERT(replacement != 3u);
    PGMP_ASSERT_EQ(state.seats[0].coins, host_coins_before_reroll - 50);
    PGMP_ASSERT_EQ(state.seats[1].coins, client_coins_before - 50);

    PGMP_ASSERT(policy
                    .submit_checked(engine, state,
                                    make_intent(state, SeatId::Host,
                                                DuelIntentKind::AcceptRuleProposal))
                    .accepted);
    PGMP_ASSERT_EQ(state.round_number, 2u);
    PGMP_ASSERT_EQ(state.seats[1].coins, client_coins_before - 50);
    bool replacement_active = false;
    bool original_active = false;
    for (uint32_t rule_id : state.active_rules) {
        if (rule_id == replacement) replacement_active = true;
        if (rule_id == 3u) original_active = true;
    }
    PGMP_ASSERT(replacement_active);
    PGMP_ASSERT(!original_active);
}

void test_cast_rejections_and_castable_list() {
    DefaultEffectExecutor exec;
    DuelEngine engine(&exec);
    ModeBPolicy no_exec_policy;
    ModeBPolicy exec_policy(&exec);
    DuelState state = make_ready_state(80, 200, 150);
    std::vector<DuelEvent> events;
    PGMP_ASSERT(engine.start_match(state, 33ULL, PvpMode::ModeB_ClientFam, events));

    const std::vector<FamRuleCastOption> options =
        no_exec_policy.list_castable_fam_rules(state, SeatId::Client);
    PGMP_ASSERT_EQ(options.size(), static_cast<size_t>(16));
    for (size_t i = 0; i < options.size(); ++i) {
        PGMP_ASSERT_EQ(options[i].rule_id, static_cast<uint32_t>(i + 1));
    }
    const int32_t water_idx = find_rule_option(options, 3u);
    const int32_t double_idx = find_rule_option(options, 1u);
    const int32_t asta_idx = find_rule_option(options, 5u);
    PGMP_ASSERT(water_idx >= 0 && double_idx >= 0 && asta_idx >= 0);
    PGMP_ASSERT_EQ(options[static_cast<size_t>(water_idx)].cost, 50);
    PGMP_ASSERT(options[static_cast<size_t>(water_idx)].affordable);
    PGMP_ASSERT_EQ(options[static_cast<size_t>(double_idx)].cost, 100);
    PGMP_ASSERT(options[static_cast<size_t>(double_idx)].affordable);
    PGMP_ASSERT_EQ(options[static_cast<size_t>(asta_idx)].cost, 200);
    PGMP_ASSERT(!options[static_cast<size_t>(asta_idx)].affordable);

    const std::vector<FamRuleCastOption> exec_options =
        exec_policy.list_castable_fam_rules(state, SeatId::Client);
    PGMP_ASSERT_EQ(exec_options.size(), static_cast<size_t>(16));
    PGMP_ASSERT_EQ(exec_options[static_cast<size_t>(water_idx)].cost, 50);
    PGMP_ASSERT(exec_options[static_cast<size_t>(water_idx)].affordable);
    const std::vector<FamRuleCastOption> host_options =
        exec_policy.list_castable_fam_rules(state, SeatId::Host);
    PGMP_ASSERT_EQ(host_options.size(), static_cast<size_t>(16));
    for (const FamRuleCastOption& option : host_options) {
        PGMP_ASSERT(!option.affordable);
    }

    DuelState doubled = state;
    doubled.coin_used_mult = 2;
    const std::vector<FamRuleCastOption> doubled_options =
        exec_policy.list_castable_fam_rules(doubled, SeatId::Client);
    PGMP_ASSERT_EQ(doubled_options[static_cast<size_t>(water_idx)].cost, 100);
    PGMP_ASSERT(doubled_options[static_cast<size_t>(water_idx)].affordable);
    PGMP_ASSERT_EQ(doubled_options[static_cast<size_t>(double_idx)].cost, 200);
    PGMP_ASSERT(!doubled_options[static_cast<size_t>(double_idx)].affordable);

    expect_rejected(exec_policy, engine, state,
                    make_intent(state, SeatId::Client,
                                DuelIntentKind::CastPaidFamRule, 5),
                    "insufficient Client coins");
    expect_rejected(exec_policy, engine, state,
                    make_intent(state, SeatId::Client,
                                DuelIntentKind::CastPaidFamRule, 9999),
                    "unknown Fam rule id");
    expect_rejected(exec_policy, engine, state,
                    make_intent(state, SeatId::Client,
                                DuelIntentKind::CastPaidFamRule, 0),
                    "unknown Fam rule id");
    expect_rejected(exec_policy, engine, state,
                    make_intent(state, SeatId::Host,
                                DuelIntentKind::CastPaidFamRule, 3),
                    "only Client (Fam)");

    DuelState wrong_phase = state;
    wrong_phase.phase = DuelPhase::RuleProposal;
    wrong_phase.pending_decision.seat = SeatId::Host;
    wrong_phase.active_rule_proposal_id = 1u;
    expect_rejected(exec_policy, engine, wrong_phase,
                    make_intent(wrong_phase, SeatId::Client,
                                DuelIntentKind::CastPaidFamRule, 3),
                    "not allowed in this phase");
}

void test_decision_options_are_seat_filtered() {
    DefaultEffectExecutor exec;
    DuelEngine engine(&exec);
    ModeBPolicy policy(&exec);
    DuelState state;
    PGMP_ASSERT(start_mode_b_with_first(engine, state, SeatId::Host));

    PGMP_ASSERT(has_option_kind(
        policy.build_mode_b_decision_options(state, SeatId::Host),
        ModeBOptionKind::DishAccept));
    PGMP_ASSERT(policy.build_mode_b_decision_options(state, SeatId::Client).empty());

    pass_to_glass_phase(engine, policy, state);
    const std::vector<ModeBDecisionOption> host_glass =
        policy.build_mode_b_decision_options(state, SeatId::Host);
    PGMP_ASSERT_EQ(host_glass.size(), static_cast<size_t>(3));
    PGMP_ASSERT(all_options_are(host_glass, ModeBOptionKind::GlassPick));
    PGMP_ASSERT(policy.build_mode_b_decision_options(state, SeatId::Client).empty());

    PGMP_ASSERT(policy
                    .submit_checked(engine, state,
                                    make_intent(state, SeatId::Host,
                                                DuelIntentKind::CommitGlassPick, 0))
                    .accepted);
    PGMP_ASSERT_EQ(state.pending_decision.seat, SeatId::Client);
    PGMP_ASSERT(policy.build_mode_b_decision_options(state, SeatId::Host).empty());
    const std::vector<ModeBDecisionOption> client_glass =
        policy.build_mode_b_decision_options(state, SeatId::Client);
    PGMP_ASSERT_EQ(client_glass.size(), static_cast<size_t>(2));
    PGMP_ASSERT(all_options_are(client_glass, ModeBOptionKind::GlassPick));

    // Fresh states for Host card phase and rule proposal filtering.
    DuelState card_state;
    PGMP_ASSERT(start_mode_b_with_first(engine, card_state, SeatId::Client));
    PGMP_ASSERT(policy
                    .submit_checked(engine, card_state,
                                    make_intent(card_state, SeatId::Host,
                                                DuelIntentKind::AcceptDish))
                    .accepted);
    PGMP_ASSERT(card_state.phase == DuelPhase::CardPhaseFirst ||
                card_state.phase == DuelPhase::CardPhaseSecond);
    const std::vector<ModeBDecisionOption> host_cards =
        policy.build_mode_b_decision_options(card_state, SeatId::Host);
    PGMP_ASSERT(has_option_kind(host_cards, ModeBOptionKind::CardPlay));
    PGMP_ASSERT(has_option_kind(host_cards, ModeBOptionKind::CardPass));
    PGMP_ASSERT(policy.build_mode_b_decision_options(card_state, SeatId::Client).empty());

    DuelState rule_state = make_ready_state();
    std::vector<DuelEvent> events;
    PGMP_ASSERT(engine.start_match(rule_state, 55ULL, PvpMode::ModeB_ClientFam, events));
    rule_state.seats[0].cup_counter = 2u;
    rule_state.seats[1].cup_counter = 2u;
    pass_to_glass_phase(engine, policy, rule_state);
    commit_all_glasses(engine, policy, rule_state);
    PGMP_ASSERT_EQ(rule_state.phase, DuelPhase::RuleProposal);
    const std::vector<ModeBDecisionOption> host_rules =
        policy.build_mode_b_decision_options(rule_state, SeatId::Host);
    PGMP_ASSERT(has_option_kind(host_rules, ModeBOptionKind::RuleAccept));
    PGMP_ASSERT(has_option_kind(host_rules, ModeBOptionKind::RuleReroll));
    PGMP_ASSERT(policy.build_mode_b_decision_options(rule_state, SeatId::Client).empty());
}

void test_mode_b_asymmetric_fam_rule_effects() {
    DefaultEffectExecutor exec;
    DuelEngine engine(&exec);
    ModeBPolicy policy(&exec);

    // Demon's Decree (11): inverts only Client (Fam).
    {
        DuelState state = make_ready_state(80);
        std::vector<DuelEvent> events;
        PGMP_ASSERT(engine.start_match(state, 101ULL, PvpMode::ModeB_ClientFam, events));
        state.active_rules = {11u};
        state.seats[0].drinker.alcohol_current = 20;
        state.seats[1].drinker.alcohol_current = 20;
        pass_to_glass_phase(engine, policy, state);
        state.board[0].drink_id = 10u;
        state.board[0].base_alcohol = 5;
        state.board[0].final_alcohol = 5;
        state.board[1].drink_id = 10u;
        state.board[1].base_alcohol = 5;
        state.board[1].final_alcohol = 5;
        state.board[2].drink_id = 10u;
        state.board[2].base_alcohol = 5;
        state.board[2].final_alcohol = 5;
        finish_round(engine, policy, state, 0, 1);
        PGMP_ASSERT_EQ(state.seats[0].drinker.alcohol_current, 25);
        PGMP_ASSERT_EQ(state.seats[1].drinker.alcohol_current, 15);
    }

    // Last Call (12): protects only Client (Fam) from non-overkill bust.
    {
        DuelState state = make_ready_state(10);
        std::vector<DuelEvent> events;
        PGMP_ASSERT(engine.start_match(state, 102ULL, PvpMode::ModeB_ClientFam, events));
        state.active_rules = {12u};
        state.seats[0].drinker.alcohol_current = 9;
        state.seats[1].drinker.alcohol_current = 9;
        pass_to_glass_phase(engine, policy, state);
        for (size_t i = 0; i < state.board.size(); ++i) {
            state.board[i].drink_id = 10u;
            state.board[i].base_alcohol = 1;
            state.board[i].final_alcohol = 1;
        }
        finish_round(engine, policy, state, 0, 1);
        PGMP_ASSERT(state.seats[0].drinker.busted);
        PGMP_ASSERT(!state.seats[1].drinker.busted);
        PGMP_ASSERT_EQ(state.seats[1].drinker.alcohol_current, 4);
        PGMP_ASSERT_EQ(state.outcome, MatchOutcome::ClientWin);
    }

    // Femme's Blessing (14): Host penalized when Host degree <= Client degree.
    {
        struct Case {
            uint32_t host_drink;
            int16_t host_degree;
            uint32_t client_drink;
            int16_t client_degree;
            int32_t expected_host_max;
        };
        const Case cases[] = {
            {10u, 1, 10u, 1, 30},
            {10u, 1, 20u, 5, 30},
            {20u, 5, 10u, 1, 40},
        };
        for (const Case& c : cases) {
            DuelState state = make_ready_state(40);
            std::vector<DuelEvent> events;
            PGMP_ASSERT(engine.start_match(state, 103ULL, PvpMode::ModeB_ClientFam, events));
            state.active_rules = {14u};
            state.seats[0].drinker.alcohol_current = 0;
            state.seats[1].drinker.alcohol_current = 0;
            pass_to_glass_phase(engine, policy, state);
            state.board[0].drink_id = c.host_drink;
            state.board[0].base_alcohol = c.host_degree;
            state.board[0].final_alcohol = c.host_degree;
            state.board[1].drink_id = c.client_drink;
            state.board[1].base_alcohol = c.client_degree;
            state.board[1].final_alcohol = c.client_degree;
            state.board[2].drink_id = 10u;
            state.board[2].base_alcohol = 1;
            state.board[2].final_alcohol = 1;
            finish_round(engine, policy, state, 0, 1);
            PGMP_ASSERT_EQ(state.seats[0].drinker.alcohol_max, c.expected_host_max);
            PGMP_ASSERT_EQ(state.seats[1].drinker.alcohol_max, 40);
        }
    }
}

void test_mode_b_multiround_outcomes() {
    DefaultEffectExecutor exec;
    DuelEngine engine(&exec);
    ModeBPolicy policy(&exec);

    auto run_to_outcome = [&](MatchOutcome expected, bool bust_host, bool bust_client) {
        DuelState state = make_ready_state(100, 500, 500);
        std::vector<DuelEvent> events;
        PGMP_ASSERT(engine.start_match(state, 201ULL, PvpMode::ModeB_ClientFam, events));
        play_mode_b_round(engine, policy, state);
        play_mode_b_round(engine, policy, state);
        PGMP_ASSERT_EQ(state.outcome, MatchOutcome::Ongoing);
        PGMP_ASSERT_EQ(state.round_number, 3u);
        PGMP_ASSERT_EQ(state.seats[0].glasses_drunk_this_match, 2u);
        PGMP_ASSERT_EQ(state.seats[1].glasses_drunk_this_match, 2u);

        pass_to_glass_phase(engine, policy, state);
        if (bust_host) {
            state.seats[0].drinker.alcohol_max = 1;
        }
        if (bust_client) {
            state.seats[1].drinker.alcohol_max = 1;
        }
        finish_round(engine, policy, state);
        PGMP_ASSERT_EQ(state.outcome, expected);
        PGMP_ASSERT_EQ(state.phase, DuelPhase::MatchEnd);
        if (bust_host) {
            PGMP_ASSERT(state.seats[0].drinker.busted);
        } else {
            PGMP_ASSERT(!state.seats[0].drinker.busted);
        }
        if (bust_client) {
            PGMP_ASSERT(state.seats[1].drinker.busted);
        } else {
            PGMP_ASSERT(!state.seats[1].drinker.busted);
        }
    };

    run_to_outcome(MatchOutcome::HostWin, false, true);
    run_to_outcome(MatchOutcome::ClientWin, true, false);
    run_to_outcome(MatchOutcome::Draw, true, true);
}

} // namespace

void run_duel_mode_b_tests() {
    test_client_is_rejected_from_player_actions();
    test_host_cannot_take_fam_glass_and_client_picks_remaining();
    test_host_owns_dish_when_client_wins_coin_flip();
    test_paid_fam_rule_cast_and_nonrefundable_reroll();
    test_cast_rejections_and_castable_list();
    test_decision_options_are_seat_filtered();
    test_mode_b_asymmetric_fam_rule_effects();
    test_mode_b_multiround_outcomes();
    std::printf("duel_mode_b: PASS\n");
}

#ifdef PGMP_DUEL_MODE_B_STANDALONE
int main() {
    try {
        run_duel_mode_b_tests();
        return 0;
    } catch (const std::exception& exc) {
        std::fprintf(stderr, "duel_mode_b: FAIL: %s\n", exc.what());
        return 1;
    }
}
#endif
