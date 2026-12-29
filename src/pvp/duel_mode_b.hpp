#pragma once

#include "duel_engine.hpp"
#include "duel_state.hpp"
#include "duel_types.hpp"
#include "effect_api.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace pgmp::pvp {

// Sorted paid Fam-rule candidate for the Mode B Client HUD.
struct FamRuleCastOption {
    uint32_t rule_id = 0;
    int32_t cost = 0;
    bool affordable = false;
};

enum class ModeBOptionKind : uint8_t {
    DishAccept = 0,
    DishReroll,
    CardPlay,
    CardPass,
    GlassPick,
    RuleAccept,
    RuleReroll,
    PaidFamRuleCast,
};

struct ModeBDecisionOption {
    ModeBOptionKind kind = ModeBOptionKind::DishAccept;
    int32_t option_id = 0; // card instance id / glass slot / rule id
    int32_t cost = 0;
    bool enabled = false;
};

// Explicit Mode B (Host = original Player, Client = original Fam/Bartender)
// seat policy, decision router, and UI option projection.
class ModeBPolicy {
public:
    explicit ModeBPolicy(IEffectExecutor* effects = nullptr);

    // Returns true when the intent is legal under Mode B seat ownership.
    // On false, writes a non-empty human-readable reason if reason != nullptr.
    bool validate_intent(const DuelState& state,
                         const DuelIntent& intent,
                         std::string* reason = nullptr) const;

    // Returns all 16 catalog rules sorted by rule_id with scaled cost and
    // affordability for the caster's own wallet.
    std::vector<FamRuleCastOption> list_castable_fam_rules(const DuelState& state,
                                                           SeatId caster) const;

    // Typed options for the seat's currently pending decision only.
    // Client never receives card/dish/rule economy options; Host never receives
    // Fam (Client) glass picks.
    std::vector<ModeBDecisionOption> build_mode_b_decision_options(const DuelState& state,
                                                                   SeatId seat) const;

    // Validates with Mode B policy first, then delegates to DuelEngine.
    TransitionResult submit_checked(DuelEngine& engine,
                                    DuelState& state,
                                    const DuelIntent& intent) const;

    // Native Bartender AI is disabled in every PvP mode.
    static bool native_ai_allowed(const DuelState& state);

private:
    IEffectExecutor* effects_ = nullptr;
};

} // namespace pgmp::pvp
