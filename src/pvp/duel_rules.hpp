#pragma once

#include "duel_state.hpp"
#include "effect_api.hpp"

#include <cstdint>
#include <vector>

namespace pgmp::pvp {

// Concrete T5 executor combining duel_cards and duel_rules.
class DefaultEffectExecutor final : public IEffectExecutor {
public:
    int32_t effective_card_required_alcohol(const DuelState& state,
                                            SeatId seat,
                                            const CardInstance& card) const override;

    TrickDenyReason can_play_card(const DuelState& state,
                                  const CardPlayRequest& req) const override;

    CardPlayResult execute_card(DuelState& state,
                                const CardPlayRequest& req,
                                std::vector<DuelEvent>& out_events) override;

    RuleEvaluationSummary evaluate_active_rules(const DuelState& state) const override;

    void on_round_rules_activated(DuelState& state,
                                  std::vector<DuelEvent>& out_events) override;

    DrinkResolutionAdjustments compute_drink_adjustments(const DuelState& state,
                                                         SeatId drinker_seat) const override;

    void on_post_drink_rules(DuelState& state,
                             int32_t host_drank_degree,
                             int32_t client_drank_degree,
                             std::vector<DuelEvent>& out_events) override;

    uint32_t pick_rule_candidate(DuelState& state,
                                 SeatId triggering_seat,
                                 uint32_t exclude_rule_id) override;

    bool can_cast_paid_fam_rule(const DuelState& state,
                                SeatId caster,
                                uint32_t rule_id,
                                int32_t* out_cost = nullptr) const override;

    bool cast_paid_fam_rule(DuelState& state,
                            SeatId caster,
                            uint32_t rule_id,
                            std::vector<DuelEvent>& out_events) override;
};

} // namespace pgmp::pvp
