#pragma once

#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

namespace pgmp::pvp {

enum class StageLifecycleState {
    Uninitialized,
    Prepared,
    Bound,
    Active,
    Paused,
    TearingDown,
    Failed,
};

enum class StageSeatView { Host, Client };
enum class StageMode { ModeA_Symmetric, ModeB_ClientFam };

enum class StagePhase {
    LobbyIdle,
    RoundPrepare,
    CoinFlip,
    DishDecision,
    CardPhaseHost,
    CardPhaseClient,
    GlassCommitFirst,
    GlassCommitSecond,
    GlassReveal,
    DrinkResolve,
    FamRuleProposal,
    RoundEnd,
    MatchEnd,
    Paused,
};

enum class StageCueKind {
    PhaseBanner,
    CoinFlipAnim,
    DishShowcase,
    GlassShuffle,
    CardPlayedAnim,
    GlassSelectHidden,
    GlassRevealAnim,
    DrinkAnim,
    FamRuleCutIn,
    BustAnim,
    MatchResultBanner,
    NeutralTransition,
};

enum class StageInputKind {
    DishAccept,
    DishReroll,
    PlayCard,
    EndCardPhase,
    PickGlass,
    AcceptRule,
    RerollRule,
    CastPaidFamRule,
    InviteSend,
    InviteAccept,
    InviteReject,
    LeaveMatch,
};

enum class NativeMutationKind {
    ProgressionWrite,
    SaveWrite,
    NativeRngCall,
    NativeMatchAdvance,
    SubsystemRegistration,
};

enum class DecisionKind {
    None,
    DishReroll,
    CardPlay,
    GlassPick,
    RuleDecision,
    PaidFamRule,
};

struct GlassView {
    int32_t slot_index = 0;
    int32_t drink_id = 0;
    bool visible_to_viewer = false;
    float multiplier = 1.0f;
    bool selected_by_local = false;
    bool selected_by_remote = false;
    bool opened = false;
};

struct CardView {
    int32_t card_id = 0;
    int32_t rank = 0;
    int32_t required_alcohol = 0;
    bool playable = false;
    bool sealed = false;
    bool face_down = false;
    bool is_status = false;
    int32_t remaining_turns = 0;
};

struct SeatHudView {
    std::string name;
    bool seat_is_local = false;
    bool has_player_kit = false;
    int32_t alcohol_current = 0;
    int32_t alcohol_max = 0;
    int32_t alcohol_state = 0;
    int32_t tp = 0;
    int32_t coins = 0;
    int32_t hand_count = 0;
    int32_t cup_counter = 0;
    bool busted = false;
    bool overkill = false;
};

struct RuleView {
    int32_t rule_id = 0;
    bool pending_next_round = false;
    int32_t cost = 0;
};

struct DecisionPromptView {
    uint64_t request_id = 0;
    bool for_local_seat = false;
    DecisionKind kind = DecisionKind::None;
    uint64_t revision = 0;
    std::vector<int32_t> option_ids;
    std::vector<std::string> option_labels;
};

struct StageFrame {
    uint64_t match_id = 0;
    uint64_t revision = 0;
    StageMode mode = StageMode::ModeA_Symmetric;
    StageSeatView viewer_seat = StageSeatView::Host;
    StagePhase phase = StagePhase::LobbyIdle;
    int32_t turn = 0;
    StageSeatView first_seat = StageSeatView::Host;
    SeatHudView local_seat_hud;
    SeatHudView remote_seat_hud;
    std::vector<GlassView> board_glasses;
    std::vector<CardView> local_hand;
    std::vector<RuleView> active_rules;
    std::vector<RuleView> pending_rules;
    DecisionPromptView prompt;
    bool paused = false;
    std::string pause_reason;
    std::string result_summary;
};

struct StageCue {
    uint64_t cue_id = 0;
    uint64_t revision = 0;
    StageCueKind kind = StageCueKind::NeutralTransition;
    StageSeatView actor_seat = StageSeatView::Host;
    int32_t primary_id = 0;
    int32_t secondary_id = 0;
    float value = 0.0f;
    bool supported_hint = true;
};

struct StageInputEvent {
    uint64_t input_id = 0;
    uint64_t expected_revision = 0;
    uint64_t request_id = 0;
    StageInputKind kind = StageInputKind::LeaveMatch;
    int32_t arg0 = 0;
    int32_t arg1 = 0;
    int32_t arg2 = 0;
};

struct NativeMutationAttempt {
    NativeMutationKind kind = NativeMutationKind::ProgressionWrite;
    std::string detail;
};

class IStageAdapter {
public:
    virtual ~IStageAdapter() = default;

    virtual bool prepare(StageMode mode, StageSeatView viewer) = 0;
    virtual bool bind() = 0;
    virtual bool present(const StageFrame& frame) = 0;
    virtual bool enqueue_cue(const StageCue& cue) = 0;
    virtual bool poll_input(StageInputEvent& out) = 0;
    virtual void teardown() = 0;
    virtual StageLifecycleState state() const = 0;
    virtual const std::string& last_error() const = 0;
};

// Pure PvP presentation fence: idempotent cue/input dispatch and native-mutation denial.
class StagePresentationFence {
public:
    void set_fencing_active(bool active) { fencing_active_ = active; }
    bool fencing_active() const { return fencing_active_; }

    bool allow_cue(const StageCue& cue, StageCue& out) {
        if (seen_cue_ids_.count(cue.cue_id) != 0) {
            return false;
        }
        seen_cue_ids_.insert(cue.cue_id);
        out = cue;
        if (!out.supported_hint) {
            out.kind = StageCueKind::NeutralTransition;
        }
        return true;
    }

    bool input_allowed_now(const StageInputEvent& input,
                           const StageFrame& frame,
                           StageLifecycleState lifecycle) const {
        if (lifecycle != StageLifecycleState::Active) {
            return false;
        }
        if (frame.paused) {
            return false;
        }
        return input.expected_revision == frame.revision;
    }

    bool accept_input(const StageInputEvent& input,
                      const StageFrame& frame,
                      StageLifecycleState lifecycle) {
        if (!input_allowed_now(input, frame, lifecycle)) {
            return false;
        }
        if (seen_input_ids_.count(input.input_id) != 0) {
            return false;
        }
        seen_input_ids_.insert(input.input_id);
        return true;
    }

    bool guard_native_mutation(const NativeMutationAttempt& attempt) {
        if (!fencing_active_) {
            return true;
        }
        violations_.push_back(attempt);
        return false;
    }

    const std::vector<NativeMutationAttempt>& violations() const { return violations_; }

    void clear_violations() { violations_.clear(); }

    void reset() {
        seen_cue_ids_.clear();
        seen_input_ids_.clear();
        violations_.clear();
    }

private:
    bool fencing_active_ = false;
    std::unordered_set<uint64_t> seen_cue_ids_;
    std::unordered_set<uint64_t> seen_input_ids_;
    std::vector<NativeMutationAttempt> violations_;
};

} // namespace pgmp::pvp
