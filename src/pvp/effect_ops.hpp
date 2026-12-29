#pragma once

#include "duel_state.hpp"
#include "duel_types.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace pgmp::pvp::effect_ops {

// Event kind tags used by T5 effect execution. Presentation maps them to cues.
namespace event_kind {
constexpr uint32_t CardPlayed = 1001;
constexpr uint32_t CardEffect = 1002;
constexpr uint32_t RuleActivated = 2001;
constexpr uint32_t RuleEffect = 2002;
constexpr uint32_t PaidFamRuleCast = 2003;
constexpr uint32_t PostDrinkPenalty = 2004;
} // namespace event_kind

// Alcohol clamps.
int32_t clamp_alcohol(int32_t value);
int32_t clamp_alcohol(int32_t value, int32_t low, int32_t high);
int32_t clamp_alcohol_nonnegative(int32_t value);
int32_t clamp_glass_alcohol(int32_t value);

// Seat / hand helpers.
uint32_t next_instance_id(const SeatState& seat);
void recompute_active_status_offset(SeatState& seat);
bool deduct_coins(SeatState& seat, int32_t amount);
bool seal_card(SeatState& seat, uint32_t instance_id, bool sealed = true);
uint32_t add_status_card(SeatState& seat,
                         uint32_t card_id,
                         uint8_t rank,
                         uint8_t remaining_turns);

// Glass helpers. Indices outside [0, 2] and destroyed glasses fail closed.
void recompute_glass_final_alcohol(DuelState& state, size_t glass_index);
bool modify_glass_multiplier(DuelState& state,
                             size_t glass_index,
                             int32_t factor,
                             bool increment_blessed = true);
bool transform_glass_drink(DuelState& state, size_t glass_index, uint32_t drink_id);
bool destroy_glass(DuelState& state, size_t glass_index);
bool reveal_glass(DuelState& state, size_t glass_index, SeatId seat);

// Hand randomization (ResetShot / Chaos Trick). Never picks status cards or
// any id in excluded; preserves instance ids and status cards in place.
uint32_t draw_random_active_card_id(const SeatState& seat,
                                    DuelRng& rng,
                                    const std::vector<uint32_t>& excluded = {});
void replace_hand_random(SeatState& seat,
                         DuelRng& rng,
                         const std::vector<uint32_t>& excluded = {});

// Event helper: stamps a monotonic event_id and current revision.
void append_event(DuelState& state,
                  std::vector<DuelEvent>& out_events,
                  uint32_t kind,
                  SeatId actor,
                  SeatId target,
                  int64_t arg0 = 0,
                  int64_t arg1 = 0,
                  int64_t arg2 = 0);

} // namespace pgmp::pvp::effect_ops
