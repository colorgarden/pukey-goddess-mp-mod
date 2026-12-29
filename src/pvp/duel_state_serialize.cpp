#include "duel_state.hpp"

#include "duel_state_detail.hpp"

#include <utility>

namespace pgmp::pvp {

namespace {

constexpr uint32_t kStateMagic = 0x31445650u; // "PVD1"

} // namespace

void serialize_state(const DuelState& s, std::vector<uint8_t>& out) {
    out.clear();
    detail::put_u32(out, kStateMagic);
    detail::put_str(out, s.match_id);
    detail::put_u32(out, s.epoch);
    detail::put_u64(out, s.revision);
    detail::put_u8(out, static_cast<uint8_t>(s.mode));
    detail::put_u8(out, static_cast<uint8_t>(s.phase));
    detail::put_u32(out, s.round_number);
    detail::put_u8(out, static_cast<uint8_t>(s.first_seat));
    s.rng.serialize(out);
    for (const SeatState& seat : s.seats) {
        detail::put_seat(out, seat);
    }
    for (const GlassState& g : s.board) {
        detail::put_u8(out, g.slot);
        detail::put_u32(out, g.drink_id);
        detail::put_i16(out, g.base_alcohol);
        detail::put_i16(out, g.final_alcohol);
        detail::put_i32(out, g.multiplier);
        detail::put_u8(out, g.opened_by_mask);
        detail::put_u8(out, g.selected_by_mask);
        detail::put_bool(out, g.destroyed);
        detail::put_u32(out, g.blessed_count);
    }
    for (uint32_t drink_id : s.dish_drink_ids) {
        detail::put_u32(out, drink_id);
    }
    detail::put_u32_vec(out, s.active_rules);
    detail::put_u32_vec(out, s.pending_next_round_rules);
    detail::put_u32_vec(out, s.queued_rule_proposals);
    detail::put_u8(out, static_cast<uint8_t>(s.active_rule_proposal_seat));
    detail::put_u32(out, s.active_rule_proposal_id);
    detail::put_i32(out, s.coin_gain_mult);
    detail::put_i32(out, s.coin_used_mult);
    detail::put_i32(out, s.glass_alcohol_mult);
    detail::put_i32(out, s.fam_gauge_mult);
    detail::put_i32(out, s.trick_tax_cost);
    detail::put_i32(out, s.brain_fog_req_bonus);
    detail::put_u32(out, s.pending_decision.decision_id);
    detail::put_u8(out, static_cast<uint8_t>(s.pending_decision.seat));
    detail::put_u32(out, s.pending_decision.kind);
    detail::put_u64(out, s.pending_decision.context_hash);
    detail::put_u32_vec(out, s.pending_decision.option_ids);
    detail::put_bool(out, s.pending_decision.active);
    detail::put_u64(out, s.last_event_id);
    detail::put_bool(out, s.paused);
    detail::put_u8(out, static_cast<uint8_t>(s.outcome));
    detail::put_i8(out, s.glass_commit_seat0);
    detail::put_i8(out, s.glass_commit_seat1);
}

bool deserialize_state(const uint8_t* data, size_t size, DuelState& out) {
    if (data == nullptr) {
        return false;
    }
    detail::Reader r(data, size);
    uint32_t magic = 0;
    if (!r.get_u32(magic) || magic != kStateMagic) {
        return false;
    }
    DuelState temp;
    uint8_t raw = 0;
    if (!r.get_str(temp.match_id) || !r.get_u32(temp.epoch) ||
        !r.get_u64(temp.revision) || !r.get_u8(raw)) {
        return false;
    }
    temp.mode = static_cast<PvpMode>(raw);
    if (!r.get_u8(raw)) {
        return false;
    }
    temp.phase = static_cast<DuelPhase>(raw);
    if (!r.get_u32(temp.round_number) || !r.get_u8(raw)) {
        return false;
    }
    temp.first_seat = static_cast<SeatId>(raw);
    size_t consumed = 0;
    if (r.remaining() < DuelRng::kSerializedBytes ||
        !temp.rng.deserialize(r.p, r.remaining(), &consumed) ||
        !r.skip(consumed)) {
        return false;
    }
    for (SeatState& seat : temp.seats) {
        if (!detail::get_seat(r, seat)) {
            return false;
        }
    }
    for (GlassState& g : temp.board) {
        if (!r.get_u8(g.slot) || !r.get_u32(g.drink_id) ||
            !r.get_i16(g.base_alcohol) || !r.get_i16(g.final_alcohol) ||
            !r.get_i32(g.multiplier) || !r.get_u8(g.opened_by_mask) ||
            !r.get_u8(g.selected_by_mask) || !r.get_bool(g.destroyed) ||
            !r.get_u32(g.blessed_count)) {
            return false;
        }
    }
    for (uint32_t& drink_id : temp.dish_drink_ids) {
        if (!r.get_u32(drink_id)) {
            return false;
        }
    }
    if (!detail::get_u32_vec(r, temp.active_rules) ||
        !detail::get_u32_vec(r, temp.pending_next_round_rules) ||
        !detail::get_u32_vec(r, temp.queued_rule_proposals) || !r.get_u8(raw)) {
        return false;
    }
    temp.active_rule_proposal_seat = static_cast<SeatId>(raw);
    if (!r.get_u32(temp.active_rule_proposal_id) ||
        !r.get_i32(temp.coin_gain_mult) || !r.get_i32(temp.coin_used_mult) ||
        !r.get_i32(temp.glass_alcohol_mult) || !r.get_i32(temp.fam_gauge_mult) ||
        !r.get_i32(temp.trick_tax_cost) || !r.get_i32(temp.brain_fog_req_bonus) ||
        !r.get_u32(temp.pending_decision.decision_id) || !r.get_u8(raw)) {
        return false;
    }
    temp.pending_decision.seat = static_cast<SeatId>(raw);
    if (!r.get_u32(temp.pending_decision.kind) ||
        !r.get_u64(temp.pending_decision.context_hash) ||
        !detail::get_u32_vec(r, temp.pending_decision.option_ids) ||
        !r.get_bool(temp.pending_decision.active) || !r.get_u64(temp.last_event_id) ||
        !r.get_bool(temp.paused) || !r.get_u8(raw)) {
        return false;
    }
    temp.outcome = static_cast<MatchOutcome>(raw);
    if (!r.get_i8(temp.glass_commit_seat0) || !r.get_i8(temp.glass_commit_seat1)) {
        return false;
    }
    if (!r.ok || r.remaining() != 0 || !validate_invariants(temp, nullptr)) {
        return false;
    }
    out = std::move(temp);
    return true;
}

} // namespace pgmp::pvp
