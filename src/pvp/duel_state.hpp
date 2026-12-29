#pragma once

#include "duel_catalog.hpp"
#include "duel_rng.hpp"
#include "duel_types.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pgmp::pvp {

struct DuelState {
    std::string match_id;
    uint32_t epoch = 0;
    uint64_t revision = 0;
    PvpMode mode = PvpMode::ModeA_Symmetric;
    DuelPhase phase = DuelPhase::Idle;
    uint32_t round_number = 0;
    SeatId first_seat = SeatId::Host;
    DuelRng rng;
    std::array<SeatState, 2> seats = default_seat_states();
    std::array<GlassState, 3> board = default_board_state();
    std::array<uint32_t, 3> dish_drink_ids{};
    std::vector<uint32_t> active_rules;
    std::vector<uint32_t> pending_next_round_rules;
    std::vector<uint32_t> queued_rule_proposals;
    SeatId active_rule_proposal_seat = SeatId::Host;
    uint32_t active_rule_proposal_id = 0;
    int32_t coin_gain_mult = 1;
    int32_t coin_used_mult = 1;
    int32_t glass_alcohol_mult = 1;
    int32_t fam_gauge_mult = 1;
    int32_t trick_tax_cost = 0;
    int32_t brain_fog_req_bonus = 0;
    PendingDecision pending_decision;
    uint64_t last_event_id = 0;
    bool paused = false;
    MatchOutcome outcome = MatchOutcome::Ongoing;
    int8_t glass_commit_seat0 = -1;
    int8_t glass_commit_seat1 = -1;
};

bool validate_invariants(const DuelState& state, std::string* err = nullptr);
DuelState redact_state_for_seat(const DuelState& canonical, SeatId viewer_seat);
void serialize_state(const DuelState& state, std::vector<uint8_t>& out);
bool deserialize_state(const uint8_t* data, size_t size, DuelState& out);

} // namespace pgmp::pvp
