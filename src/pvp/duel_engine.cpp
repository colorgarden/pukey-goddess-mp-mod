// allow: SIZE_OK — cohesive deterministic DuelEngine phase state machine
#include "duel_engine.hpp"

#include "duel_catalog.hpp"
#include "duel_hash.hpp"
#include "effect_ops.hpp"

#include <algorithm>
#include <array>

namespace pgmp::pvp {

namespace {

constexpr uint32_t kDecDish = 1;
constexpr uint32_t kDecCard = 2;
constexpr uint32_t kDecGlass = 3;
constexpr uint32_t kDecRule = 4;

int8_t& commit_slot_ref(DuelState& state, SeatId seat) {
    return seat == SeatId::Host ? state.glass_commit_seat0 : state.glass_commit_seat1;
}

int8_t commit_slot_val(const DuelState& state, SeatId seat) {
    return seat == SeatId::Host ? state.glass_commit_seat0 : state.glass_commit_seat1;
}

void clear_board_glasses(DuelState& state) {
    for (size_t i = 0; i < state.board.size(); ++i) {
        GlassState g{};
        g.slot = static_cast<uint8_t>(i);
        g.multiplier = 1;
        state.board[i] = g;
    }
    state.dish_drink_ids = {0u, 0u, 0u};
}

} // namespace

DuelEngine::DuelEngine(IEffectExecutor* effects) : effects_(effects) {}

void DuelEngine::reset_transient_round_state() {
    pick_mods_[0] = RoundPickModifiers{};
    pick_mods_[1] = RoundPickModifiers{};
    last_round_drunk_ids_[0].clear();
    last_round_drunk_ids_[1].clear();
}

RuleEvaluationSummary DuelEngine::evaluate_rules(const DuelState& state) const {
    if (effects_ != nullptr) {
        return effects_->evaluate_active_rules(state);
    }
    RuleEvaluationSummary neutral{};
    for (uint32_t id : state.active_rules) {
        if (id == 12u) {
            neutral.overkill_only_active = true;
        }
    }
    return neutral;
}

uint32_t DuelEngine::pick_rule_candidate(DuelState& state, SeatId seat, uint32_t exclude_id) {
    if (effects_ != nullptr) {
        return effects_->pick_rule_candidate(state, seat, exclude_id);
    }
    std::vector<uint32_t> eligible;
    for (size_t i = 0; i < catalog::rule_count(); ++i) {
        const uint32_t id = catalog::rules()[i].id;
        if (id == exclude_id) continue;
        if (std::find(state.active_rules.begin(), state.active_rules.end(), id) !=
            state.active_rules.end()) {
            continue;
        }
        eligible.push_back(id);
    }
    if (eligible.empty()) return 0u;
    const size_t idx = static_cast<size_t>(state.rng.uniform_int(
        RngStreamId::RuleCandidate, 0, static_cast<int64_t>(eligible.size() - 1)));
    return eligible[idx];
}

std::vector<uint32_t> DuelEngine::available_glass_slots(const DuelState& state,
                                                        int8_t excluded_slot) const {
    std::vector<uint32_t> slots;
    for (size_t i = 0; i < state.board.size(); ++i) {
        if (state.board[i].destroyed || state.board[i].drink_id == 0u) continue;
        if (static_cast<int8_t>(i) == excluded_slot) continue;
        slots.push_back(static_cast<uint32_t>(i));
    }
    return slots;
}

bool DuelEngine::start_match(DuelState& state,
                             uint64_t seed,
                             PvpMode mode,
                             std::vector<DuelEvent>& out_events) {
    out_events.clear();
    reset_transient_round_state();
    queued_proposal_seats_.clear();
    force_next_round_trigger_ = false;

    state.mode = mode;
    state.outcome = MatchOutcome::Ongoing;
    state.paused = false;
    state.round_number = 0;
    state.revision = 1;
    state.last_event_id = 0;
    state.rng.reseed(seed);
    state.active_rules.clear();
    state.pending_next_round_rules.clear();
    state.queued_rule_proposals.clear();
    state.active_rule_proposal_id = 0;
    state.pending_decision = PendingDecision{};

    for (size_t i = 0; i < 2; ++i) {
        SeatState& s = state.seats[i];
        s.seat = static_cast<SeatId>(i);
        s.cap = make_seat_capability(s.seat, mode);
        s.drinker.alcohol_current = 0;
        s.drinker.alcohol_previous = 0;
        s.drinker.total_tp = 0;
        s.drinker.total_alcohol_consumed = 0;
        s.drinker.busted = false;
        s.drinker.overkill = false;
        s.drinker.alcohol_state = AlcoholState::Small;
        s.drinker.last_drink_strong = false;
        s.cup_counter = 0;
        s.glasses_drunk_this_match = 0;
        s.hand.clear();
        s.discard_card_ids.clear();
        s.played_cards_this_round.clear();
        s.active_status_offset = 0;
        s.free_rerolls_used_this_turn = 0;
        s.rerolls_this_turn = 0;
        s.locked_card_id_this_turn = 0;
        engine_detail::ensure_default_seat_unlocks(s);
    }

    effect_ops::append_event(state, out_events, engine_event::MatchStarted, SeatId::Host,
                             SeatId::Client, static_cast<int64_t>(mode),
                             static_cast<int64_t>(seed), 0);

    engine_detail::grant_initial_hand_cards(state, SeatId::Host, out_events);
    engine_detail::grant_initial_hand_cards(state, SeatId::Client, out_events);

    state.round_number = 1;
    begin_round(state, out_events);
    return validate_invariants(state);
}

void DuelEngine::begin_round(DuelState& state, std::vector<DuelEvent>& events) {
    reset_transient_round_state();
    state.phase = DuelPhase::RoundPrepare;

    // Promote pending rules so accepted proposals activate NEXT round (never current).
    for (uint32_t rule_id : state.pending_next_round_rules) {
        engine_detail::insert_sorted_unique(state.active_rules, rule_id);
    }
    state.pending_next_round_rules.clear();
    clear_board_glasses(state);

    for (SeatState& s : state.seats) {
        s.free_rerolls_used_this_turn = 0;
        s.rerolls_this_turn = 0;
        s.played_cards_this_round.clear();
        s.locked_card_id_this_turn = 0;
        for (CardInstance& c : s.hand) {
            c.sealed = false;
        }
    }
    state.glass_commit_seat0 = -1;
    state.glass_commit_seat1 = -1;

    RuleEvaluationSummary summary = evaluate_rules(state);
    state.coin_gain_mult = summary.coin_gain_mult;
    state.coin_used_mult = summary.coin_used_mult;
    state.glass_alcohol_mult = summary.glass_alcohol_mult;
    state.fam_gauge_mult = summary.fam_gauge_mult;
    state.trick_tax_cost = summary.trick_tax_cost;
    state.brain_fog_req_bonus = summary.brain_fog_req_bonus;
    force_next_round_trigger_ = summary.force_next_turn_rule_trigger;

    if (effects_ != nullptr) {
        effects_->on_round_rules_activated(state, events);
    }
    // Re-draw dish bottles after rule activation (keeping Astaquila/Water/Hellspiritus mix).
    engine_detail::draw_dish_bottles(state, summary, events);
    effect_ops::append_event(state, events, engine_event::RoundPrepared, SeatId::Host, SeatId::Host,
                             static_cast<int64_t>(state.round_number),
                             static_cast<int64_t>(state.active_rules.size()), 0);

    state.phase = DuelPhase::CoinFlip;
    const int64_t flip = state.rng.uniform_int(RngStreamId::Coin, 0, 1);
    state.first_seat = flip == 0 ? SeatId::Host : SeatId::Client;
    effect_ops::append_event(state, events, engine_event::CoinFlipped, state.first_seat,
                             state.first_seat, flip, 0, 0);

    state.phase = DuelPhase::DishDecision;
    const SeatId owner = engine_detail::dish_decision_owner(state);
    engine_detail::set_pending_decision(state, owner, kDecDish, {0u, 1u});
}

void DuelEngine::enter_card_or_glass_phase(DuelState& state, std::vector<DuelEvent>& events) {
    const SeatId first = state.first_seat;
    const SeatId second = other_seat(first);
    if (state.seats[static_cast<size_t>(first)].cap.can_play_cards) {
        state.phase = DuelPhase::CardPhaseFirst;
        engine_detail::set_pending_decision(state, first, kDecCard, {0u, 1u});
        return;
    }
    if (state.seats[static_cast<size_t>(second)].cap.can_play_cards) {
        state.phase = DuelPhase::CardPhaseSecond;
        engine_detail::set_pending_decision(state, second, kDecCard, {0u, 1u});
        return;
    }
    enter_glass_commit_phase(state, true, events);
}

void DuelEngine::enter_glass_commit_phase(DuelState& state,
                                          bool first_slot,
                                          std::vector<DuelEvent>& events) {
    const SeatId first = state.first_seat;
    const SeatId second = other_seat(first);
    if (first_slot) {
        if (pick_mods_[static_cast<size_t>(first)].skip_pick) {
            commit_slot_ref(state, first) = -1;
            enter_glass_commit_phase(state, false, events);
            return;
        }
        const auto opts = available_glass_slots(state, -1);
        if (opts.empty()) {
            resolve_glass_reveal_and_drink(state, events);
            return;
        }
        state.phase = DuelPhase::GlassCommitFirst;
        engine_detail::set_pending_decision(state, first, kDecGlass, opts);
        return;
    }

    if (pick_mods_[static_cast<size_t>(second)].skip_pick) {
        commit_slot_ref(state, second) = -1;
        resolve_glass_reveal_and_drink(state, events);
        return;
    }
    const int8_t first_pick = commit_slot_val(state, first);
    const auto opts = available_glass_slots(state, first_pick);
    if (opts.empty()) {
        resolve_glass_reveal_and_drink(state, events);
        return;
    }
    state.phase = DuelPhase::GlassCommitSecond;
    engine_detail::set_pending_decision(state, second, kDecGlass, opts);
}

void DuelEngine::resolve_glass_reveal_and_drink(DuelState& state, std::vector<DuelEvent>& events) {
    state.phase = DuelPhase::GlassReveal;
    std::array<std::vector<uint8_t>, 2> picked_slots;

    const SeatId order[2] = {state.first_seat, other_seat(state.first_seat)};
    for (SeatId seat : order) {
        const size_t idx = static_cast<size_t>(seat);
        if (pick_mods_[idx].skip_pick) continue;
        const int8_t primary = commit_slot_val(state, seat);
        if (primary >= 0 && primary <= 2 && !state.board[static_cast<size_t>(primary)].destroyed) {
            picked_slots[idx].push_back(static_cast<uint8_t>(primary));
            state.board[static_cast<size_t>(primary)].selected_by_mask |=
                static_cast<uint8_t>(1u << idx);
        }
    }
    // Second glass for DoubleFist / MadnessBell (auto-selects remaining unclaimed glass).
    for (SeatId seat : order) {
        const size_t idx = static_cast<size_t>(seat);
        if (pick_mods_[idx].skip_pick || pick_mods_[idx].glass_picks < 2) continue;
        for (uint8_t s = 0; s < 3; ++s) {
            if (state.board[s].destroyed || state.board[s].drink_id == 0u) continue;
            if (state.board[s].selected_by_mask == 0u) {
                picked_slots[idx].push_back(s);
                state.board[s].selected_by_mask |= static_cast<uint8_t>(1u << idx);
                break;
            }
        }
    }

    effect_ops::append_event(state, events, engine_event::GlassesRevealed, SeatId::Host,
                             SeatId::Client, state.glass_commit_seat0, state.glass_commit_seat1, 0);

    state.phase = DuelPhase::DrinkResolve;
    const RuleEvaluationSummary summary = evaluate_rules(state);

    std::array<int32_t, 2> raw_delta = {0, 0};
    std::array<int32_t, 2> raw_tp = {0, 0};
    std::array<int32_t, 2> raw_degree_for_compare = {0, 0};
    std::array<DrinkResolutionAdjustments, 2> adj{};

    for (size_t i = 0; i < 2; ++i) {
        const SeatId seat = static_cast<SeatId>(i);
        if (effects_ != nullptr) {
            adj[i] = effects_->compute_drink_adjustments(state, seat);
        } else {
            adj[i].overkill_only_finish = summary.overkill_only_active;
            adj[i].extra_alcohol_delta = state.seats[i].active_status_offset;
        }
        if (pick_mods_[i].halve_two_glass) {
            adj[i].halve_two_glass_gain = true;
        }

        last_round_drunk_ids_[i].clear();
        int32_t sum_alc = 0;
        int32_t sum_tp = 0;
        for (uint8_t slot : picked_slots[i]) {
            effect_ops::recompute_glass_final_alcohol(state, slot);
            const GlassState& g = state.board[slot];
            const DrinkDef* def = catalog::find_drink(g.drink_id);
            int32_t cup_alc = static_cast<int32_t>(g.final_alcohol) + adj[i].extra_alcohol_delta;
            if (adj[i].invert_alcohol) {
                cup_alc = -cup_alc;
            }
            sum_alc += cup_alc;
            if (def != nullptr) {
                sum_tp += static_cast<int32_t>(def->tp);
            }
            last_round_drunk_ids_[i].push_back(g.drink_id);
        }
        if (adj[i].halve_two_glass_gain && picked_slots[i].size() >= 2 && sum_alc > 0) {
            sum_alc /= 2;
        }
        raw_delta[i] = sum_alc;
        raw_tp[i] = sum_tp;
        raw_degree_for_compare[i] = sum_alc;
    }

    // PukeyKiss: transfer turn alcohol gain to opponent.
    std::array<int32_t, 2> applied_delta = raw_delta;
    for (size_t i = 0; i < 2; ++i) {
        if (pick_mods_[i].transfer_to_opponent && raw_delta[i] > 0) {
            applied_delta[1 - i] += raw_delta[i];
            applied_delta[i] -= raw_delta[i];
        }
    }

    for (size_t i = 0; i < 2; ++i) {
        SeatState& s = state.seats[i];
        const int32_t delta = applied_delta[i];
        s.drinker.alcohol_previous = s.drinker.alcohol_current;
        s.drinker.alcohol_current = std::max(0, s.drinker.alcohol_current + delta);
        if (delta > 0) {
            s.drinker.total_alcohol_consumed += delta;
        }
        const int32_t next_tp = static_cast<int32_t>(s.drinker.total_tp) + raw_tp[i];
        s.drinker.total_tp = static_cast<uint8_t>(std::clamp(next_tp, 0, static_cast<int32_t>(kMaxTotalTp)));
        s.drinker.alcohol_state =
            classify_alcohol_state(s.drinker.alcohol_current, s.drinker.alcohol_max);
        s.drinker.last_drink_strong = is_strong_drink_delta(delta);

        const uint32_t cups = static_cast<uint32_t>(picked_slots[i].size());
        s.glasses_drunk_this_match += cups;
        s.cup_counter += cups * static_cast<uint32_t>(std::max(1, state.fam_gauge_mult));

        effect_ops::append_event(state, events, engine_event::Drank, s.seat, s.seat, delta,
                                 s.drinker.alcohol_current, s.drinker.total_tp);

        if (s.drinker.alcohol_max > 0 && s.drinker.alcohol_current >= s.drinker.alcohol_max) {
            const bool is_overkill = s.drinker.alcohol_current >= s.drinker.alcohol_max + 10;
            if (adj[i].overkill_only_finish && !is_overkill) {
                s.drinker.alcohol_current =
                    std::max(0, s.drinker.alcohol_max - adj[i].overkill_reset_below_max);
                s.drinker.alcohol_state =
                    classify_alcohol_state(s.drinker.alcohol_current, s.drinker.alcohol_max);
                s.drinker.busted = false;
                s.drinker.overkill = false;
                effect_ops::append_event(state, events, engine_event::LastCallReset, s.seat, s.seat,
                                         s.drinker.alcohol_current, s.drinker.alcohol_max, 0);
            } else {
                s.drinker.busted = true;
                s.drinker.overkill = is_overkill;
                effect_ops::append_event(state, events, engine_event::Busted, s.seat, s.seat,
                                         s.drinker.alcohol_current, is_overkill ? 1 : 0, 0);
            }
        }
    }

    if (effects_ != nullptr) {
        effects_->on_post_drink_rules(state, raw_degree_for_compare[0], raw_degree_for_compare[1],
                                      events);
    }

    // Round coin reward for player-kit seats.
    int32_t special_count = 0;
    for (const GlassState& g : state.board) {
        const DrinkDef* def = catalog::find_drink(g.drink_id);
        if (def != nullptr && def->is_special) ++special_count;
    }
    const int32_t round_coins = (10 + 10 * special_count) * std::max(1, state.coin_gain_mult);
    for (SeatState& s : state.seats) {
        if (s.cap.has_player_kit) {
            s.coins += round_coins;
        }
    }

    advance_after_drink_resolve(state, summary, events);
}

void DuelEngine::advance_after_drink_resolve(DuelState& state,
                                             const RuleEvaluationSummary& summary,
                                             std::vector<DuelEvent>& events) {
    const bool host_bust = state.seats[0].drinker.busted;
    const bool client_bust = state.seats[1].drinker.busted;
    if (host_bust || client_bust) {
        if (host_bust && client_bust) {
            state.outcome = MatchOutcome::Draw;
        } else if (host_bust) {
            state.outcome = MatchOutcome::ClientWin;
        } else {
            state.outcome = MatchOutcome::HostWin;
        }
        state.phase = DuelPhase::MatchEnd;
        state.pending_decision = PendingDecision{};
        effect_ops::append_event(state, events, engine_event::MatchEnded, SeatId::Host,
                                 SeatId::Client, static_cast<int64_t>(state.outcome),
                                 state.seats[0].drinker.alcohol_current,
                                 state.seats[1].drinker.alcohol_current);
        return;
    }

    // Check per-seat 3-cup counters in initiative order (+ Triple force trigger).
    const SeatId order[2] = {state.first_seat, other_seat(state.first_seat)};
    for (SeatId seat : order) {
        SeatState& s = state.seats[static_cast<size_t>(seat)];
        while (s.cup_counter >= 3u) {
            s.cup_counter -= 3u;
            const uint32_t cand = pick_rule_candidate(state, seat, 0u);
            if (cand != 0u) {
                state.queued_rule_proposals.push_back(cand);
                queued_proposal_seats_.push_back(seat);
            }
        }
    }
    if (summary.force_next_turn_rule_trigger || force_next_round_trigger_) {
        force_next_round_trigger_ = false;
        const uint32_t cand = pick_rule_candidate(state, state.first_seat, 0u);
        if (cand != 0u) {
            state.queued_rule_proposals.push_back(cand);
            queued_proposal_seats_.push_back(state.first_seat);
        }
    }

    start_next_rule_proposal_or_end_round(state, events);
}

void DuelEngine::start_next_rule_proposal_or_end_round(DuelState& state,
                                                       std::vector<DuelEvent>& events) {
    if (state.queued_rule_proposals.empty()) {
        state.active_rule_proposal_id = 0u;
        finish_round_and_start_next(state, events);
        return;
    }

    const uint32_t next_rule = state.queued_rule_proposals.front();
    state.queued_rule_proposals.erase(state.queued_rule_proposals.begin());
    SeatId triggering = state.first_seat;
    if (!queued_proposal_seats_.empty()) {
        triggering = queued_proposal_seats_.front();
        queued_proposal_seats_.erase(queued_proposal_seats_.begin());
    }

    state.active_rule_proposal_id = next_rule;
    state.active_rule_proposal_seat = engine_detail::rule_proposal_owner(state, triggering);
    state.phase = DuelPhase::RuleProposal;
    engine_detail::set_pending_decision(state, state.active_rule_proposal_seat, kDecRule, {0u, 1u});
    effect_ops::append_event(state, events, engine_event::RuleProposed,
                             state.active_rule_proposal_seat, triggering,
                             static_cast<int64_t>(next_rule), 0, 0);
}

void DuelEngine::finish_round_and_start_next(DuelState& state, std::vector<DuelEvent>& events) {
    state.phase = DuelPhase::RoundEnd;
    // Clear all board glasses including unused third glass.
    clear_board_glasses(state);

    // Decrement status card durations and draw new cards for drunk glasses.
    for (size_t i = 0; i < 2; ++i) {
        SeatState& s = state.seats[i];
        std::vector<CardInstance> kept;
        kept.reserve(s.hand.size());
        for (CardInstance c : s.hand) {
            if (c.remaining_turns > 0u) {
                --c.remaining_turns;
                if (c.remaining_turns == 0u) {
                    continue;
                }
            }
            kept.push_back(c);
        }
        s.hand = std::move(kept);
        effect_ops::recompute_active_status_offset(s);
        engine_detail::draw_cards_for_seat(state, static_cast<SeatId>(i), last_round_drunk_ids_[i],
                                           events);
    }

    state.round_number += 1u;
    begin_round(state, events);
}

TransitionResult DuelEngine::submit_intent(DuelState& state, const DuelIntent& intent) {
    TransitionResult result{};
    auto reject = [&](const std::string& reason) {
        result.accepted = false;
        result.reject_reason = reason;
        result.new_revision = state.revision;
        result.state_hash = compute_duel_hash(state);
        return result;
    };

    if (state.paused) return reject("match is paused");
    if (state.outcome != MatchOutcome::Ongoing) return reject("match already ended");
    if (intent.expected_revision != state.revision) return reject("revision mismatch");

    // Transactional backup so rejected intents never mutate state or RNG cursors.
    const DuelState backup_state = state;
    const auto backup_mods = pick_mods_;
    const auto backup_drunk = last_round_drunk_ids_;
    const auto backup_seats = queued_proposal_seats_;
    const bool backup_force = force_next_round_trigger_;

    auto rollback = [&](const std::string& reason) {
        state = backup_state;
        pick_mods_ = backup_mods;
        last_round_drunk_ids_ = backup_drunk;
        queued_proposal_seats_ = backup_seats;
        force_next_round_trigger_ = backup_force;
        return reject(reason);
    };

    std::vector<DuelEvent> events;
    const size_t seat_idx = static_cast<size_t>(intent.seat);
    SeatState& actor = state.seats[seat_idx];

    if (intent.kind == DuelIntentKind::AbortMatch) {
        state.outcome = MatchOutcome::Aborted;
        state.phase = DuelPhase::MatchEnd;
        state.pending_decision = PendingDecision{};
        state.revision += 1u;
        effect_ops::append_event(state, events, engine_event::MatchAborted, intent.seat,
                                 other_seat(intent.seat), intent.arg0, 0, 0);
    } else if (intent.kind == DuelIntentKind::CastPaidFamRule) {
        const bool phase_ok = state.phase == DuelPhase::DishDecision ||
                              state.phase == DuelPhase::CardPhaseFirst ||
                              state.phase == DuelPhase::CardPhaseSecond ||
                              state.phase == DuelPhase::GlassCommitFirst ||
                              state.phase == DuelPhase::GlassCommitSecond;
        if (!phase_ok) return rollback("paid fam rule not allowed in this phase");
        if (!actor.cap.can_cast_paid_fam_rule) return rollback("seat cannot cast paid fam rule");
        const uint32_t rule_id = static_cast<uint32_t>(intent.arg0);
        bool ok = false;
        if (effects_ != nullptr) {
            ok = effects_->cast_paid_fam_rule(state, intent.seat, rule_id, events);
        } else {
            const RuleDef* def = catalog::find_rule(rule_id);
            const int32_t cost =
                def != nullptr ? static_cast<int32_t>(def->cost) * std::max(1, state.coin_used_mult)
                               : 0;
            if (def != nullptr && actor.coins >= cost) {
                actor.coins -= cost;
                state.queued_rule_proposals.push_back(rule_id);
                ok = true;
            }
        }
        if (!ok) return rollback("paid fam rule rejected");
        queued_proposal_seats_.push_back(intent.seat);
        state.revision += 1u;
    } else if (state.phase == DuelPhase::DishDecision) {
        if (intent.seat != state.pending_decision.seat) return rollback("wrong seat for dish");
        if (intent.kind == DuelIntentKind::AcceptDish) {
            const RuleEvaluationSummary summary = evaluate_rules(state);
            engine_detail::populate_and_shuffle_board(state, summary, events);
            effect_ops::append_event(state, events, engine_event::DishAccepted, intent.seat,
                                     intent.seat, 0, 0, 0);
            enter_card_or_glass_phase(state, events);
            state.revision += 1u;
        } else if (intent.kind == DuelIntentKind::RerollDish) {
            if (!actor.cap.can_reroll_dish) return rollback("seat cannot reroll dish");
            int32_t cost = 0;
            if (actor.free_rerolls_used_this_turn == 0u) {
                actor.free_rerolls_used_this_turn = 1u;
            } else {
                cost = 20 * std::max(1, state.coin_used_mult);
                if (actor.coins < cost) return rollback("insufficient coins for dish reroll");
                actor.coins -= cost;
            }
            actor.rerolls_this_turn += 1u;
            const RuleEvaluationSummary summary = evaluate_rules(state);
            engine_detail::draw_dish_bottles(state, summary, events);
            effect_ops::append_event(state, events, engine_event::DishRerolled, intent.seat,
                                     intent.seat, cost, actor.rerolls_this_turn, 0);
            engine_detail::set_pending_decision(state, intent.seat, kDecDish, {0u, 1u});
            state.revision += 1u;
        } else {
            return rollback("invalid intent for DishDecision");
        }
    } else if (state.phase == DuelPhase::CardPhaseFirst ||
               state.phase == DuelPhase::CardPhaseSecond) {
        if (intent.seat != state.pending_decision.seat) return rollback("wrong seat for card phase");
        const bool is_first = (state.phase == DuelPhase::CardPhaseFirst);
        if (intent.kind == DuelIntentKind::PlayCard) {
            if (!actor.cap.can_play_cards) return rollback("seat cannot play cards");
            if (effects_ == nullptr) return rollback("no effect executor attached");
            CardPlayRequest req{};
            req.actor = intent.seat;
            req.instance_id = static_cast<uint32_t>(intent.arg0);
            req.target_glass = static_cast<int8_t>(intent.arg1);
            req.coin_choice = static_cast<uint8_t>(intent.arg2);
            const TrickDenyReason deny = effects_->can_play_card(state, req);
            if (deny != TrickDenyReason::None) return rollback("card play denied");
            const CardPlayResult cpr = effects_->execute_card(state, req, events);
            if (!cpr.accepted) return rollback("card execution failed");
            if (cpr.skips_actor_glass_pick) pick_mods_[seat_idx].skip_pick = true;
            if (cpr.actor_glass_picks > pick_mods_[seat_idx].glass_picks) {
                pick_mods_[seat_idx].glass_picks = cpr.actor_glass_picks;
            }
            const size_t opp_idx = 1u - seat_idx;
            if (cpr.opponent_glass_picks > pick_mods_[opp_idx].glass_picks) {
                pick_mods_[opp_idx].glass_picks = cpr.opponent_glass_picks;
            }
            if (cpr.transfer_turn_alcohol_to_opponent) {
                pick_mods_[seat_idx].transfer_to_opponent = true;
            }
            if (cpr.ends_card_phase) {
                effect_ops::append_event(state, events, engine_event::CardPhaseEnded, intent.seat,
                                         intent.seat, 1, 0, 0);
                const SeatId second = other_seat(state.first_seat);
                if (is_first && state.seats[static_cast<size_t>(second)].cap.can_play_cards) {
                    state.phase = DuelPhase::CardPhaseSecond;
                    engine_detail::set_pending_decision(state, second, kDecCard, {0u, 1u});
                } else {
                    enter_glass_commit_phase(state, true, events);
                }
            } else {
                engine_detail::set_pending_decision(state, intent.seat, kDecCard, {0u, 1u});
            }
            state.revision += 1u;
        } else if (intent.kind == DuelIntentKind::PassCardPhase) {
            effect_ops::append_event(state, events, engine_event::CardPhaseEnded, intent.seat,
                                     intent.seat, 0, 0, 0);
            const SeatId second = other_seat(state.first_seat);
            if (is_first && state.seats[static_cast<size_t>(second)].cap.can_play_cards) {
                state.phase = DuelPhase::CardPhaseSecond;
                engine_detail::set_pending_decision(state, second, kDecCard, {0u, 1u});
            } else {
                enter_glass_commit_phase(state, true, events);
            }
            state.revision += 1u;
        } else {
            return rollback("invalid intent for CardPhase");
        }
    } else if (state.phase == DuelPhase::GlassCommitFirst ||
               state.phase == DuelPhase::GlassCommitSecond) {
        if (intent.seat != state.pending_decision.seat) return rollback("wrong seat for glass pick");
        if (intent.kind != DuelIntentKind::CommitGlassPick) return rollback("expected glass commit");
        if (!actor.cap.can_pick_glass) return rollback("seat cannot pick glass");
        const int32_t slot = intent.arg0;
        if (slot < 0 || slot > 2) return rollback("glass slot out of range");
        if (state.board[static_cast<size_t>(slot)].destroyed ||
            state.board[static_cast<size_t>(slot)].drink_id == 0u) {
            return rollback("glass slot unavailable");
        }
        const bool is_first = (state.phase == DuelPhase::GlassCommitFirst);
        if (!is_first) {
            const int8_t first_pick = commit_slot_val(state, state.first_seat);
            if (slot == first_pick) return rollback("glass slot already claimed");
        }
        commit_slot_ref(state, intent.seat) = static_cast<int8_t>(slot);
        // Secret commit: do NOT expose slot index in public event or selected_by_mask yet.
        effect_ops::append_event(state, events, engine_event::GlassCommitted, intent.seat,
                                 intent.seat, 0, 0, 0);
        if (is_first) {
            enter_glass_commit_phase(state, false, events);
        } else {
            resolve_glass_reveal_and_drink(state, events);
        }
        state.revision += 1u;
    } else if (state.phase == DuelPhase::RuleProposal) {
        if (intent.seat != state.pending_decision.seat) return rollback("wrong seat for rule");
        if (!actor.cap.can_accept_or_change_rule) return rollback("seat cannot decide rule");
        if (intent.kind == DuelIntentKind::AcceptRuleProposal) {
            const uint32_t accepted_id = state.active_rule_proposal_id;
            if (accepted_id != 0u) {
                engine_detail::insert_sorted_unique(state.pending_next_round_rules, accepted_id);
                effect_ops::append_event(state, events, engine_event::RuleAccepted, intent.seat,
                                         intent.seat, static_cast<int64_t>(accepted_id), 0, 0);
            }
            start_next_rule_proposal_or_end_round(state, events);
            state.revision += 1u;
        } else if (intent.kind == DuelIntentKind::RerollRuleProposal) {
            const RuleDef* cur = catalog::find_rule(state.active_rule_proposal_id);
            if (cur == nullptr) return rollback("no active rule proposal");
            const int32_t cost =
                static_cast<int32_t>(cur->cost) * std::max(1, state.coin_used_mult);
            if (actor.coins < cost) return rollback("insufficient coins for rule reroll");
            actor.coins -= cost;
            const uint32_t replacement =
                pick_rule_candidate(state, intent.seat, state.active_rule_proposal_id);
            if (replacement == 0u) return rollback("no replacement rule available");
            const uint32_t prev = state.active_rule_proposal_id;
            state.active_rule_proposal_id = replacement;
            engine_detail::set_pending_decision(state, intent.seat, kDecRule, {0u, 1u});
            effect_ops::append_event(state, events, engine_event::RuleRerolled, intent.seat,
                                     intent.seat, static_cast<int64_t>(prev),
                                     static_cast<int64_t>(replacement), cost);
            state.revision += 1u;
        } else {
            return rollback("invalid intent for RuleProposal");
        }
    } else {
        return rollback("no intent accepted in current phase");
    }

    std::string inv_err;
    if (!validate_invariants(state, &inv_err)) {
        return rollback("invariant violation: " + inv_err);
    }

    result.accepted = true;
    result.new_revision = state.revision;
    result.state_hash = compute_duel_hash(state);
    result.events = std::move(events);
    return result;
}

} // namespace pgmp::pvp
