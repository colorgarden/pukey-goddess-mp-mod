// allow: SIZE_OK — cohesive Mode B policy router (validation, options, paid-rule wallet)
#include "duel_mode_b.hpp"

#include "duel_catalog.hpp"
#include "duel_hash.hpp"

#include <algorithm>
#include <limits>

namespace pgmp::pvp {

namespace {

bool reject(std::string* reason, const char* message) {
    if (reason != nullptr) {
        *reason = message;
    }
    return false;
}

int32_t scale_cost(int32_t base, int32_t mult) {
    const int64_t m = mult > 0 ? static_cast<int64_t>(mult) : 1;
    const int64_t value = static_cast<int64_t>(base) * m;
    if (value > std::numeric_limits<int32_t>::max()) {
        return std::numeric_limits<int32_t>::max();
    }
    return static_cast<int32_t>(value);
}

bool is_paid_rule_phase(DuelPhase phase) {
    return phase == DuelPhase::DishDecision || phase == DuelPhase::CardPhaseFirst ||
           phase == DuelPhase::CardPhaseSecond || phase == DuelPhase::GlassCommitFirst ||
           phase == DuelPhase::GlassCommitSecond;
}

bool is_glass_phase(DuelPhase phase) {
    return phase == DuelPhase::GlassCommitFirst || phase == DuelPhase::GlassCommitSecond;
}

void append_glass_options(const DuelState& state,
                          SeatId seat,
                          std::vector<ModeBDecisionOption>& out) {
    const bool can_pick = state.seats[static_cast<size_t>(seat)].cap.can_pick_glass;
    int8_t first_pick = -1;
    if (state.phase == DuelPhase::GlassCommitSecond) {
        first_pick = state.first_seat == SeatId::Host ? state.glass_commit_seat0
                                                      : state.glass_commit_seat1;
    }
    for (uint32_t raw_slot : state.pending_decision.option_ids) {
        if (raw_slot >= state.board.size()) {
            continue;
        }
        const size_t slot = static_cast<size_t>(raw_slot);
        const GlassState& glass = state.board[slot];
        if (glass.destroyed || glass.drink_id == 0u) {
            continue;
        }
        if (first_pick >= 0 && static_cast<int8_t>(slot) == first_pick) {
            continue;
        }
        ModeBDecisionOption option;
        option.kind = ModeBOptionKind::GlassPick;
        option.option_id = static_cast<int32_t>(raw_slot);
        option.cost = 0;
        option.enabled = can_pick;
        out.push_back(option);
    }
}

} // namespace

ModeBPolicy::ModeBPolicy(IEffectExecutor* effects) : effects_(effects) {}

bool ModeBPolicy::native_ai_allowed(const DuelState& state) {
    (void)state;
    return false;
}

bool ModeBPolicy::validate_intent(const DuelState& state,
                                  const DuelIntent& intent,
                                  std::string* reason) const {
    if (reason != nullptr) {
        reason->clear();
    }
    if (state.mode != PvpMode::ModeB_ClientFam) {
        return true;
    }
    if (static_cast<uint8_t>(intent.seat) > static_cast<uint8_t>(SeatId::Client)) {
        return reject(reason, "Mode B: invalid seat");
    }
    const SeatState& actor = state.seats[static_cast<size_t>(intent.seat)];
    const bool glass_phase = is_glass_phase(state.phase);

    if (intent.seat == SeatId::Client) {
        switch (intent.kind) {
        case DuelIntentKind::PlayCard:
            return reject(reason, "Mode B: Client (Fam) cannot play cards");
        case DuelIntentKind::PassCardPhase:
            return reject(reason, "Mode B: Client (Fam) cannot act in the card phase");
        case DuelIntentKind::AcceptDish:
            return reject(reason,
                          "Mode B: Client (Fam) cannot accept dish; Host owns dish decision");
        case DuelIntentKind::RerollDish:
            return reject(reason,
                          "Mode B: Client (Fam) cannot reroll dish; Host owns dish decision");
        case DuelIntentKind::AcceptRuleProposal:
            return reject(reason,
                          "Mode B: Client (Fam) cannot accept rule proposals; Host owns rule decisions");
        case DuelIntentKind::RerollRuleProposal:
            return reject(reason,
                          "Mode B: Client (Fam) cannot reroll rule proposals; Host owns rule decisions");
        case DuelIntentKind::CommitGlassPick:
            if (!glass_phase || state.pending_decision.seat != SeatId::Client) {
                return reject(reason, "Mode B: not Client's glass pick turn");
            }
            if (!actor.cap.can_pick_glass) {
                return reject(reason, "Mode B: Client cannot pick a glass");
            }
            return true;
        case DuelIntentKind::CastPaidFamRule: {
            if (!is_paid_rule_phase(state.phase)) {
                return reject(reason, "Mode B: paid Fam rule not allowed in this phase");
            }
            if (!actor.cap.can_cast_paid_fam_rule) {
                return reject(reason, "Mode B: Client lacks paid Fam-rule capability");
            }
            if (intent.arg0 <= 0) {
                return reject(reason, "Mode B: unknown Fam rule id");
            }
            const uint32_t rule_id = static_cast<uint32_t>(intent.arg0);
            const RuleDef* def = catalog::find_rule(rule_id);
            if (def == nullptr) {
                return reject(reason, "Mode B: unknown Fam rule id");
            }
            int32_t cost = 0;
            bool can_cast = false;
            if (effects_ != nullptr) {
                can_cast =
                    effects_->can_cast_paid_fam_rule(state, SeatId::Client, rule_id, &cost);
            } else {
                cost = scale_cost(static_cast<int32_t>(def->cost), state.coin_used_mult);
                can_cast = actor.coins >= cost;
            }
            if (!can_cast) {
                return reject(reason,
                              "Mode B: insufficient Client coins for paid Fam rule");
            }
            return true;
        }
        case DuelIntentKind::AbortMatch:
            return true;
        }
        return reject(reason, "Mode B: unknown intent kind");
    }

    switch (intent.kind) {
    case DuelIntentKind::CommitGlassPick:
        if (state.pending_decision.seat == SeatId::Client) {
            return reject(
                reason,
                "Mode B: Host cannot pick Fam's glass; native Bartender AI is disabled");
        }
        if (!glass_phase || state.pending_decision.seat != SeatId::Host) {
            return reject(reason, "Mode B: not Host's glass pick turn");
        }
        if (!actor.cap.can_pick_glass) {
            return reject(reason, "Mode B: Host cannot pick a glass");
        }
        return true;
    case DuelIntentKind::CastPaidFamRule:
        return reject(
            reason,
            "Mode B: only Client (Fam) may cast paid Fam rules with its own coins");
    case DuelIntentKind::AcceptDish:
    case DuelIntentKind::RerollDish:
    case DuelIntentKind::PlayCard:
    case DuelIntentKind::PassCardPhase:
    case DuelIntentKind::AcceptRuleProposal:
    case DuelIntentKind::RerollRuleProposal:
    case DuelIntentKind::AbortMatch:
        return true;
    }
    return reject(reason, "Mode B: unknown intent kind");
}

std::vector<FamRuleCastOption> ModeBPolicy::list_castable_fam_rules(const DuelState& state,
                                                                    SeatId caster) const {
    std::vector<FamRuleCastOption> out;
    if (static_cast<uint8_t>(caster) > static_cast<uint8_t>(SeatId::Client)) {
        return out;
    }
    out.reserve(catalog::rule_count());
    const bool host_blocked_in_mode_b =
        state.mode == PvpMode::ModeB_ClientFam && caster == SeatId::Host;
    for (size_t i = 0; i < catalog::rule_count(); ++i) {
        const RuleDef& rule = catalog::rules()[i];
        FamRuleCastOption option;
        option.rule_id = rule.id;
        int32_t cost = 0;
        bool affordable = false;
        if (effects_ != nullptr) {
            const bool executor_ok =
                effects_->can_cast_paid_fam_rule(state, caster, rule.id, &cost);
            affordable = executor_ok && !host_blocked_in_mode_b;
        } else {
            cost = scale_cost(static_cast<int32_t>(rule.cost), state.coin_used_mult);
            const SeatState& seat = state.seats[static_cast<size_t>(caster)];
            affordable = !host_blocked_in_mode_b && seat.cap.can_cast_paid_fam_rule &&
                         static_cast<int64_t>(seat.coins) >= static_cast<int64_t>(cost);
        }
        option.cost = cost;
        option.affordable = affordable;
        out.push_back(option);
    }
    std::sort(out.begin(),
              out.end(),
              [](const FamRuleCastOption& a, const FamRuleCastOption& b) {
                  return a.rule_id < b.rule_id;
              });
    return out;
}

std::vector<ModeBDecisionOption> ModeBPolicy::build_mode_b_decision_options(
    const DuelState& state,
    SeatId seat) const {
    std::vector<ModeBDecisionOption> out;
    if (state.outcome != MatchOutcome::Ongoing || state.paused) {
        return out;
    }
    if (static_cast<uint8_t>(seat) > static_cast<uint8_t>(SeatId::Client)) {
        return out;
    }
    if (!state.pending_decision.active || state.pending_decision.seat != seat) {
        return out;
    }
    const SeatState& actor = state.seats[static_cast<size_t>(seat)];
    const bool mode_b = state.mode == PvpMode::ModeB_ClientFam;

    if (mode_b && seat == SeatId::Client) {
        if (is_glass_phase(state.phase)) {
            append_glass_options(state, seat, out);
        }
        return out;
    }

    switch (state.phase) {
    case DuelPhase::DishDecision: {
        if (mode_b && seat != SeatId::Host) {
            return out;
        }
        ModeBDecisionOption accept;
        accept.kind = ModeBOptionKind::DishAccept;
        accept.option_id = 0;
        accept.cost = 0;
        accept.enabled = true;
        out.push_back(accept);

        int32_t reroll_cost = 0;
        const bool free_reroll = actor.free_rerolls_used_this_turn == 0u;
        if (!free_reroll) {
            reroll_cost = scale_cost(20, state.coin_used_mult);
        }
        ModeBDecisionOption reroll;
        reroll.kind = ModeBOptionKind::DishReroll;
        reroll.option_id = 0;
        reroll.cost = reroll_cost;
        reroll.enabled = actor.cap.can_reroll_dish &&
                         (free_reroll || actor.coins >= reroll_cost);
        out.push_back(reroll);
        return out;
    }
    case DuelPhase::CardPhaseFirst:
    case DuelPhase::CardPhaseSecond: {
        if (mode_b && seat != SeatId::Host) {
            return out;
        }
        for (const CardInstance& card : actor.hand) {
            const CardDef* def = catalog::find_card(card.card_id);
            if (def == nullptr || def->is_status || def->pool == CardPool::Status) {
                continue;
            }
            ModeBDecisionOption play;
            play.kind = ModeBOptionKind::CardPlay;
            play.option_id = static_cast<int32_t>(card.instance_id);
            play.cost = state.trick_tax_cost;
            const bool locked_ok = actor.locked_card_id_this_turn == 0u ||
                                   actor.locked_card_id_this_turn == card.card_id;
            play.enabled = actor.cap.can_play_cards && !card.sealed && locked_ok;
            out.push_back(play);
        }
        ModeBDecisionOption pass;
        pass.kind = ModeBOptionKind::CardPass;
        pass.option_id = 0;
        pass.cost = 0;
        pass.enabled = true;
        out.push_back(pass);
        return out;
    }
    case DuelPhase::GlassCommitFirst:
    case DuelPhase::GlassCommitSecond: {
        append_glass_options(state, seat, out);
        return out;
    }
    case DuelPhase::RuleProposal: {
        if (mode_b && seat != SeatId::Host) {
            return out;
        }
        ModeBDecisionOption accept;
        accept.kind = ModeBOptionKind::RuleAccept;
        accept.option_id = static_cast<int32_t>(state.active_rule_proposal_id);
        accept.cost = 0;
        accept.enabled = true;
        out.push_back(accept);

        int32_t reroll_cost = 0;
        bool can_reroll = false;
        const RuleDef* cur = catalog::find_rule(state.active_rule_proposal_id);
        if (cur != nullptr) {
            reroll_cost = scale_cost(static_cast<int32_t>(cur->cost), state.coin_used_mult);
            can_reroll = actor.cap.can_accept_or_change_rule && actor.coins >= reroll_cost;
        }
        ModeBDecisionOption reroll;
        reroll.kind = ModeBOptionKind::RuleReroll;
        reroll.option_id = static_cast<int32_t>(state.active_rule_proposal_id);
        reroll.cost = reroll_cost;
        reroll.enabled = can_reroll;
        out.push_back(reroll);
        return out;
    }
    default:
        return out;
    }
}

TransitionResult ModeBPolicy::submit_checked(DuelEngine& engine,
                                             DuelState& state,
                                             const DuelIntent& intent) const {
    std::string reason;
    if (!validate_intent(state, intent, &reason)) {
        TransitionResult result;
        result.accepted = false;
        result.reject_reason = reason;
        result.new_revision = state.revision;
        result.state_hash = compute_duel_hash(state);
        return result;
    }
    return engine.submit_intent(state, intent);
}

} // namespace pgmp::pvp
