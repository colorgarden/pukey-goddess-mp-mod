#include "duel_state_detail.hpp"

namespace pgmp::pvp::detail {

void put_u32_vec(std::vector<uint8_t>& out, const std::vector<uint32_t>& values) {
    put_u32(out, static_cast<uint32_t>(values.size()));
    for (uint32_t value : values) {
        put_u32(out, value);
    }
}

bool get_u32_vec(Reader& r, std::vector<uint32_t>& values) {
    uint32_t count = 0;
    if (!r.get_u32(count) || count > 1024u) {
        return false;
    }
    values.resize(count);
    for (uint32_t& value : values) {
        if (!r.get_u32(value)) {
            return false;
        }
    }
    return true;
}

void put_seat(std::vector<uint8_t>& out, const SeatState& seat) {
    put_u8(out, static_cast<uint8_t>(seat.seat));
    put_str(out, seat.name);
    put_bool(out, seat.cap.has_player_kit);
    put_bool(out, seat.cap.can_play_cards);
    put_bool(out, seat.cap.can_reroll_dish);
    put_bool(out, seat.cap.can_accept_or_change_rule);
    put_bool(out, seat.cap.can_cast_paid_fam_rule);
    put_bool(out, seat.cap.can_pick_glass);
    const DrinkerStateCore& d = seat.drinker;
    put_i32(out, d.alcohol_current);
    put_i32(out, d.alcohol_previous);
    put_i32(out, d.alcohol_max);
    put_u8(out, d.total_tp);
    put_i32(out, d.total_alcohol_consumed);
    put_bool(out, d.busted);
    put_bool(out, d.overkill);
    put_u8(out, static_cast<uint8_t>(d.alcohol_state));
    put_bool(out, d.last_drink_strong);
    put_i32(out, seat.coins);
    put_u32(out, seat.level);
    put_u32(out, seat.xp);
    put_i32(out, seat.base_hand_limit);
    put_i32(out, seat.initial_hand_count);
    put_u32(out, seat.cup_counter);
    put_u32_vec(out, seat.unlocked_drink_ids);
    put_u32_vec(out, seat.unlocked_card_ids);
    put_u32(out, static_cast<uint32_t>(seat.card_ranks.size()));
    for (const CardRank& entry : seat.card_ranks) {
        put_u32(out, entry.card_id);
        put_u8(out, entry.rank);
    }
    put_u32(out, static_cast<uint32_t>(seat.hand.size()));
    for (const CardInstance& card : seat.hand) {
        put_u32(out, card.instance_id);
        put_u32(out, card.card_id);
        put_u8(out, card.rank);
        put_bool(out, card.sealed);
        put_bool(out, card.face_down);
        put_u8(out, card.remaining_turns);
    }
    put_u32_vec(out, seat.discard_card_ids);
    put_u32_vec(out, seat.played_cards_this_round);
    put_i32(out, seat.active_status_offset);
    put_u32(out, seat.glasses_drunk_this_match);
    put_u32(out, seat.free_rerolls_used_this_turn);
    put_u32(out, seat.rerolls_this_turn);
    put_u32(out, seat.locked_card_id_this_turn);
}

bool get_seat(Reader& r, SeatState& seat) {
    uint8_t raw = 0;
    if (!r.get_u8(raw)) {
        return false;
    }
    seat.seat = static_cast<SeatId>(raw);
    if (!r.get_str(seat.name)) {
        return false;
    }
    if (!r.get_bool(seat.cap.has_player_kit) || !r.get_bool(seat.cap.can_play_cards) ||
        !r.get_bool(seat.cap.can_reroll_dish) ||
        !r.get_bool(seat.cap.can_accept_or_change_rule) ||
        !r.get_bool(seat.cap.can_cast_paid_fam_rule) ||
        !r.get_bool(seat.cap.can_pick_glass)) {
        return false;
    }
    DrinkerStateCore& d = seat.drinker;
    if (!r.get_i32(d.alcohol_current) || !r.get_i32(d.alcohol_previous) ||
        !r.get_i32(d.alcohol_max) || !r.get_u8(d.total_tp) ||
        !r.get_i32(d.total_alcohol_consumed) || !r.get_bool(d.busted) ||
        !r.get_bool(d.overkill) || !r.get_u8(raw)) {
        return false;
    }
    d.alcohol_state = static_cast<AlcoholState>(raw);
    if (!r.get_bool(d.last_drink_strong) || !r.get_i32(seat.coins) ||
        !r.get_u32(seat.level) || !r.get_u32(seat.xp) ||
        !r.get_i32(seat.base_hand_limit) || !r.get_i32(seat.initial_hand_count) ||
        !r.get_u32(seat.cup_counter)) {
        return false;
    }
    if (!get_u32_vec(r, seat.unlocked_drink_ids) ||
        !get_u32_vec(r, seat.unlocked_card_ids)) {
        return false;
    }
    uint32_t count = 0;
    if (!r.get_u32(count) || count > 1024u) {
        return false;
    }
    seat.card_ranks.resize(count);
    for (CardRank& entry : seat.card_ranks) {
        if (!r.get_u32(entry.card_id) || !r.get_u8(entry.rank)) {
            return false;
        }
    }
    if (!r.get_u32(count) || count > 1024u) {
        return false;
    }
    seat.hand.resize(count);
    for (CardInstance& card : seat.hand) {
        if (!r.get_u32(card.instance_id) || !r.get_u32(card.card_id) ||
            !r.get_u8(card.rank) || !r.get_bool(card.sealed) ||
            !r.get_bool(card.face_down) || !r.get_u8(card.remaining_turns)) {
            return false;
        }
    }
    if (!get_u32_vec(r, seat.discard_card_ids) ||
        !get_u32_vec(r, seat.played_cards_this_round)) {
        return false;
    }
    return r.get_i32(seat.active_status_offset) &&
           r.get_u32(seat.glasses_drunk_this_match) &&
           r.get_u32(seat.free_rerolls_used_this_turn) &&
           r.get_u32(seat.rerolls_this_turn) &&
           r.get_u32(seat.locked_card_id_this_turn);
}

} // namespace pgmp::pvp::detail
