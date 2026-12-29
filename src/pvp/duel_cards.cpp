#include "duel_cards.hpp"

#include "duel_catalog.hpp"
#include "effect_ops.hpp"

#include <algorithm>
#include <limits>

namespace pgmp::pvp::card_exec {

namespace {

constexpr uint32_t kCheckId = 1;
constexpr uint32_t kDoubleFistId = 2;
constexpr uint32_t kCoolOffId = 3;
constexpr uint32_t kDemonsBlessingId = 4;
constexpr uint32_t kBellOfConfusionId = 5;
constexpr uint32_t kBreakthroughId = 6;
constexpr uint32_t kDopingId = 7;
constexpr uint32_t kHeavenOrHellId = 8;
constexpr uint32_t kPukeyKissId = 9;
constexpr uint32_t kResettingShotId = 10;
constexpr uint32_t kDemonLiverId = 101;
constexpr uint32_t kBaddrunkId = 201;
constexpr uint32_t kWaterId = 30;
constexpr uint32_t kHellspiritusId = 40;

bool has_active_rule(const DuelState& state, uint32_t rule_id) {
    return std::find(state.active_rules.begin(), state.active_rules.end(), rule_id) !=
           state.active_rules.end();
}

uint8_t safe_rank(uint8_t rank) {
    return rank < 1u ? 1u : (rank > 4u ? 4u : rank);
}

uint8_t rank_for_card_id(const SeatState& seat, uint32_t card_id, uint8_t fallback) {
    for (const CardRank& entry : seat.card_ranks) {
        if (entry.card_id == card_id && entry.rank >= 1u && entry.rank <= 4u) {
            return entry.rank;
        }
    }
    return fallback;
}

bool usable_glass(const DuelState& state, int slot) {
    if (slot < 0 || slot > 2) {
        return false;
    }
    const GlassState& glass = state.board[static_cast<size_t>(slot)];
    return glass.drink_id != 0u && !glass.destroyed;
}

bool glass_unopened_by(const GlassState& glass, SeatId seat) {
    const uint8_t bit = static_cast<uint8_t>(1u << static_cast<unsigned>(seat));
    return (glass.opened_by_mask & bit) == 0u;
}

bool add_active_card_bounded(SeatState& seat, uint32_t card_id, uint8_t fallback_rank) {
    if (seat.base_hand_limit > 0 && static_cast<int32_t>(seat.hand.size()) >= seat.base_hand_limit) {
        return false;
    }
    CardInstance card;
    card.instance_id = effect_ops::next_instance_id(seat);
    card.card_id = card_id;
    card.rank = rank_for_card_id(seat, card_id, fallback_rank);
    card.sealed = false;
    card.face_down = false;
    card.remaining_turns = 0u;
    seat.hand.push_back(card);
    return true;
}

} // namespace

int32_t effective_brain_fog_bonus(const DuelState& state) {
    const int32_t derived = has_active_rule(state, 8u) ? 20 : 0;
    return std::max(state.brain_fog_req_bonus, derived);
}

int32_t effective_trick_tax(const DuelState& state) {
    int32_t fresh = 1;
    if (has_active_rule(state, 1u)) {
        fresh *= 2;
    }
    if (has_active_rule(state, 2u)) {
        fresh *= 3;
    }
    const int32_t field = state.coin_used_mult > 0 ? state.coin_used_mult : 1;
    const int32_t mult = std::max(field, fresh);
    const int32_t derived = has_active_rule(state, 15u) ? 20 * mult : 0;
    return std::max(state.trick_tax_cost > 0 ? state.trick_tax_cost : 0, derived);
}

bool has_halve_two_glass_gain(const SeatState& seat) {
    int count = 0;
    for (uint32_t card_id : seat.played_cards_this_round) {
        if (card_id == kDoubleFistId) {
            ++count;
        }
    }
    return count >= 2;
}

int32_t effective_card_required_alcohol(const DuelState& state,
                                        SeatId seat,
                                        const CardInstance& card) {
    const CardDef* def = catalog::find_card(card.card_id);
    if (def == nullptr) {
        return std::numeric_limits<int32_t>::max();
    }
    const uint8_t rank = safe_rank(card.rank);
    const DrinkerStateCore& drinker = state.seats[static_cast<size_t>(seat)].drinker;
    int64_t required = 0;
    if (def->req_mode == RankReqMode::OffsetFromMax) {
        required = static_cast<int64_t>(drinker.alcohol_max) - def->req[rank - 1u];
        if (required < 0) {
            required = 0;
        }
    } else {
        required = def->req[rank - 1u];
    }
    required += effective_brain_fog_bonus(state);
    if (required > std::numeric_limits<int32_t>::max()) {
        return std::numeric_limits<int32_t>::max();
    }
    return static_cast<int32_t>(required);
}

TrickDenyReason can_play_card(const DuelState& state, const CardPlayRequest& req) {
    const SeatState& seat = state.seats[static_cast<size_t>(req.actor)];
    if (!seat.cap.has_player_kit || !seat.cap.can_play_cards) {
        return TrickDenyReason::FamRestriction;
    }
    const CardInstance* found = nullptr;
    for (const CardInstance& card : seat.hand) {
        if (card.instance_id == req.instance_id) {
            found = &card;
            break;
        }
    }
    if (found == nullptr) {
        return TrickDenyReason::InvalidItem;
    }
    const CardDef* def = catalog::find_card(found->card_id);
    if (def == nullptr) {
        return TrickDenyReason::InvalidItem;
    }
    if (def->is_status || def->pool == CardPool::Status) {
        return TrickDenyReason::NotSelectable;
    }
    if (found->sealed) {
        return TrickDenyReason::Sealed;
    }
    if (seat.locked_card_id_this_turn != 0u &&
        found->card_id != seat.locked_card_id_this_turn) {
        return TrickDenyReason::TrickTypeLocked;
    }
    if (found->card_id == kCheckId) {
        if (!usable_glass(state, req.target_glass) ||
            !glass_unopened_by(state.board[static_cast<size_t>(req.target_glass)], req.actor)) {
            return TrickDenyReason::NoTargetGlass;
        }
    } else if (found->card_id == kDemonsBlessingId || found->card_id == kBreakthroughId ||
               found->card_id == kHeavenOrHellId) {
        if (!usable_glass(state, req.target_glass)) {
            return TrickDenyReason::NoTargetGlass;
        }
    }
    if (seat.drinker.alcohol_current <
        effective_card_required_alcohol(state, req.actor, *found)) {
        return TrickDenyReason::RequiredAlcohol;
    }
    if (seat.coins < effective_trick_tax(state)) {
        return TrickDenyReason::CoinShortage;
    }
    return TrickDenyReason::None;
}

CardPlayResult execute_card(DuelState& state,
                            const CardPlayRequest& req,
                            std::vector<DuelEvent>& out_events) {
    CardPlayResult result;
    const TrickDenyReason deny = can_play_card(state, req);
    if (deny != TrickDenyReason::None) {
        result.accepted = false;
        result.deny_reason = deny;
        result.detail = "denied";
        return result;
    }
    SeatState& seat = state.seats[static_cast<size_t>(req.actor)];
    size_t hand_index = seat.hand.size();
    for (size_t i = 0; i < seat.hand.size(); ++i) {
        if (seat.hand[i].instance_id == req.instance_id) {
            hand_index = i;
            break;
        }
    }
    const CardInstance played = seat.hand[hand_index];
    const CardDef* def = catalog::find_card(played.card_id);
    seat.hand.erase(seat.hand.begin() + static_cast<std::ptrdiff_t>(hand_index));
    seat.played_cards_this_round.push_back(played.card_id);
    const int32_t tax = effective_trick_tax(state);
    if (tax > 0) {
        effect_ops::deduct_coins(seat, tax);
    }
    result.accepted = true;
    result.deny_reason = TrickDenyReason::None;
    result.ends_card_phase = def->ends_card_phase;
    const uint8_t rank = safe_rank(played.rank);
    const int target = req.target_glass;

    switch (played.card_id) {
    case kCheckId: {
        effect_ops::reveal_glass(state, static_cast<size_t>(target), req.actor);
        result.detail = "glass_opened";
        if (rank >= 2u) {
            const int chance = rank == 2u ? 30 : (rank == 3u ? 60 : 90);
            const int64_t roll = state.rng.uniform_int(RngStreamId::DecisionRoll, 0, 99);
            if (roll < chance) {
                std::vector<int> candidates;
                for (int i = 0; i < 3; ++i) {
                    if (i == target || !usable_glass(state, i) ||
                        !glass_unopened_by(state.board[static_cast<size_t>(i)], req.actor)) {
                        continue;
                    }
                    candidates.push_back(i);
                }
                if (!candidates.empty()) {
                    const size_t pick = static_cast<size_t>(state.rng.uniform_int(
                        RngStreamId::RandomTarget, 0,
                        static_cast<int64_t>(candidates.size() - 1)));
                    effect_ops::reveal_glass(
                        state, static_cast<size_t>(candidates[pick]), req.actor);
                    result.detail = "second_glass_opened";
                }
            }
        }
        break;
    }
    case kDoubleFistId: {
        result.ends_card_phase = true;
        result.actor_glass_picks = 2;
        result.detail = "two_glass_picks";
        if (rank >= 2u) {
            const int chance = rank == 2u ? 10 : (rank == 3u ? 25 : 50);
            const int64_t roll = state.rng.uniform_int(RngStreamId::DecisionRoll, 0, 99);
            if (roll < chance) {
                // Second copy marks halve_two_glass_gain for this round's drink.
                seat.played_cards_this_round.push_back(played.card_id);
                result.detail = "halve_two_glass_gain";
            }
        }
        break;
    }
    case kCoolOffId: {
        const int32_t current_delta = rank == 4u ? 10 : 8;
        const int32_t max_delta = rank == 1u ? 3 : (rank == 2u ? 2 : 1);
        seat.drinker.alcohol_current =
            effect_ops::clamp_alcohol_nonnegative(seat.drinker.alcohol_current - current_delta);
        seat.drinker.alcohol_max = std::max(1, seat.drinker.alcohol_max - max_delta);
        seat.drinker.alcohol_state =
            classify_alcohol_state(seat.drinker.alcohol_current, seat.drinker.alcohol_max);
        result.detail = "cool_off";
        break;
    }
    case kDemonsBlessingId: {
        effect_ops::modify_glass_multiplier(
            state, static_cast<size_t>(target), static_cast<int32_t>(rank) + 1, true);
        result.detail = "blessed";
        break;
    }
    case kBellOfConfusionId: {
        result.ends_card_phase = true;
        const int fail_chance = rank == 1u ? 50 : (rank == 2u ? 30 : (rank == 3u ? 10 : 0));
        bool success = true;
        if (fail_chance > 0) {
            const int64_t roll = state.rng.uniform_int(RngStreamId::DecisionRoll, 0, 99);
            success = roll >= fail_chance;
        }
        if (success) {
            result.opponent_glass_picks = 2;
            result.detail = "confused";
        } else {
            result.detail = "resisted";
        }
        break;
    }
    case kBreakthroughId: {
        result.ends_card_phase = true;
        result.skips_actor_glass_pick = true;
        effect_ops::destroy_glass(state, static_cast<size_t>(target));
        int checks = 0;
        if (rank == 2u) {
            const int64_t roll = state.rng.uniform_int(RngStreamId::DecisionRoll, 0, 99);
            checks = roll < 50 ? 1 : 0;
        } else if (rank == 3u) {
            checks = 1;
        } else if (rank == 4u) {
            checks = 2;
        }
        for (int i = 0; i < checks; ++i) {
            add_active_card_bounded(seat, kCheckId, 1u);
        }
        result.detail = "glass_destroyed";
        break;
    }
    case kDopingId: {
        const uint32_t count =
            std::max<uint32_t>(1u, seat.glasses_drunk_this_match);
        for (uint32_t i = 0; i < count; ++i) {
            effect_ops::add_status_card(seat, kDemonLiverId, rank, 2u);
        }
        result.detail = "doping";
        break;
    }
    case kHeavenOrHellId: {
        const uint32_t drink_id = req.coin_choice == 0 ? kWaterId : kHellspiritusId;
        effect_ops::transform_glass_drink(state, static_cast<size_t>(target), drink_id);
        result.detail = req.coin_choice == 0 ? "transformed_water" : "transformed_hellspiritus";
        break;
    }
    case kPukeyKissId: {
        result.ends_card_phase = true;
        result.transfer_turn_alcohol_to_opponent = true;
        const size_t keep_limit = rank > 0u ? static_cast<size_t>(rank - 1u) : 0u;
        size_t kept = 0;
        std::vector<CardInstance> trimmed;
        trimmed.reserve(seat.hand.size());
        for (const CardInstance& card : seat.hand) {
            if (card.card_id == kCheckId && kept < keep_limit) {
                trimmed.push_back(card);
                ++kept;
            } else {
                seat.discard_card_ids.push_back(card.card_id);
            }
        }
        seat.hand = std::move(trimmed);
        effect_ops::recompute_active_status_offset(seat);
        result.detail = "pukey_kiss";
        break;
    }
    case kResettingShotId: {
        effect_ops::replace_hand_random(seat, state.rng, {kDemonLiverId, kBaddrunkId});
        bool bonus = false;
        if (rank == 2u) {
            const int64_t roll = state.rng.uniform_int(RngStreamId::DecisionRoll, 0, 99);
            bonus = roll < 25;
        } else if (rank == 3u) {
            const int64_t roll = state.rng.uniform_int(RngStreamId::DecisionRoll, 0, 99);
            bonus = roll < 50;
        } else if (rank == 4u) {
            bonus = true;
        }
        if (bonus) {
            add_active_card_bounded(seat, kCheckId, 1u);
        }
        result.detail = bonus ? "reset_with_check" : "reset";
        break;
    }
    default: {
        result.accepted = false;
        result.deny_reason = TrickDenyReason::NotSelectable;
        result.detail = "unhandled_card";
        return result;
    }
    }
    effect_ops::append_event(state, out_events, effect_ops::event_kind::CardPlayed, req.actor,
                             req.actor, static_cast<int64_t>(played.card_id),
                             static_cast<int64_t>(rank), 0);
    return result;
}

DrinkResolutionAdjustments compute_status_adjustments(const DuelState& state, SeatId seat) {
    DrinkResolutionAdjustments adjustments;
    const SeatState& seat_state = state.seats[static_cast<size_t>(seat)];
    int32_t delta = 0;
    for (const CardInstance& card : seat_state.hand) {
        if (card.card_id == kDemonLiverId) {
            delta -= static_cast<int32_t>(card.rank);
        } else if (card.card_id == kBaddrunkId) {
            delta += static_cast<int32_t>(card.rank);
        }
    }
    adjustments.extra_alcohol_delta = delta;
    return adjustments;
}

} // namespace pgmp::pvp::card_exec
