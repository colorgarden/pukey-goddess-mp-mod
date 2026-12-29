#include "duel_rules.hpp"

#include "duel_cards.hpp"
#include "duel_catalog.hpp"
#include "effect_ops.hpp"

#include <algorithm>
#include <limits>
#include <vector>

namespace pgmp::pvp {

namespace {

constexpr int32_t kFemmesPenalty = 10;

bool active_rule_flags(const DuelState& state, bool (&flags)[17]) {
    for (uint32_t rule_id : state.active_rules) {
        if (rule_id >= 1u && rule_id <= 16u) {
            flags[rule_id] = true;
        }
    }
    bool any = false;
    for (int i = 1; i <= 16; ++i) {
        any = any || flags[i];
    }
    return any;
}

bool has_rule(const DuelState& state, uint32_t rule_id) {
    return std::find(state.active_rules.begin(), state.active_rules.end(), rule_id) !=
           state.active_rules.end();
}

void refresh_alcohol_state(SeatState& seat) {
    seat.drinker.alcohol_state =
        classify_alcohol_state(seat.drinker.alcohol_current, seat.drinker.alcohol_max);
}

void mix_drink_into_pool(DuelState& state, uint32_t drink_id, int32_t degree) {
    const DrinkDef* def = catalog::find_drink(drink_id);
    if (def == nullptr) {
        return;
    }
    int index = -1;
    for (int i = 0; i < 3; ++i) {
        if (state.board[static_cast<size_t>(i)].drink_id == drink_id &&
            !state.board[static_cast<size_t>(i)].destroyed) {
            index = i;
            break;
        }
    }
    if (index < 0) {
        for (int i = 0; i < 3; ++i) {
            if (state.board[static_cast<size_t>(i)].drink_id == 0u ||
                state.board[static_cast<size_t>(i)].destroyed) {
                index = i;
                break;
            }
        }
    }
    if (index < 0) {
        index = 2; // deterministic replacement of the last shared slot
    }
    GlassState fresh;
    fresh.slot = static_cast<uint8_t>(index);
    fresh.drink_id = drink_id;
    fresh.base_alcohol =
        static_cast<int16_t>(effect_ops::clamp_glass_alcohol(degree));
    fresh.final_alcohol = fresh.base_alcohol;
    fresh.multiplier = 1;
    fresh.opened_by_mask = 0u;
    fresh.selected_by_mask = 0u;
    fresh.destroyed = false;
    fresh.blessed_count = 0u;
    state.board[static_cast<size_t>(index)] = fresh;
    if (static_cast<size_t>(index) < state.dish_drink_ids.size()) {
        state.dish_drink_ids[static_cast<size_t>(index)] = drink_id;
    }
    effect_ops::recompute_glass_final_alcohol(state, static_cast<size_t>(index));
}

void apply_astarquila(DuelState& state, std::vector<DuelEvent>& out_events) {
    int32_t degree = 0;
    if (state.mode == PvpMode::ModeA_Symmetric) {
        for (size_t i = 0; i < state.seats.size(); ++i) {
            SeatState& seat = state.seats[i];
            seat.drinker.alcohol_current =
                effect_ops::clamp_alcohol_nonnegative(seat.drinker.alcohol_current / 2);
            refresh_alcohol_state(seat);
        }
        degree = std::max(state.seats[0].drinker.alcohol_current,
                          state.seats[1].drinker.alcohol_current);
    } else {
        SeatState& client = state.seats[1];
        client.drinker.alcohol_current =
            effect_ops::clamp_alcohol_nonnegative(client.drinker.alcohol_current / 2);
        refresh_alcohol_state(client);
        degree = client.drinker.alcohol_current;
    }
    mix_drink_into_pool(state, 120u, degree);
    effect_ops::append_event(state, out_events, effect_ops::event_kind::RuleEffect,
                             SeatId::Host, SeatId::Host, 5, degree, 0);
}

void apply_chaos_trick(DuelState& state, std::vector<DuelEvent>& out_events) {
    for (size_t i = 0; i < state.seats.size(); ++i) {
        effect_ops::replace_hand_random(state.seats[i], state.rng, {101u, 201u});
        effect_ops::append_event(state, out_events, effect_ops::event_kind::RuleEffect,
                                 static_cast<SeatId>(i), static_cast<SeatId>(i), 6,
                                 static_cast<int64_t>(i), 0);
    }
}

void apply_hangover(DuelState& state, std::vector<DuelEvent>& out_events) {
    for (size_t i = 0; i < state.seats.size(); ++i) {
        SeatState& seat = state.seats[i];
        std::vector<size_t> candidates;
        for (size_t j = 0; j < seat.hand.size(); ++j) {
            const CardDef* def = catalog::find_card(seat.hand[j].card_id);
            if (def != nullptr && !def->is_status && def->pool != CardPool::Status) {
                candidates.push_back(j);
            }
        }
        if (candidates.empty()) {
            continue;
        }
        const size_t pick = static_cast<size_t>(state.rng.uniform_int(
            RngStreamId::RandomTarget, 0, static_cast<int64_t>(candidates.size() - 1)));
        CardInstance& card = seat.hand[candidates[pick]];
        card.card_id = 201u;
        card.sealed = false;
        card.face_down = false;
        card.remaining_turns = 2u;
        effect_ops::recompute_active_status_offset(seat);
        effect_ops::append_event(state, out_events, effect_ops::event_kind::RuleEffect,
                                 static_cast<SeatId>(i), static_cast<SeatId>(i), 13,
                                 static_cast<int64_t>(card.instance_id),
                                 static_cast<int64_t>(card.rank));
    }
}

void apply_limit(DuelState& state, std::vector<DuelEvent>& out_events) {
    for (SeatState& seat : state.seats) {
        seat.locked_card_id_this_turn = 0u;
    }
    if (!has_rule(state, 10u)) {
        return;
    }
    for (size_t i = 0; i < state.seats.size(); ++i) {
        SeatState& seat = state.seats[i];
        std::vector<uint32_t> ids;
        for (const CardInstance& card : seat.hand) {
            const CardDef* def = catalog::find_card(card.card_id);
            if (def == nullptr || def->is_status || def->pool == CardPool::Status) {
                continue;
            }
            if (std::find(ids.begin(), ids.end(), card.card_id) == ids.end()) {
                ids.push_back(card.card_id);
            }
        }
        if (ids.empty()) {
            for (uint32_t card_id : seat.unlocked_card_ids) {
                const CardDef* def = catalog::find_card(card_id);
                if (def == nullptr || def->is_status || def->pool == CardPool::Status) {
                    continue;
                }
                if (std::find(ids.begin(), ids.end(), card_id) == ids.end()) {
                    ids.push_back(card_id);
                }
            }
        }
        if (ids.empty()) {
            continue;
        }
        const size_t pick = static_cast<size_t>(state.rng.uniform_int(
            RngStreamId::RandomTarget, 0, static_cast<int64_t>(ids.size() - 1)));
        seat.locked_card_id_this_turn = ids[pick];
        effect_ops::append_event(state, out_events, effect_ops::event_kind::RuleEffect,
                                 static_cast<SeatId>(i), static_cast<SeatId>(i), 10,
                                 static_cast<int64_t>(ids[pick]), 0);
    }
}

void apply_prohibition(DuelState& state, std::vector<DuelEvent>& out_events) {
    for (size_t i = 0; i < state.seats.size(); ++i) {
        SeatState& seat = state.seats[i];
        std::vector<size_t> active;
        for (size_t j = 0; j < seat.hand.size(); ++j) {
            const CardDef* def = catalog::find_card(seat.hand[j].card_id);
            if (def != nullptr && !def->is_status && def->pool != CardPool::Status) {
                active.push_back(j);
            }
        }
        if (active.empty()) {
            for (size_t j = 0; j < seat.hand.size(); ++j) {
                active.push_back(j);
            }
        }
        if (active.empty()) {
            continue;
        }
        const size_t pick = static_cast<size_t>(state.rng.uniform_int(
            RngStreamId::RandomTarget, 0, static_cast<int64_t>(active.size() - 1)));
        CardInstance& card = seat.hand[active[pick]];
        card.sealed = true;
        effect_ops::append_event(state, out_events, effect_ops::event_kind::RuleEffect,
                                 static_cast<SeatId>(i), static_cast<SeatId>(i), 16,
                                 static_cast<int64_t>(card.instance_id), 0);
    }
}

void penalize_alcohol_max(SeatState& seat) {
    seat.drinker.alcohol_max = std::max(1, seat.drinker.alcohol_max - kFemmesPenalty);
    refresh_alcohol_state(seat);
}

} // namespace

int32_t DefaultEffectExecutor::effective_card_required_alcohol(const DuelState& state,
                                                               SeatId seat,
                                                               const CardInstance& card) const {
    return card_exec::effective_card_required_alcohol(state, seat, card);
}

TrickDenyReason DefaultEffectExecutor::can_play_card(const DuelState& state,
                                                     const CardPlayRequest& req) const {
    return card_exec::can_play_card(state, req);
}

CardPlayResult DefaultEffectExecutor::execute_card(DuelState& state,
                                                   const CardPlayRequest& req,
                                                   std::vector<DuelEvent>& out_events) {
    return card_exec::execute_card(state, req, out_events);
}

RuleEvaluationSummary DefaultEffectExecutor::evaluate_active_rules(const DuelState& state) const {
    RuleEvaluationSummary summary;
    bool flags[17] = {};
    active_rule_flags(state, flags);
    if (flags[1]) {
        summary.coin_gain_mult *= 2;
        summary.coin_used_mult *= 2;
        summary.glass_alcohol_mult *= 2;
        summary.fam_gauge_mult *= 2;
    }
    if (flags[2]) {
        summary.coin_gain_mult *= 3;
        summary.coin_used_mult *= 3;
        summary.glass_alcohol_mult *= 3;
        summary.force_next_turn_rule_trigger = true;
    }
    summary.bottle_mix_water = flags[3];
    summary.bottle_mix_hellspiritus = flags[4];
    summary.bottle_mix_astarquila = flags[5];
    summary.bottle_pool_strong_only = flags[7];
    if (flags[8]) {
        summary.brain_fog_req_bonus += 20;
    }
    summary.bottle_pool_armageddon = flags[9];
    summary.overkill_only_active = flags[12];
    if (flags[15]) {
        summary.trick_tax_cost = 20 * summary.coin_used_mult;
    }
    return summary;
}

void DefaultEffectExecutor::on_round_rules_activated(DuelState& state,
                                                      std::vector<DuelEvent>& out_events) {
    RuleEvaluationSummary summary = evaluate_active_rules(state);
    state.coin_gain_mult = summary.coin_gain_mult;
    state.coin_used_mult = summary.coin_used_mult;
    state.glass_alcohol_mult = summary.glass_alcohol_mult;
    state.fam_gauge_mult = summary.fam_gauge_mult;
    state.trick_tax_cost = summary.trick_tax_cost;
    state.brain_fog_req_bonus = summary.brain_fog_req_bonus;
    for (size_t i = 0; i < state.board.size(); ++i) {
        if (!state.board[i].destroyed && state.board[i].drink_id != 0u) {
            effect_ops::recompute_glass_final_alcohol(state, i);
        }
    }
    bool flags[17] = {};
    active_rule_flags(state, flags);
    for (int i = 1; i <= 16; ++i) {
        if (flags[i]) {
            effect_ops::append_event(state, out_events, effect_ops::event_kind::RuleActivated,
                                     SeatId::Host, SeatId::Host, i, 0, 0);
        }
    }
    if (flags[5]) {
        apply_astarquila(state, out_events);
    }
    if (flags[3]) {
        mix_drink_into_pool(state, 30u, -3);
        effect_ops::append_event(state, out_events, effect_ops::event_kind::RuleEffect,
                                 SeatId::Host, SeatId::Host, 3, -3, 0);
    }
    if (flags[4]) {
        mix_drink_into_pool(state, 40u, 9);
        effect_ops::append_event(state, out_events, effect_ops::event_kind::RuleEffect,
                                 SeatId::Host, SeatId::Host, 4, 9, 0);
    }
    if (flags[6]) {
        apply_chaos_trick(state, out_events);
    }
    if (flags[13]) {
        apply_hangover(state, out_events);
    }
    apply_limit(state, out_events);
    if (flags[16]) {
        apply_prohibition(state, out_events);
    }
}

DrinkResolutionAdjustments DefaultEffectExecutor::compute_drink_adjustments(
    const DuelState& state, SeatId drinker_seat) const {
    DrinkResolutionAdjustments adjustments =
        card_exec::compute_status_adjustments(state, drinker_seat);
    const bool symmetrical = state.mode == PvpMode::ModeA_Symmetric;
    if (has_rule(state, 11u) && (symmetrical || drinker_seat == SeatId::Client)) {
        adjustments.invert_alcohol = true;
    }
    if (has_rule(state, 12u) && (symmetrical || drinker_seat == SeatId::Client)) {
        adjustments.overkill_only_finish = true;
        adjustments.overkill_reset_below_max = 6;
    }
    const SeatState& seat = state.seats[static_cast<size_t>(drinker_seat)];
    if (card_exec::has_halve_two_glass_gain(seat)) {
        adjustments.halve_two_glass_gain = true;
    }
    return adjustments;
}

void DefaultEffectExecutor::on_post_drink_rules(DuelState& state,
                                                int32_t host_drank_degree,
                                                int32_t client_drank_degree,
                                                std::vector<DuelEvent>& out_events) {
    if (!has_rule(state, 14u)) {
        return;
    }
    if (state.mode == PvpMode::ModeA_Symmetric) {
        SeatId penalized = SeatId::Host;
        bool apply = false;
        if (host_drank_degree < client_drank_degree) {
            penalized = SeatId::Host;
            apply = true;
        } else if (client_drank_degree < host_drank_degree) {
            penalized = SeatId::Client;
            apply = true;
        }
        if (!apply) {
            return;
        }
        SeatState& seat = state.seats[static_cast<size_t>(penalized)];
        penalize_alcohol_max(seat);
        effect_ops::append_event(state, out_events,
                                 effect_ops::event_kind::PostDrinkPenalty, SeatId::Host,
                                 penalized, 14, seat.drinker.alcohol_max,
                                 penalized == SeatId::Host ? host_drank_degree
                                                           : client_drank_degree);
    } else {
        if (host_drank_degree > client_drank_degree) {
            return;
        }
        SeatState& host = state.seats[0];
        penalize_alcohol_max(host);
        effect_ops::append_event(state, out_events,
                                 effect_ops::event_kind::PostDrinkPenalty, SeatId::Host,
                                 SeatId::Host, 14, host.drinker.alcohol_max,
                                 host_drank_degree);
    }
}

uint32_t DefaultEffectExecutor::pick_rule_candidate(DuelState& state,
                                                    SeatId triggering_seat,
                                                    uint32_t exclude_rule_id) {
    (void)triggering_seat;
    std::vector<uint32_t> eligible;
    for (size_t i = 0; i < catalog::rule_count(); ++i) {
        const RuleDef& rule = catalog::rules()[i];
        if (rule.id == exclude_rule_id) {
            continue;
        }
        if (std::find(state.active_rules.begin(), state.active_rules.end(), rule.id) !=
            state.active_rules.end()) {
            continue;
        }
        eligible.push_back(rule.id);
    }
    if (eligible.empty()) {
        return 0u;
    }
    const size_t pick = static_cast<size_t>(state.rng.uniform_int(
        RngStreamId::RuleCandidate, 0, static_cast<int64_t>(eligible.size() - 1)));
    return eligible[pick];
}

bool DefaultEffectExecutor::can_cast_paid_fam_rule(const DuelState& state,
                                                   SeatId caster,
                                                   uint32_t rule_id,
                                                   int32_t* out_cost) const {
    if (out_cost != nullptr) {
        *out_cost = 0;
    }
    const RuleDef* rule = catalog::find_rule(rule_id);
    if (rule == nullptr) {
        return false;
    }
    const int64_t mult =
        state.coin_used_mult > 0 ? static_cast<int64_t>(state.coin_used_mult) : 0;
    const int64_t cost64 = static_cast<int64_t>(rule->cost) * mult;
    const int32_t cost = cost64 > std::numeric_limits<int32_t>::max()
                             ? std::numeric_limits<int32_t>::max()
                             : static_cast<int32_t>(cost64);
    if (out_cost != nullptr) {
        *out_cost = cost;
    }
    const SeatState& seat = state.seats[static_cast<size_t>(caster)];
    if (!seat.cap.can_cast_paid_fam_rule) {
        return false;
    }
    return static_cast<int64_t>(seat.coins) >= cost64;
}

bool DefaultEffectExecutor::cast_paid_fam_rule(DuelState& state,
                                               SeatId caster,
                                               uint32_t rule_id,
                                               std::vector<DuelEvent>& out_events) {
    int32_t cost = 0;
    if (!can_cast_paid_fam_rule(state, caster, rule_id, &cost)) {
        return false;
    }
    SeatState& seat = state.seats[static_cast<size_t>(caster)];
    if (!effect_ops::deduct_coins(seat, cost)) {
        return false;
    }
    state.queued_rule_proposals.push_back(rule_id);
    effect_ops::append_event(state, out_events, effect_ops::event_kind::PaidFamRuleCast,
                             caster, caster, static_cast<int64_t>(rule_id), cost,
                             static_cast<int64_t>(seat.coins));
    return true;
}

} // namespace pgmp::pvp
