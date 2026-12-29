#pragma once

#include "duel_engine.hpp"
#include "stage_api.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace pgmp::pvp {

inline StageMode to_stage_mode(PvpMode mode) {
    return mode == PvpMode::ModeB_ClientFam ? StageMode::ModeB_ClientFam
                                             : StageMode::ModeA_Symmetric;
}

inline StageSeatView to_stage_seat(SeatId seat) {
    return seat == SeatId::Client ? StageSeatView::Client : StageSeatView::Host;
}

inline SeatId to_seat_id(StageSeatView view) {
    return view == StageSeatView::Client ? SeatId::Client : SeatId::Host;
}

// Deterministic projection of canonical DuelState into the viewer's StageFrame.
// Remote hand contents are never exposed (only remote_seat_hud.hand_count).
StageFrame project_stage_frame(const DuelState& state,
                               SeatId viewer_seat,
                               const IEffectExecutor* effects,
                               const std::string& pause_reason = std::string());

// Maps engine and effect event tags onto presentation cues. Unknown events
// degrade to StageCueKind::NeutralTransition with supported_hint = false.
StageCue translate_duel_event_to_cue(const DuelEvent& ev, SeatId viewer_seat);

// Validates that a fenced input belongs to the viewer's local turn/capability.
bool validate_local_stage_input(const StageInputEvent& input,
                                const DuelState& state,
                                SeatId viewer_seat);

// Translates a StageInputEvent into a canonical DuelIntent (no validation).
bool translate_stage_input(const StageInputEvent& input,
                           const DuelState& state,
                           SeatId viewer_seat,
                           DuelIntent& out_intent);

class StageDirector {
public:
    StageDirector(IStageAdapter& adapter, SeatId viewer_seat);
    StageDirector(IStageAdapter* adapter, SeatId viewer_seat);

    void set_adapter(IStageAdapter* adapter) { adapter_ = adapter; }
    IStageAdapter* adapter() const { return adapter_; }

    bool prepare(StageMode mode);
    bool bind();
    void teardown();

    bool sync_state(const DuelState& state,
                    const IEffectExecutor* effects = nullptr,
                    const std::string& pause_reason = std::string());

    size_t dispatch_events(const std::vector<DuelEvent>& events);

    bool poll_intent(const DuelState& state, DuelIntent& out_intent);

    SeatId viewer_seat() const { return viewer_seat_; }
    StageSeatView viewer_view() const { return to_stage_seat(viewer_seat_); }
    void set_viewer_seat(SeatId seat) { viewer_seat_ = seat; }

    StagePresentationFence& fence() { return fence_; }
    const StagePresentationFence& fence() const { return fence_; }

    const StageFrame& last_frame() const { return last_frame_; }
    bool has_frame() const { return has_frame_; }
    const std::string& last_error() const { return last_error_; }
    const std::string& last_warning() const { return last_warning_; }
    uint64_t warning_count() const { return warnings_.size(); }
    const std::vector<std::string>& warning_log() const { return warnings_; }

private:
    void record_error(const std::string& message);
    void record_warning(const std::string& message);

    IStageAdapter* adapter_ = nullptr;
    StagePresentationFence fence_;
    SeatId viewer_seat_ = SeatId::Host;
    StageFrame last_frame_{};
    bool has_frame_ = false;
    uint64_t synthetic_cue_id_ = 0x4000000000000000ULL;
    std::string last_error_;
    std::string last_warning_;
    std::vector<std::string> warnings_;
};

} // namespace pgmp::pvp
