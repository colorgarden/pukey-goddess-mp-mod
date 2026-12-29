#include "duel_engine.hpp"

#include "duel_catalog.hpp"
#include "duel_hash.hpp"
#include "effect_ops.hpp"

#include <algorithm>
#include <array>

namespace pgmp::pvp::engine_detail {

namespace {

uint8_t rank_for_card(const SeatState& seat, uint32_t card_id) {
    for (const CardRank& entry : seat.card_ranks) {
        if (entry.card_id == card_id) {
            return (entry.rank >= 1u && entry.rank <= 4u) ? entry.rank : 1u;
        }
    }
    return 1u;
}

uint32_t pick_drink_by_strength(DuelState& state,
                                bool strong,
                                const std::vector<uint32_t>& pool) {
    std::vector<uint32_t> filtered;
    for (uint32_t id : pool) {
        const DrinkDef* def = catalog::find_drink(id);
        if (def == nullptr) continue;
        const bool is_strong = def->alcohol >= kStrongDrinkDelta;
        if (is_strong == strong) {
            filtered.push_back(id);
        }
    }
    const std::vector<uint32_t>& src = filtered.empty() ? pool : filtered;
    if (src.empty()) {
        return strong ? 20u : 10u;
    }
    const size_t idx = static_cast<size_t>(
        state.rng.uniform_int(RngStreamId::Dish, 0, static_cast<int64_t>(src.size() - 1)));
    return src[idx];
}

void collect_unlocked_drink_pool(const DuelState& state,
                                 const RuleEvaluationSummary& summary,
                                 std::vector<uint32_t>& out_pool) {
    out_pool.clear();
    if (summary.bottle_pool_armageddon) {
        out_pool.push_back(30u); // Water (-3)
        out_pool.push_back(40u); // Hellspiritus (+9)
        return;
    }
    for (const SeatState& seat : state.seats) {
        for (uint32_t id : seat.unlocked_drink_ids) {
            const DrinkDef* def = catalog::find_drink(id);
            if (def == nullptr || def->transform_only) continue;
            if (summary.bottle_pool_strong_only && def->alcohol < kStrongDrinkDelta) continue;
            insert_sorted_unique(out_pool, id);
        }
    }
    if (out_pool.empty()) {
        if (!summary.bottle_pool_strong_only) {
            out_pool.push_back(10u);
        }
        out_pool.push_back(20u);
    }
    if (summary.bottle_mix_water && !summary.bottle_pool_strong_only) {
        insert_sorted_unique(out_pool, 30u);
    }
    if (summary.bottle_mix_hellspiritus) {
        insert_sorted_unique(out_pool, 40u);
    }
    if (summary.bottle_mix_astarquila) {
        insert_sorted_unique(out_pool, 120u);
    }
}

void push_card_with_overflow(DuelState& state,
                             SeatState& seat,
                             uint32_t card_id,
                             std::vector<DuelEvent>& events) {
    const CardDef* def = catalog::find_card(card_id);
    if (def == nullptr) return;
    if (seat.base_hand_limit > 0 &&
        static_cast<int32_t>(seat.hand.size()) >= seat.base_hand_limit) {
        seat.discard_card_ids.push_back(card_id);
        const int32_t reward = 10 * std::max(1, state.coin_gain_mult);
        seat.coins += reward;
        effect_ops::append_event(state, events, engine_event::CardsDrawn, seat.seat, seat.seat,
                                 static_cast<int64_t>(card_id), 1 /*overflow*/, reward);
        return;
    }
    CardInstance inst;
    inst.instance_id = effect_ops::next_instance_id(seat);
    inst.card_id = card_id;
    inst.rank = rank_for_card(seat, card_id);
    inst.sealed = false;
    inst.face_down = false;
    inst.remaining_turns = def->is_status ? 2u : 0u;
    seat.hand.push_back(inst);
    effect_ops::append_event(state, events, engine_event::CardsDrawn, seat.seat, seat.seat,
                             static_cast<int64_t>(card_id), 0, static_cast<int64_t>(inst.instance_id));
}

uint32_t draw_base_card_id(DuelState& state) {
    // Base weights verified from game data: Check=70, DoubleFist=20, CoolOff=10.
    static const std::vector<uint32_t> kWeights = {70u, 20u, 10u};
    static const std::array<uint32_t, 3> kIds = {1u, 2u, 3u};
    const size_t idx = state.rng.weighted_index(RngStreamId::CardDraw, kWeights);
    return kIds[idx < kIds.size() ? idx : 0u];
}

} // namespace

void insert_sorted_unique(std::vector<uint32_t>& vec, uint32_t id) {
    auto it = std::lower_bound(vec.begin(), vec.end(), id);
    if (it == vec.end() || *it != id) {
        vec.insert(it, id);
    }
}

void ensure_default_seat_unlocks(SeatState& seat) {
    if (seat.drinker.alcohol_max <= 0) {
        seat.drinker.alcohol_max = 15;
    }
    if (!seat.cap.has_player_kit) {
        return;
    }
    if (seat.base_hand_limit <= 0) {
        seat.base_hand_limit = 3;
    }
    if (seat.unlocked_drink_ids.empty()) {
        seat.unlocked_drink_ids = {10u, 20u};
    } else {
        std::sort(seat.unlocked_drink_ids.begin(), seat.unlocked_drink_ids.end());
        seat.unlocked_drink_ids.erase(
            std::unique(seat.unlocked_drink_ids.begin(), seat.unlocked_drink_ids.end()),
            seat.unlocked_drink_ids.end());
    }
    if (seat.unlocked_card_ids.empty()) {
        seat.unlocked_card_ids = {1u, 2u, 3u};
    } else {
        std::sort(seat.unlocked_card_ids.begin(), seat.unlocked_card_ids.end());
        seat.unlocked_card_ids.erase(
            std::unique(seat.unlocked_card_ids.begin(), seat.unlocked_card_ids.end()),
            seat.unlocked_card_ids.end());
    }
}

void draw_dish_bottles(DuelState& state,
                       const RuleEvaluationSummary& summary,
                       std::vector<DuelEvent>& events) {
    std::vector<uint32_t> pool;
    collect_unlocked_drink_pool(state, summary, pool);

    // 45% 1 strong + 2 weak, 45% 2 strong + 1 weak, 5% 3 weak, 5% 3 strong
    static const std::vector<uint32_t> kPatternWeights = {45u, 45u, 5u, 5u};
    static const std::array<int, 4> kStrongCounts = {1, 2, 0, 3};
    const size_t pat = state.rng.weighted_index(RngStreamId::Dish, kPatternWeights);
    const int strong_n = summary.bottle_pool_strong_only ? 3 : kStrongCounts[pat];

    for (int i = 0; i < 3; ++i) {
        const bool want_strong = i < strong_n;
        state.dish_drink_ids[static_cast<size_t>(i)] =
            pick_drink_by_strength(state, want_strong, pool);
    }

    // Ensure rule-mixed special drinks appear at least once when active.
    if (summary.bottle_mix_astarquila) {
        state.dish_drink_ids[2] = 120u;
    } else if (summary.bottle_mix_hellspiritus) {
        state.dish_drink_ids[2] = 40u;
    } else if (summary.bottle_mix_water && !summary.bottle_pool_strong_only) {
        state.dish_drink_ids[2] = 30u;
    }

    effect_ops::append_event(state, events, engine_event::DishDrawn, SeatId::Host, SeatId::Host,
                             static_cast<int64_t>(state.dish_drink_ids[0]),
                             static_cast<int64_t>(state.dish_drink_ids[1]),
                             static_cast<int64_t>(state.dish_drink_ids[2]));
}

void populate_and_shuffle_board(DuelState& state,
                                const RuleEvaluationSummary& summary,
                                std::vector<DuelEvent>& events) {
    (void)events;
    std::array<uint32_t, 3> order = state.dish_drink_ids;
    // Fisher-Yates shuffle on RngStreamId::Shuffle.
    for (int i = 2; i > 0; --i) {
        const size_t j =
            static_cast<size_t>(state.rng.uniform_int(RngStreamId::Shuffle, 0, i));
        std::swap(order[static_cast<size_t>(i)], order[j]);
    }
    const int32_t asta_deg =
        state.mode == PvpMode::ModeA_Symmetric
            ? std::max(state.seats[0].drinker.alcohol_current,
                       state.seats[1].drinker.alcohol_current)
            : state.seats[1].drinker.alcohol_current;

    for (size_t i = 0; i < 3; ++i) {
        GlassState g{};
        g.slot = static_cast<uint8_t>(i);
        g.drink_id = order[i];
        const DrinkDef* def = catalog::find_drink(g.drink_id);
        int32_t base = def != nullptr ? static_cast<int32_t>(def->alcohol) : 0;
        if (def != nullptr && def->follows_bartender) {
            base = asta_deg;
        }
        g.base_alcohol = static_cast<int16_t>(effect_ops::clamp_glass_alcohol(base));
        g.multiplier = 1;
        g.opened_by_mask = 0;
        g.selected_by_mask = 0;
        g.destroyed = false;
        g.blessed_count = 0;
        state.board[i] = g;
        state.glass_alcohol_mult = summary.glass_alcohol_mult;
        effect_ops::recompute_glass_final_alcohol(state, i);
    }
}

void draw_cards_for_seat(DuelState& state,
                         SeatId seat_id,
                         const std::vector<uint32_t>& drunk_drink_ids,
                         std::vector<DuelEvent>& events) {
    SeatState& seat = state.seats[static_cast<size_t>(seat_id)];
    if (!seat.cap.has_player_kit) return;
    for (uint32_t drink_id : drunk_drink_ids) {
        push_card_with_overflow(state, seat, draw_base_card_id(state), events);
        const DrinkDef* def = catalog::find_drink(drink_id);
        if (def != nullptr && def->card_id != 0u) {
            push_card_with_overflow(state, seat, def->card_id, events);
        }
    }
}

void grant_initial_hand_cards(DuelState& state,
                              SeatId seat_id,
                              std::vector<DuelEvent>& events) {
    SeatState& seat = state.seats[static_cast<size_t>(seat_id)];
    if (!seat.cap.has_player_kit) return;
    for (int32_t i = 0; i < seat.initial_hand_count; ++i) {
        push_card_with_overflow(state, seat, draw_base_card_id(state), events);
    }
}

SeatId dish_decision_owner(const DuelState& state) {
    if (state.mode == PvpMode::ModeB_ClientFam) {
        return SeatId::Host; // Mode B: only Host may reroll dish.
    }
    return state.first_seat; // Mode A: current first selector decides dish.
}

SeatId rule_proposal_owner(const DuelState& state, SeatId triggering_seat) {
    if (state.mode == PvpMode::ModeB_ClientFam) {
        return SeatId::Host; // Mode B: Host accepts/rerolls Fam rule proposals.
    }
    return triggering_seat; // Mode A: triggering seat decides its proposal.
}

void set_pending_decision(DuelState& state,
                          SeatId owner,
                          uint32_t kind,
                          const std::vector<uint32_t>& option_ids) {
    state.pending_decision.decision_id += 1u;
    state.pending_decision.seat = owner;
    state.pending_decision.kind = kind;
    state.pending_decision.option_ids = option_ids;
    state.pending_decision.active = !option_ids.empty();
    state.pending_decision.context_hash = compute_duel_hash(state);
}

} // namespace pgmp::pvp::engine_detail
