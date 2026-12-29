#pragma once

#include "duel_state.hpp"
#include "duel_types.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace pgmp::pvp {

enum class TrickDenyReason : uint8_t {
    None = 0,
    InvalidItem,
    NotSelectable,
    RequiredAlcohol,
    FamRestriction,
    TrickTypeLocked,
    CoinShortage,
    Sealed,
    NoTargetGlass,
    NotAuthorized,
};

struct CardPlayRequest {
    SeatId actor = SeatId::Host;
    uint32_t instance_id = 0;
    int8_t target_glass = -1; // -1 if no glass target needed
    uint8_t coin_choice = 0;  // 0=Water(-3), 1=Hellspiritus(+9) for HeavenOrHell
};

struct CardPlayResult {
    bool accepted = false;
    TrickDenyReason deny_reason = TrickDenyReason::None;
    bool ends_card_phase = false;
    bool skips_actor_glass_pick = false;
    uint8_t actor_glass_picks = 1;
    uint8_t opponent_glass_picks = 1;
    bool transfer_turn_alcohol_to_opponent = false;
    bool coin_flip_override = false;
    std::string detail;
};

struct DrinkResolutionAdjustments {
    int32_t extra_alcohol_delta = 0;
    bool invert_alcohol = false;
    bool overkill_only_finish = false;
    int32_t overkill_reset_below_max = 6;
    bool halve_two_glass_gain = false;
};

struct RuleEvaluationSummary {
    int32_t coin_gain_mult = 1;
    int32_t coin_used_mult = 1;
    int32_t glass_alcohol_mult = 1;
    int32_t fam_gauge_mult = 1;
    int32_t trick_tax_cost = 0;
    int32_t brain_fog_req_bonus = 0;
    bool force_next_turn_rule_trigger = false;
    bool bottle_pool_strong_only = false;
    bool bottle_pool_armageddon = false;
    bool bottle_mix_water = false;
    bool bottle_mix_hellspiritus = false;
    bool bottle_mix_astarquila = false;
    bool overkill_only_active = false;
};

// Frozen boundary between DuelEngine (T4) and Card/Rule execution (T5).
class IEffectExecutor {
public:
    virtual ~IEffectExecutor() = default;

    // Effective required alcohol for a card instance under active rules/modifiers.
    virtual int32_t effective_card_required_alcohol(const DuelState& state,
                                                    SeatId seat,
                                                    const CardInstance& card) const = 0;

    // Validate whether seat may play this card right now.
    virtual TrickDenyReason can_play_card(const DuelState& state,
                                          const CardPlayRequest& req) const = 0;

    // Execute a validated card play on canonical state and append presentation events.
    virtual CardPlayResult execute_card(DuelState& state,
                                        const CardPlayRequest& req,
                                        std::vector<DuelEvent>& out_events) = 0;

    // Compute aggregate modifiers from state.active_rules for the current round.
    virtual RuleEvaluationSummary evaluate_active_rules(const DuelState& state) const = 0;

    // Apply round-start rule effects (Chaos Trick, Hangover, Limit, Prohibition, Astaquila halve).
    virtual void on_round_rules_activated(DuelState& state,
                                          std::vector<DuelEvent>& out_events) = 0;

    // Compute drinker-specific alcohol adjustments during DrinkResolve (status cards + active rules).
    virtual DrinkResolutionAdjustments compute_drink_adjustments(const DuelState& state,
                                                                 SeatId drinker_seat) const = 0;

    // Apply post-drink competitive/per-drinker rules (e.g., Femme's Blessing compare & max -10).
    virtual void on_post_drink_rules(DuelState& state,
                                     int32_t host_drank_degree,
                                     int32_t client_drank_degree,
                                     std::vector<DuelEvent>& out_events) = 0;

    // Pick a deterministic candidate Fam rule ID for proposal (returns 0 if none eligible).
    virtual uint32_t pick_rule_candidate(DuelState& state,
                                         SeatId triggering_seat,
                                         uint32_t exclude_rule_id) = 0;

    // Mode B client paid Fam-rule cast: validate & deduct client's own coins (non-refundable).
    virtual bool can_cast_paid_fam_rule(const DuelState& state,
                                        SeatId caster,
                                        uint32_t rule_id,
                                        int32_t* out_cost = nullptr) const = 0;

    virtual bool cast_paid_fam_rule(DuelState& state,
                                    SeatId caster,
                                    uint32_t rule_id,
                                    std::vector<DuelEvent>& out_events) = 0;
};

} // namespace pgmp::pvp
