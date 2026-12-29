#include "duel_state.hpp"

namespace pgmp::pvp {

namespace {

bool fail(std::string* err, const std::string& message) {
    if (err != nullptr) {
        *err = message;
    }
    return false;
}

bool exists_drink(uint32_t id) {
    return catalog::find_drink(id) != nullptr;
}

bool exists_card(uint32_t id) {
    return catalog::find_card(id) != nullptr;
}

bool exists_rule(uint32_t id) {
    return catalog::find_rule(id) != nullptr;
}

bool strictly_increasing(const std::vector<uint32_t>& values) {
    for (size_t i = 1; i < values.size(); ++i) {
        if (values[i - 1] >= values[i]) {
            return false;
        }
    }
    return true;
}

bool valid_sorted_ids(const std::vector<uint32_t>& ids,
                      bool (*exists)(uint32_t),
                      const std::string& label,
                      std::string* err) {
    if (!strictly_increasing(ids)) {
        return fail(err, label + " must be strictly increasing and unique");
    }
    for (uint32_t id : ids) {
        if (!exists(id)) {
            return fail(err, label + " contains unknown id " + std::to_string(id));
        }
    }
    return true;
}

bool valid_ids(const std::vector<uint32_t>& ids,
               bool (*exists)(uint32_t),
               const std::string& label,
               std::string* err) {
    for (uint32_t id : ids) {
        if (!exists(id)) {
            return fail(err, label + " contains unknown id " + std::to_string(id));
        }
    }
    return true;
}

bool validate_seat(const SeatState& seat, size_t index, std::string* err) {
    const std::string p = "seats[" + std::to_string(index) + "]";
    if (seat.seat != static_cast<SeatId>(index)) {
        return fail(err, p + ".seat mismatch");
    }
    const DrinkerStateCore& d = seat.drinker;
    if (d.alcohol_current < 0) {
        return fail(err, p + ".drinker.alcohol_current < 0");
    }
    if (d.alcohol_previous < 0) {
        return fail(err, p + ".drinker.alcohol_previous < 0");
    }
    if (d.alcohol_max < 0) {
        return fail(err, p + ".drinker.alcohol_max < 0");
    }
    if (d.total_tp > kMaxTotalTp) {
        return fail(err, p + ".drinker.total_tp > 3");
    }
    if (d.total_alcohol_consumed < 0) {
        return fail(err, p + ".drinker.total_alcohol_consumed < 0");
    }
    if (static_cast<uint8_t>(d.alcohol_state) > static_cast<uint8_t>(AlcoholState::Large)) {
        return fail(err, p + ".drinker.alcohol_state invalid");
    }
    if (seat.coins < 0) {
        return fail(err, p + ".coins < 0");
    }
    if (seat.base_hand_limit < 0) {
        return fail(err, p + ".base_hand_limit < 0");
    }
    if (seat.initial_hand_count < 0) {
        return fail(err, p + ".initial_hand_count < 0");
    }
    if (!valid_sorted_ids(seat.unlocked_drink_ids, &exists_drink,
                          p + ".unlocked_drink_ids", err)) {
        return false;
    }
    if (!valid_sorted_ids(seat.unlocked_card_ids, &exists_card,
                          p + ".unlocked_card_ids", err)) {
        return false;
    }
    uint32_t previous_card_id = 0;
    for (size_t i = 0; i < seat.card_ranks.size(); ++i) {
        const CardRank& entry = seat.card_ranks[i];
        if (entry.card_id == 0 || !exists_card(entry.card_id)) {
            return fail(err, p + ".card_ranks[" + std::to_string(i) + "] unknown card id");
        }
        if (entry.card_id <= previous_card_id) {
            return fail(err, p + ".card_ranks must be strictly increasing");
        }
        if (entry.rank < 1 || entry.rank > 4) {
            return fail(err, p + ".card_ranks[" + std::to_string(i) + "] rank out of range");
        }
        previous_card_id = entry.card_id;
    }
    for (size_t i = 0; i < seat.hand.size(); ++i) {
        const CardInstance& card = seat.hand[i];
        if (card.instance_id == 0) {
            return fail(err, p + ".hand[" + std::to_string(i) + "] instance_id == 0");
        }
        for (size_t j = 0; j < i; ++j) {
            if (seat.hand[j].instance_id == card.instance_id) {
                return fail(err, p + ".hand duplicate instance_id");
            }
        }
        if (card.card_id == 0 || !exists_card(card.card_id)) {
            return fail(err, p + ".hand[" + std::to_string(i) + "] unknown card id");
        }
        if (card.rank < 1 || card.rank > 4) {
            return fail(err, p + ".hand[" + std::to_string(i) + "] rank out of range");
        }
    }
    if (!valid_ids(seat.discard_card_ids, &exists_card, p + ".discard_card_ids", err)) {
        return false;
    }
    if (!valid_ids(seat.played_cards_this_round, &exists_card,
                   p + ".played_cards_this_round", err)) {
        return false;
    }
    if (seat.locked_card_id_this_turn != 0 && !exists_card(seat.locked_card_id_this_turn)) {
        return fail(err, p + ".locked_card_id_this_turn unknown card id");
    }
    return true;
}

} // namespace

bool validate_invariants(const DuelState& s, std::string* err) {
    if (static_cast<uint8_t>(s.mode) > static_cast<uint8_t>(PvpMode::ModeB_ClientFam)) {
        return fail(err, "invalid mode");
    }
    if (static_cast<uint8_t>(s.phase) > static_cast<uint8_t>(DuelPhase::MatchEnd)) {
        return fail(err, "invalid phase");
    }
    if (static_cast<uint8_t>(s.first_seat) > static_cast<uint8_t>(SeatId::Client)) {
        return fail(err, "invalid first_seat");
    }
    if (static_cast<uint8_t>(s.active_rule_proposal_seat) >
        static_cast<uint8_t>(SeatId::Client)) {
        return fail(err, "invalid active_rule_proposal_seat");
    }
    if (static_cast<uint8_t>(s.outcome) > static_cast<uint8_t>(MatchOutcome::Aborted)) {
        return fail(err, "invalid outcome");
    }
    if (s.glass_commit_seat0 < -1 || s.glass_commit_seat0 > 2) {
        return fail(err, "glass_commit_seat0 out of range");
    }
    if (s.glass_commit_seat1 < -1 || s.glass_commit_seat1 > 2) {
        return fail(err, "glass_commit_seat1 out of range");
    }
    for (size_t i = 0; i < s.board.size(); ++i) {
        const GlassState& g = s.board[i];
        const std::string p = "board[" + std::to_string(i) + "]";
        if (g.slot != static_cast<uint8_t>(i)) {
            return fail(err, p + ".slot mismatch");
        }
        if (g.drink_id != 0 && !exists_drink(g.drink_id)) {
            return fail(err, p + ".drink_id unknown");
        }
        if (g.base_alcohol < kGlassAlcoholMin || g.base_alcohol > kGlassAlcoholMax) {
            return fail(err, p + ".base_alcohol out of range");
        }
        if (g.final_alcohol < kGlassAlcoholMin || g.final_alcohol > kGlassAlcoholMax) {
            return fail(err, p + ".final_alcohol out of range");
        }
        if (g.multiplier < 0) {
            return fail(err, p + ".multiplier < 0");
        }
        if (g.opened_by_mask > 3u || g.selected_by_mask > 3u) {
            return fail(err, p + " mask out of range");
        }
    }
    for (size_t i = 0; i < s.dish_drink_ids.size(); ++i) {
        const uint32_t id = s.dish_drink_ids[i];
        if (id != 0 && !exists_drink(id)) {
            return fail(err, "dish_drink_ids[" + std::to_string(i) + "] unknown");
        }
    }
    for (size_t i = 0; i < s.seats.size(); ++i) {
        if (!validate_seat(s.seats[i], i, err)) {
            return false;
        }
    }
    if (!valid_sorted_ids(s.active_rules, &exists_rule, "active_rules", err)) {
        return false;
    }
    if (!valid_sorted_ids(s.pending_next_round_rules, &exists_rule,
                          "pending_next_round_rules", err)) {
        return false;
    }
    if (!valid_ids(s.queued_rule_proposals, &exists_rule, "queued_rule_proposals", err)) {
        return false;
    }
    if (s.active_rule_proposal_id != 0 && !exists_rule(s.active_rule_proposal_id)) {
        return fail(err, "active_rule_proposal_id unknown");
    }
    if (s.coin_gain_mult < 0 || s.coin_used_mult < 0 || s.glass_alcohol_mult < 0 ||
        s.fam_gauge_mult < 0) {
        return fail(err, "multiplier < 0");
    }
    if (s.trick_tax_cost < 0) {
        return fail(err, "trick_tax_cost < 0");
    }
    if (s.brain_fog_req_bonus < 0) {
        return fail(err, "brain_fog_req_bonus < 0");
    }
    if (static_cast<uint8_t>(s.pending_decision.seat) >
        static_cast<uint8_t>(SeatId::Client)) {
        return fail(err, "pending_decision.seat invalid");
    }
    return true;
}

DuelState redact_state_for_seat(const DuelState& canonical, SeatId viewer_seat) {
    DuelState redacted = canonical;
    const SeatId opponent = other_seat(viewer_seat);

    for (CardInstance& card : redacted.seats[static_cast<size_t>(opponent)].hand) {
        const CardDef* def = catalog::find_card(card.card_id);
        const bool is_status = card.card_id == 101u || card.card_id == 201u ||
                               (def != nullptr &&
                                (def->is_status || def->pool == CardPool::Status));
        if (is_status) {
            continue;
        }
        card.card_id = 1u;
        card.rank = 1u;
        card.face_down = true;
        card.sealed = false;
        card.remaining_turns = 0u;
    }

    if (redacted.phase == DuelPhase::GlassCommitFirst ||
        redacted.phase == DuelPhase::GlassCommitSecond) {
        if (opponent == SeatId::Host) {
            redacted.glass_commit_seat0 = -1;
        } else {
            redacted.glass_commit_seat1 = -1;
        }
    }

    if (redacted.phase < DuelPhase::GlassReveal) {
        const uint8_t viewer_bit =
            static_cast<uint8_t>(1u << static_cast<unsigned>(viewer_seat));
        for (GlassState& glass : redacted.board) {
            if ((glass.opened_by_mask & viewer_bit) == 0u) {
                glass.drink_id = 0u;
                glass.base_alcohol = 0;
                glass.final_alcohol = 0;
            }
        }
    }

    return redacted;
}

} // namespace pgmp::pvp
