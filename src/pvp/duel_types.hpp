#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pgmp::pvp {

// Pure deterministic DuelCore types. No LP field exists anywhere in this model.

enum class SeatId : uint8_t { Host = 0, Client = 1 };

inline constexpr SeatId other_seat(SeatId seat) {
    return seat == SeatId::Host ? SeatId::Client : SeatId::Host;
}

enum class PvpMode : uint8_t { ModeA_Symmetric = 0, ModeB_ClientFam = 1 };

enum class DuelPhase : uint8_t {
    Idle = 0,
    RoundPrepare,
    CoinFlip,
    DishDecision,
    CardPhaseFirst,
    CardPhaseSecond,
    GlassCommitFirst,
    GlassCommitSecond,
    GlassReveal,
    DrinkResolve,
    RuleProposal,
    RoundEnd,
    MatchEnd,
};

enum class RngStreamId : uint8_t {
    Dish = 0,
    Shuffle,
    Coin,
    CardDraw,
    RuleCandidate,
    RandomTarget,
    DecisionRoll,
    Count,
};

constexpr size_t kRngStreamCount = static_cast<size_t>(RngStreamId::Count);

enum class AlcoholState : uint8_t { Small = 0, Middle = 1, Large = 2 };
enum class RankReqMode : uint8_t { Fixed = 0, OffsetFromMax = 1 };
enum class RuleCategory : uint8_t { Rule = 0, Bottle = 1, Card = 2, Other = 3 };
enum class RuleScope : uint8_t { Shared = 0, Competitive = 1, PerDrinker = 2 };
enum class CardPool : uint8_t { Base = 0, Special = 1, Status = 2 };
enum class MatchOutcome : uint8_t { Ongoing = 0, HostWin = 1, ClientWin = 2, Draw = 3, Aborted = 4 };

// Binary-verified constants.
constexpr int32_t kGlassAlcoholMin = -99;
constexpr int32_t kGlassAlcoholMax = 99;
constexpr uint8_t kMaxTotalTp = 3;
constexpr int32_t kStrongDrinkDelta = 5;

inline AlcoholState classify_alcohol_state(int32_t current, int32_t max) {
    if (max <= 0 || current <= 0) {
        return AlcoholState::Small;
    }
    const int64_t c = static_cast<int64_t>(current);
    const int64_t m = static_cast<int64_t>(max);
    if (c * 10 <= m * 2) {
        return AlcoholState::Small;
    }
    if (c * 10 <= m * 6) {
        return AlcoholState::Middle;
    }
    return AlcoholState::Large;
}

inline bool is_strong_drink_delta(int32_t total_delta) {
    return total_delta >= kStrongDrinkDelta;
}

struct SeatCapability {
    bool has_player_kit = false;
    bool can_play_cards = false;
    bool can_reroll_dish = false;
    bool can_accept_or_change_rule = false;
    bool can_cast_paid_fam_rule = false;
    bool can_pick_glass = false;
};

inline SeatCapability make_seat_capability(SeatId seat, PvpMode mode) {
    if (mode == PvpMode::ModeB_ClientFam && seat == SeatId::Client) {
        return SeatCapability{false, false, false, false, true, true};
    }
    return SeatCapability{true, true, true, true, true, true};
}

struct CardInstance {
    uint32_t instance_id = 0;
    uint32_t card_id = 0;
    uint8_t rank = 1;
    bool sealed = false;
    bool face_down = false;
    uint8_t remaining_turns = 0; // 0 = permanent/active, >0 = status
};

struct CardRank {
    uint32_t card_id = 0;
    uint8_t rank = 1;
};

struct DrinkerStateCore {
    int32_t alcohol_current = 0;
    int32_t alcohol_previous = 0;
    int32_t alcohol_max = 0;
    uint8_t total_tp = 0;
    int32_t total_alcohol_consumed = 0;
    bool busted = false;
    bool overkill = false;
    AlcoholState alcohol_state = AlcoholState::Small;
    bool last_drink_strong = false;
};

struct SeatState {
    SeatId seat = SeatId::Host;
    std::string name;
    SeatCapability cap;
    DrinkerStateCore drinker;
    int32_t coins = 0;
    uint32_t level = 0;
    uint32_t xp = 0;
    int32_t base_hand_limit = 0;
    int32_t initial_hand_count = 0;
    uint32_t cup_counter = 0;
    std::vector<uint32_t> unlocked_drink_ids;
    std::vector<uint32_t> unlocked_card_ids;
    std::vector<CardRank> card_ranks;
    std::vector<CardInstance> hand;
    std::vector<uint32_t> discard_card_ids;
    std::vector<uint32_t> played_cards_this_round;
    int32_t active_status_offset = 0;
    uint32_t glasses_drunk_this_match = 0;
    uint32_t free_rerolls_used_this_turn = 0;
    uint32_t rerolls_this_turn = 0;
    uint32_t locked_card_id_this_turn = 0;
};

struct GlassState {
    uint8_t slot = 0; // 0..2
    uint32_t drink_id = 0;
    int16_t base_alcohol = 0;
    int16_t final_alcohol = 0;
    int32_t multiplier = 0;
    uint8_t opened_by_mask = 0;
    uint8_t selected_by_mask = 0;
    bool destroyed = false;
    uint32_t blessed_count = 0;
};

inline std::array<SeatState, 2> default_seat_states() {
    std::array<SeatState, 2> seats{};
    seats[1].seat = SeatId::Client;
    return seats;
}

inline std::array<GlassState, 3> default_board_state() {
    std::array<GlassState, 3> board{};
    board[1].slot = 1;
    board[2].slot = 2;
    return board;
}

struct PendingDecision {
    uint32_t decision_id = 0;
    SeatId seat = SeatId::Host;
    uint32_t kind = 0;
    uint64_t context_hash = 0;
    std::vector<uint32_t> option_ids;
    bool active = false;
};

struct DuelEvent {
    uint64_t event_id = 0;
    uint64_t revision = 0;
    uint32_t kind = 0;
    SeatId actor_seat = SeatId::Host;
    SeatId target_seat = SeatId::Host;
    int64_t arg0 = 0;
    int64_t arg1 = 0;
    int64_t arg2 = 0;
};

} // namespace pgmp::pvp
