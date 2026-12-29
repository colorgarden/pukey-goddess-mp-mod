#pragma once

#include "duel_state.hpp"
#include "duel_types.hpp"
#include "effect_api.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace pgmp::pvp {

namespace engine_event {
constexpr uint32_t MatchStarted = 100;
constexpr uint32_t RoundPrepared = 101;
constexpr uint32_t CoinFlipped = 102;
constexpr uint32_t DishDrawn = 103;
constexpr uint32_t DishAccepted = 104;
constexpr uint32_t DishRerolled = 105;
constexpr uint32_t CardPhaseEnded = 106;
constexpr uint32_t GlassCommitted = 107;
constexpr uint32_t GlassesRevealed = 108;
constexpr uint32_t Drank = 109;
constexpr uint32_t Busted = 110;
constexpr uint32_t LastCallReset = 111;
constexpr uint32_t RuleProposed = 112;
constexpr uint32_t RuleAccepted = 113;
constexpr uint32_t RuleRerolled = 114;
constexpr uint32_t CardsDrawn = 115;
constexpr uint32_t MatchEnded = 116;
constexpr uint32_t MatchAborted = 117;
} // namespace engine_event

enum class DuelIntentKind : uint8_t {
    AcceptDish = 0,
    RerollDish,
    PlayCard,
    PassCardPhase,
    CommitGlassPick,
    AcceptRuleProposal,
    RerollRuleProposal,
    CastPaidFamRule,
    AbortMatch,
};

struct DuelIntent {
    SeatId seat = SeatId::Host;
    uint64_t expected_revision = 0;
    uint64_t idempotency_key = 0;
    uint32_t decision_id = 0;
    DuelIntentKind kind = DuelIntentKind::PassCardPhase;
    int32_t arg0 = 0; // card instance_id / glass slot / rule_id
    int32_t arg1 = -1; // target glass slot
    int32_t arg2 = 0; // coin choice (0=Water, 1=Hellspiritus)
};

struct TransitionResult {
    bool accepted = false;
    std::string reject_reason;
    uint64_t new_revision = 0;
    uint64_t state_hash = 0;
    std::vector<DuelEvent> events;
};

struct RoundPickModifiers {
    uint8_t glass_picks = 1;
    bool skip_pick = false;
    bool transfer_to_opponent = false;
    bool halve_two_glass = false;
};

// Policy helpers implemented in duel_mode_a.cpp (shared with Mode B).
namespace engine_detail {
void ensure_default_seat_unlocks(SeatState& seat);
void insert_sorted_unique(std::vector<uint32_t>& vec, uint32_t id);
void draw_dish_bottles(DuelState& state,
                       const RuleEvaluationSummary& summary,
                       std::vector<DuelEvent>& events);
void populate_and_shuffle_board(DuelState& state,
                                const RuleEvaluationSummary& summary,
                                std::vector<DuelEvent>& events);
void draw_cards_for_seat(DuelState& state,
                         SeatId seat_id,
                         const std::vector<uint32_t>& drunk_drink_ids,
                         std::vector<DuelEvent>& events);
void grant_initial_hand_cards(DuelState& state,
                              SeatId seat_id,
                              std::vector<DuelEvent>& events);
SeatId dish_decision_owner(const DuelState& state);
SeatId rule_proposal_owner(const DuelState& state, SeatId triggering_seat);
void set_pending_decision(DuelState& state,
                          SeatId owner,
                          uint32_t kind,
                          const std::vector<uint32_t>& option_ids);
} // namespace engine_detail

class DuelEngine {
public:
    explicit DuelEngine(IEffectExecutor* effects = nullptr);

    bool start_match(DuelState& state,
                     uint64_t seed,
                     PvpMode mode,
                     std::vector<DuelEvent>& out_events);

    TransitionResult submit_intent(DuelState& state, const DuelIntent& intent);

    void reset_transient_round_state();

    const std::array<RoundPickModifiers, 2>& pick_modifiers() const { return pick_mods_; }

private:
    void begin_round(DuelState& state, std::vector<DuelEvent>& events);
    void enter_card_or_glass_phase(DuelState& state, std::vector<DuelEvent>& events);
    void enter_glass_commit_phase(DuelState& state,
                                  bool first_slot,
                                  std::vector<DuelEvent>& events);
    void resolve_glass_reveal_and_drink(DuelState& state, std::vector<DuelEvent>& events);
    void advance_after_drink_resolve(DuelState& state,
                                     const RuleEvaluationSummary& summary,
                                     std::vector<DuelEvent>& events);
    void start_next_rule_proposal_or_end_round(DuelState& state,
                                               std::vector<DuelEvent>& events);
    void finish_round_and_start_next(DuelState& state, std::vector<DuelEvent>& events);

    RuleEvaluationSummary evaluate_rules(const DuelState& state) const;
    uint32_t pick_rule_candidate(DuelState& state, SeatId seat, uint32_t exclude_id);
    std::vector<uint32_t> available_glass_slots(const DuelState& state,
                                                int8_t excluded_slot) const;

    IEffectExecutor* effects_ = nullptr;
    std::array<RoundPickModifiers, 2> pick_mods_{};
    std::array<std::vector<uint32_t>, 2> last_round_drunk_ids_{};
    std::vector<SeatId> queued_proposal_seats_;
    bool force_next_round_trigger_ = false;
};

} // namespace pgmp::pvp
