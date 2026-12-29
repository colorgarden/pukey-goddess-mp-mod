#pragma once

#include "../src/pvp/stage_api.hpp"

#include <cstdint>
#include <deque>
#include <string>
#include <utility>
#include <vector>

namespace pgmp::pvp {

class FakeStage final : public IStageAdapter {
public:
    bool prepare(StageMode mode, StageSeatView viewer) override {
        if (state_ != StageLifecycleState::Uninitialized &&
            state_ != StageLifecycleState::Failed) {
            return reject("prepare: stage is not uninitialized");
        }
        reset_records();
        fence_.reset();
        fence_.set_fencing_active(true);
        mode_ = mode;
        viewer_ = viewer;
        state_ = StageLifecycleState::Prepared;
        error_.clear();
        return true;
    }

    bool bind() override {
        if (state_ != StageLifecycleState::Prepared) {
            return reject("bind: stage is not prepared");
        }
        bound_ = true;
        cue_sink_attached_ = true;
        input_sink_attached_ = true;
        state_ = StageLifecycleState::Bound;
        error_.clear();
        return true;
    }

    bool present(const StageFrame& frame) override {
        if (state_ != StageLifecycleState::Bound &&
            state_ != StageLifecycleState::Active &&
            state_ != StageLifecycleState::Paused) {
            return reject("present: stage is not bound");
        }
        if (frame.mode != mode_ || frame.viewer_seat != viewer_) {
            return reject("present: frame mode or viewer mismatch");
        }
        last_frame_ = frame;
        has_frame_ = true;
        presented_frames_.push_back(frame);
        state_ = frame.paused ? StageLifecycleState::Paused : StageLifecycleState::Active;
        error_.clear();
        return true;
    }

    bool enqueue_cue(const StageCue& cue) override {
        if (state_ != StageLifecycleState::Active) {
            return reject("enqueue_cue: stage is not active");
        }
        StageCue normalized;
        if (!fence_.allow_cue(cue, normalized)) {
            ++ignored_cues_;
            error_.clear();
            return false;
        }
        enqueued_cues_.push_back(std::move(normalized));
        error_.clear();
        return true;
    }

    bool poll_input(StageInputEvent& out) override {
        while (!pending_inputs_.empty()) {
            const StageInputEvent event = pending_inputs_.front();
            pending_inputs_.pop_front();
            if (!has_frame_ || !fence_.input_allowed_now(event, last_frame_, state_)) {
                ++rejected_inputs_;
                continue;
            }
            out = event;
            error_.clear();
            return true;
        }
        return false;
    }

    void teardown() override {
        state_ = StageLifecycleState::TearingDown;
        bound_ = false;
        cue_sink_attached_ = false;
        input_sink_attached_ = false;
        fence_.reset();
        fence_.set_fencing_active(false);
        reset_records();
        mode_ = StageMode::ModeA_Symmetric;
        viewer_ = StageSeatView::Host;
        state_ = StageLifecycleState::Uninitialized;
        error_.clear();
    }

    StageLifecycleState state() const override { return state_; }
    const std::string& last_error() const override { return error_; }

    bool inject_input(const StageInputEvent& event) {
        if (!has_frame_ || !fence_.accept_input(event, last_frame_, state_)) {
            ++rejected_inputs_;
            error_.clear();
            return false;
        }
        pending_inputs_.push_back(event);
        error_.clear();
        return true;
    }

    bool simulate_native_mutation(NativeMutationKind kind, const std::string& detail) {
        return fence_.guard_native_mutation(NativeMutationAttempt{kind, detail});
    }

    const StageFrame& last_frame() const { return last_frame_; }
    bool has_frame() const { return has_frame_; }
    const std::vector<StageFrame>& presented_frames() const { return presented_frames_; }
    const std::vector<StageCue>& enqueued_cues() const { return enqueued_cues_; }
    const std::vector<NativeMutationAttempt>& violation_log() const {
        return fence_.violations();
    }
    const StagePresentationFence& fence() const { return fence_; }
    StagePresentationFence& fence() { return fence_; }
    bool has_live_bindings() const {
        return bound_ || cue_sink_attached_ || input_sink_attached_;
    }
    uint32_t ignored_cue_count() const { return ignored_cues_; }
    uint32_t rejected_input_count() const { return rejected_inputs_; }

private:
    bool reject(std::string message) {
        error_ = std::move(message);
        return false;
    }

    void reset_records() {
        presented_frames_.clear();
        enqueued_cues_.clear();
        pending_inputs_.clear();
        last_frame_ = StageFrame{};
        has_frame_ = false;
        ignored_cues_ = 0;
        rejected_inputs_ = 0;
    }

    StageLifecycleState state_ = StageLifecycleState::Uninitialized;
    StageMode mode_ = StageMode::ModeA_Symmetric;
    StageSeatView viewer_ = StageSeatView::Host;
    StagePresentationFence fence_;
    std::vector<StageFrame> presented_frames_;
    std::vector<StageCue> enqueued_cues_;
    std::deque<StageInputEvent> pending_inputs_;
    StageFrame last_frame_;
    std::string error_;
    bool has_frame_ = false;
    bool bound_ = false;
    bool cue_sink_attached_ = false;
    bool input_sink_attached_ = false;
    uint32_t ignored_cues_ = 0;
    uint32_t rejected_inputs_ = 0;
};

} // namespace pgmp::pvp
