#include "effect_ops.hpp"

#include "duel_catalog.hpp"

#include <algorithm>
#include <limits>

namespace pgmp::pvp::effect_ops {

namespace {

constexpr uint32_t kDemonLiverId = 101;
constexpr uint32_t kBaddrunkId = 201;

bool is_excluded(const std::vector<uint32_t>& excluded, uint32_t card_id) {
    return std::find(excluded.begin(), excluded.end(), card_id) != excluded.end();
}

bool is_active_card_def(uint32_t card_id, const std::vector<uint32_t>& excluded) {
    if (is_excluded(excluded, card_id)) {
        return false;
    }
    const CardDef* def = catalog::find_card(card_id);
    return def != nullptr && !def->is_status && def->pool != CardPool::Status;
}

uint32_t pick_weighted_card(DuelRng& rng,
                            const std::vector<uint32_t>& ids,
                            const std::vector<uint32_t>& weights) {
    if (ids.empty()) {
        return 0u;
    }
    uint64_t total = 0u;
    for (uint32_t weight : weights) {
        total += weight;
    }
    size_t index = 0u;
    if (total > 0u) {
        index = rng.weighted_index(RngStreamId::CardDraw, weights);
        if (index >= ids.size()) {
            index = 0u;
        }
    } else {
        const int64_t picked =
            rng.uniform_int(RngStreamId::CardDraw, 0, static_cast<int64_t>(ids.size() - 1u));
        index = static_cast<size_t>(picked);
    }
    return ids[index];
}

uint8_t rank_for_card(const SeatState& seat, uint32_t card_id, uint8_t fallback) {
    for (const CardRank& entry : seat.card_ranks) {
        if (entry.card_id == card_id && entry.rank >= 1u && entry.rank <= 4u) {
            return entry.rank;
        }
    }
    return fallback;
}

} // namespace

int32_t clamp_alcohol(int32_t value) {
    return clamp_alcohol(value, kGlassAlcoholMin, kGlassAlcoholMax);
}

int32_t clamp_alcohol(int32_t value, int32_t low, int32_t high) {
    if (high < low) {
        return low;
    }
    return std::max(low, std::min(high, value));
}

int32_t clamp_alcohol_nonnegative(int32_t value) {
    return value < 0 ? 0 : value;
}

int32_t clamp_glass_alcohol(int32_t value) {
    return clamp_alcohol(value, kGlassAlcoholMin, kGlassAlcoholMax);
}

uint32_t next_instance_id(const SeatState& seat) {
    uint32_t highest = 0u;
    for (const CardInstance& card : seat.hand) {
        highest = std::max(highest, card.instance_id);
    }
    if (highest == std::numeric_limits<uint32_t>::max()) {
        return highest;
    }
    return highest + 1u;
}

void recompute_active_status_offset(SeatState& seat) {
    int32_t offset = 0;
    for (const CardInstance& card : seat.hand) {
        const int32_t rank = static_cast<int32_t>(card.rank);
        if (card.card_id == kDemonLiverId) {
            offset -= rank;
        } else if (card.card_id == kBaddrunkId) {
            offset += rank;
        }
    }
    seat.active_status_offset = offset;
}

bool deduct_coins(SeatState& seat, int32_t amount) {
    if (amount <= 0) {
        return true;
    }
    if (seat.coins < amount) {
        return false;
    }
    seat.coins -= amount;
    return true;
}

bool seal_card(SeatState& seat, uint32_t instance_id, bool sealed) {
    for (CardInstance& card : seat.hand) {
        if (card.instance_id == instance_id) {
            card.sealed = sealed;
            return true;
        }
    }
    return false;
}

uint32_t add_status_card(SeatState& seat,
                         uint32_t card_id,
                         uint8_t rank,
                         uint8_t remaining_turns) {
    const CardDef* def = catalog::find_card(card_id);
    if (def == nullptr || !def->is_status) {
        return 0u;
    }
    CardInstance card;
    card.instance_id = next_instance_id(seat);
    card.card_id = card_id;
    card.rank = rank < 1u ? 1u : (rank > 4u ? 4u : rank);
    card.sealed = false;
    card.face_down = false;
    card.remaining_turns = remaining_turns;
    seat.hand.push_back(card);
    recompute_active_status_offset(seat);
    return card.instance_id;
}

void recompute_glass_final_alcohol(DuelState& state, size_t glass_index) {
    if (glass_index >= state.board.size()) {
        return;
    }
    GlassState& glass = state.board[glass_index];
    const DrinkDef* drink = catalog::find_drink(glass.drink_id);
    if (drink != nullptr && drink->ignore_glass_mult) {
        glass.final_alcohol =
            static_cast<int16_t>(clamp_glass_alcohol(static_cast<int32_t>(glass.base_alcohol)));
        return;
    }
    const int64_t multiplier =
        static_cast<int64_t>(glass.multiplier > 0 ? glass.multiplier : 1);
    const int64_t global = static_cast<int64_t>(
        state.glass_alcohol_mult > 0 ? state.glass_alcohol_mult : 1);
    const int64_t value =
        static_cast<int64_t>(glass.base_alcohol) * multiplier * global;
    glass.final_alcohol = static_cast<int16_t>(
        clamp_glass_alcohol(static_cast<int32_t>(
            std::max<int64_t>(kGlassAlcoholMin,
                              std::min<int64_t>(kGlassAlcoholMax, value)))));
}

bool modify_glass_multiplier(DuelState& state,
                             size_t glass_index,
                             int32_t factor,
                             bool increment_blessed) {
    if (glass_index >= state.board.size() || factor <= 0) {
        return false;
    }
    GlassState& glass = state.board[glass_index];
    if (glass.destroyed) {
        return false;
    }
    const int32_t base = glass.multiplier > 0 ? glass.multiplier : 1;
    glass.multiplier = base * factor;
    if (increment_blessed) {
        ++glass.blessed_count;
    }
    recompute_glass_final_alcohol(state, glass_index);
    return true;
}

bool transform_glass_drink(DuelState& state, size_t glass_index, uint32_t drink_id) {
    if (glass_index >= state.board.size()) {
        return false;
    }
    const DrinkDef* drink = catalog::find_drink(drink_id);
    if (drink == nullptr) {
        return false;
    }
    GlassState& glass = state.board[glass_index];
    if (glass.destroyed) {
        return false;
    }
    glass.drink_id = drink_id;
    glass.base_alcohol = drink->alcohol;
    recompute_glass_final_alcohol(state, glass_index);
    return true;
}

bool destroy_glass(DuelState& state, size_t glass_index) {
    if (glass_index >= state.board.size()) {
        return false;
    }
    state.board[glass_index].destroyed = true;
    return true;
}

bool reveal_glass(DuelState& state, size_t glass_index, SeatId seat) {
    if (glass_index >= state.board.size()) {
        return false;
    }
    const uint8_t bit = static_cast<uint8_t>(1u << static_cast<unsigned>(seat));
    state.board[glass_index].opened_by_mask |= bit;
    return true;
}

uint32_t draw_random_active_card_id(const SeatState& seat,
                                    DuelRng& rng,
                                    const std::vector<uint32_t>& excluded) {
    std::vector<uint32_t> ids;
    std::vector<uint32_t> weights;
    for (uint32_t card_id : seat.unlocked_card_ids) {
        if (!is_active_card_def(card_id, excluded)) {
            continue;
        }
        const CardDef* def = catalog::find_card(card_id);
        ids.push_back(card_id);
        weights.push_back(def->weight);
    }
    if (!ids.empty()) {
        const uint32_t picked = pick_weighted_card(rng, ids, weights);
        if (picked != 0u) {
            return picked;
        }
    }
    ids.clear();
    weights.clear();
    for (size_t i = 0; i < catalog::card_count(); ++i) {
        const CardDef& def = catalog::cards()[i];
        if (def.is_status || def.pool == CardPool::Status ||
            is_excluded(excluded, def.id)) {
            continue;
        }
        ids.push_back(def.id);
        weights.push_back(def.weight);
    }
    return pick_weighted_card(rng, ids, weights);
}

void replace_hand_random(SeatState& seat,
                         DuelRng& rng,
                         const std::vector<uint32_t>& excluded) {
    for (CardInstance& card : seat.hand) {
        const CardDef* old_def = catalog::find_card(card.card_id);
        if (old_def != nullptr && old_def->is_status) {
            continue;
        }
        const uint32_t picked = draw_random_active_card_id(seat, rng, excluded);
        if (picked == 0u) {
            continue;
        }
        const uint8_t rank = rank_for_card(seat, picked, card.rank);
        card.card_id = picked;
        card.rank = rank;
        card.sealed = false;
        card.face_down = false;
        card.remaining_turns = 0u;
    }
    recompute_active_status_offset(seat);
}

void append_event(DuelState& state,
                  std::vector<DuelEvent>& out_events,
                  uint32_t kind,
                  SeatId actor,
                  SeatId target,
                  int64_t arg0,
                  int64_t arg1,
                  int64_t arg2) {
    DuelEvent event;
    event.event_id = ++state.last_event_id;
    event.revision = state.revision;
    event.kind = kind;
    event.actor_seat = actor;
    event.target_seat = target;
    event.arg0 = arg0;
    event.arg1 = arg1;
    event.arg2 = arg2;
    out_events.push_back(event);
}

} // namespace pgmp::pvp::effect_ops
