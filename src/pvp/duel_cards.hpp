#pragma once

#include "duel_state.hpp"
#include "effect_api.hpp"

#include <cstdint>
#include <vector>

namespace pgmp::pvp::card_exec {

// Effective brain-fog bonus: state field and active rule 8 never stack.
int32_t effective_brain_fog_bonus(const DuelState& state);

// Effective trick-tax cost: state field and active rule 15 never stack.
int32_t effective_trick_tax(const DuelState& state);

// Card 2 rank 2..4 success marker. A successful halve roll records card id 2
// twice in played_cards_this_round (validate_invariants permits duplicates).
bool has_halve_two_glass_gain(const SeatState& seat);

int32_t effective_card_required_alcohol(const DuelState& state,
                                        SeatId seat,
                                        const CardInstance& card);

TrickDenyReason can_play_card(const DuelState& state, const CardPlayRequest& req);

CardPlayResult execute_card(DuelState& state,
                            const CardPlayRequest& req,
                            std::vector<DuelEvent>& out_events);

// Passive status-card contribution (DemonLiver -rank, Baddrunk +rank per cup).
DrinkResolutionAdjustments compute_status_adjustments(const DuelState& state,
                                                      SeatId seat);

} // namespace pgmp::pvp::card_exec
