#include "../src/pvp/stage_api.hpp"
#include "fake_stage.hpp"
#include "test_support.hpp"

#include <cstdio>

using namespace pgmp::pvp;

namespace {

StageFrame make_frame(uint64_t revision, bool paused = false,
                      StageMode mode = StageMode::ModeA_Symmetric,
                      StageSeatView viewer = StageSeatView::Host) {
    StageFrame frame;
    frame.match_id = 0x5555;
    frame.revision = revision;
    frame.mode = mode;
    frame.viewer_seat = viewer;
    frame.phase = StagePhase::RoundPrepare;
    frame.paused = paused;
    return frame;
}

StageCue make_cue(uint64_t cue_id, uint64_t revision, StageCueKind kind,
                  bool supported = true) {
    StageCue cue;
    cue.cue_id = cue_id;
    cue.revision = revision;
    cue.kind = kind;
    cue.actor_seat = StageSeatView::Host;
    cue.primary_id = 7;
    cue.secondary_id = 8;
    cue.value = 1.25f;
    cue.supported_hint = supported;
    return cue;
}

StageInputEvent make_input(uint64_t input_id, uint64_t revision,
                           StageInputKind kind = StageInputKind::DishAccept) {
    StageInputEvent input;
    input.input_id = input_id;
    input.expected_revision = revision;
    input.kind = kind;
    return input;
}

void activate(FakeStage& stage, uint64_t revision = 1) {
    PGMP_ASSERT(stage.prepare(StageMode::ModeA_Symmetric, StageSeatView::Host));
    PGMP_ASSERT(stage.bind());
    PGMP_ASSERT(stage.present(make_frame(revision)));
    PGMP_ASSERT_EQ(stage.state(), StageLifecycleState::Active);
}

void test_lifecycle_prepare_bind_present_teardown() {
    FakeStage stage;
    PGMP_ASSERT_EQ(stage.state(), StageLifecycleState::Uninitialized);
    PGMP_ASSERT(stage.prepare(StageMode::ModeA_Symmetric, StageSeatView::Host));
    PGMP_ASSERT_EQ(stage.state(), StageLifecycleState::Prepared);
    PGMP_ASSERT(stage.fence().fencing_active());
    PGMP_ASSERT(stage.bind());
    PGMP_ASSERT_EQ(stage.state(), StageLifecycleState::Bound);
    PGMP_ASSERT(stage.has_live_bindings());
    PGMP_ASSERT(stage.present(make_frame(4)));
    PGMP_ASSERT_EQ(stage.state(), StageLifecycleState::Active);
    PGMP_ASSERT_EQ(stage.presented_frames().size(), 1u);
    PGMP_ASSERT_EQ(stage.last_frame().revision, 4u);
    PGMP_ASSERT(stage.enqueue_cue(make_cue(1, 4, StageCueKind::PhaseBanner)));
    PGMP_ASSERT_EQ(stage.enqueued_cues().size(), 1u);
    stage.teardown();
    PGMP_ASSERT_EQ(stage.state(), StageLifecycleState::Uninitialized);
    PGMP_ASSERT(!stage.has_live_bindings());
    PGMP_ASSERT(!stage.fence().fencing_active());
    PGMP_ASSERT(stage.presented_frames().empty());
    PGMP_ASSERT(stage.enqueued_cues().empty());
}

void test_present_before_bind_rejected() {
    FakeStage stage;
    PGMP_ASSERT(!stage.present(make_frame(1)));
    PGMP_ASSERT_EQ(stage.state(), StageLifecycleState::Uninitialized);
    PGMP_ASSERT(stage.prepare(StageMode::ModeA_Symmetric, StageSeatView::Host));
    PGMP_ASSERT(!stage.present(make_frame(1)));
    PGMP_ASSERT_EQ(stage.state(), StageLifecycleState::Prepared);
    PGMP_ASSERT(stage.presented_frames().empty());
    PGMP_ASSERT(stage.bind());
    PGMP_ASSERT_EQ(stage.state(), StageLifecycleState::Bound);
}

void test_unsupported_cue_degrades_without_revision_change() {
    FakeStage stage;
    activate(stage, 9);
    StageCue cue = make_cue(42, 77, StageCueKind::DrinkAnim, false);
    cue.actor_seat = StageSeatView::Client;
    cue.primary_id = 12;
    PGMP_ASSERT(stage.enqueue_cue(cue));
    PGMP_ASSERT_EQ(stage.enqueued_cues().size(), 1u);
    const StageCue& recorded = stage.enqueued_cues().back();
    PGMP_ASSERT_EQ(recorded.kind, StageCueKind::NeutralTransition);
    PGMP_ASSERT_EQ(recorded.revision, 77u);
    PGMP_ASSERT_EQ(recorded.actor_seat, StageSeatView::Client);
    PGMP_ASSERT_EQ(recorded.primary_id, 12);
    PGMP_ASSERT_EQ(stage.last_frame().revision, 9u);
    PGMP_ASSERT_EQ(stage.presented_frames().back().revision, 9u);
}

void test_duplicate_cue_id_ignored() {
    FakeStage stage;
    activate(stage, 1);
    PGMP_ASSERT(stage.enqueue_cue(make_cue(5, 1, StageCueKind::CoinFlipAnim)));
    PGMP_ASSERT(!stage.enqueue_cue(make_cue(5, 1, StageCueKind::BustAnim)));
    PGMP_ASSERT_EQ(stage.enqueued_cues().size(), 1u);
    PGMP_ASSERT_EQ(stage.enqueued_cues().front().kind, StageCueKind::CoinFlipAnim);
    PGMP_ASSERT_EQ(stage.ignored_cue_count(), 1u);
}

void test_duplicate_input_id_rejected() {
    FakeStage stage;
    activate(stage, 3);
    const StageInputEvent input = make_input(100, 3, StageInputKind::PickGlass);
    PGMP_ASSERT(stage.inject_input(input));
    PGMP_ASSERT(!stage.inject_input(input));
    PGMP_ASSERT_EQ(stage.rejected_input_count(), 1u);
    StageInputEvent out;
    PGMP_ASSERT(stage.poll_input(out));
    PGMP_ASSERT_EQ(out.input_id, 100u);
    PGMP_ASSERT_EQ(out.kind, StageInputKind::PickGlass);
    PGMP_ASSERT(!stage.poll_input(out));
}

void test_input_rejected_when_paused_or_revision_mismatch() {
    FakeStage stage;
    activate(stage, 4);
    PGMP_ASSERT(!stage.inject_input(make_input(1, 3)));
    PGMP_ASSERT(stage.inject_input(make_input(2, 4)));
    PGMP_ASSERT(stage.present(make_frame(4, true)));
    PGMP_ASSERT_EQ(stage.state(), StageLifecycleState::Paused);
    PGMP_ASSERT(!stage.inject_input(make_input(3, 4)));
    StageInputEvent out;
    PGMP_ASSERT(!stage.poll_input(out));
    PGMP_ASSERT_EQ(stage.rejected_input_count(), 3u);
    PGMP_ASSERT(stage.present(make_frame(4, false)));
    PGMP_ASSERT_EQ(stage.state(), StageLifecycleState::Active);
    PGMP_ASSERT(!stage.inject_input(make_input(2, 4)));
}

void test_input_arg2_default_and_roundtrip() {
    StageInputEvent input = make_input(200, 5, StageInputKind::PlayCard);
    PGMP_ASSERT_EQ(input.arg2, 0);
    input.arg0 = 11;
    input.arg1 = 2;
    input.arg2 = 1;
    FakeStage stage;
    activate(stage, 5);
    PGMP_ASSERT(stage.inject_input(input));
    StageInputEvent out;
    PGMP_ASSERT(stage.poll_input(out));
    PGMP_ASSERT_EQ(out.arg0, 11);
    PGMP_ASSERT_EQ(out.arg1, 2);
    PGMP_ASSERT_EQ(out.arg2, 1);
}

void test_fenced_native_mutations_blocked_and_logged() {
    FakeStage stage;
    PGMP_ASSERT(stage.simulate_native_mutation(NativeMutationKind::SaveWrite, "offline"));
    PGMP_ASSERT(stage.violation_log().empty());
    PGMP_ASSERT(stage.prepare(StageMode::ModeA_Symmetric, StageSeatView::Host));
    PGMP_ASSERT(!stage.simulate_native_mutation(NativeMutationKind::ProgressionWrite,
                                                "Progress::SetCoinInternal"));
    PGMP_ASSERT(!stage.simulate_native_mutation(NativeMutationKind::SaveWrite,
                                                "Progress::AsyncSaveInternal"));
    PGMP_ASSERT(!stage.simulate_native_mutation(NativeMutationKind::NativeRngCall,
                                                "SelectGlass_Algorithm"));
    PGMP_ASSERT(!stage.simulate_native_mutation(NativeMutationKind::NativeMatchAdvance,
                                                "MainGameState_Transition"));
    PGMP_ASSERT(!stage.simulate_native_mutation(NativeMutationKind::SubsystemRegistration,
                                                "RegisterBartender"));
    const std::vector<NativeMutationAttempt>& log = stage.violation_log();
    PGMP_ASSERT_EQ(log.size(), 5u);
    PGMP_ASSERT_EQ(log[0].kind, NativeMutationKind::ProgressionWrite);
    PGMP_ASSERT(log[0].detail == "Progress::SetCoinInternal");
    PGMP_ASSERT_EQ(log[4].kind, NativeMutationKind::SubsystemRegistration);
    stage.teardown();
    PGMP_ASSERT(stage.violation_log().empty());
}

void test_teardown_resets_state_and_allows_reprepare() {
    FakeStage stage;
    activate(stage, 2);
    PGMP_ASSERT(stage.enqueue_cue(make_cue(1, 2, StageCueKind::PhaseBanner)));
    PGMP_ASSERT(stage.inject_input(make_input(1, 2)));
    PGMP_ASSERT(!stage.simulate_native_mutation(NativeMutationKind::ProgressionWrite, "sync"));
    PGMP_ASSERT_EQ(stage.violation_log().size(), 1u);
    stage.teardown();
    PGMP_ASSERT_EQ(stage.state(), StageLifecycleState::Uninitialized);
    PGMP_ASSERT(!stage.has_frame());
    PGMP_ASSERT(!stage.has_live_bindings());
    PGMP_ASSERT(stage.presented_frames().empty());
    PGMP_ASSERT(stage.enqueued_cues().empty());
    PGMP_ASSERT(stage.violation_log().empty());
    PGMP_ASSERT(stage.prepare(StageMode::ModeB_ClientFam, StageSeatView::Client));
    PGMP_ASSERT(stage.bind());
    PGMP_ASSERT(stage.present(make_frame(0, false, StageMode::ModeB_ClientFam,
                                         StageSeatView::Client)));
    PGMP_ASSERT(stage.enqueue_cue(make_cue(1, 0, StageCueKind::PhaseBanner)));
    PGMP_ASSERT(stage.inject_input(make_input(1, 0)));
    StageInputEvent out;
    PGMP_ASSERT(stage.poll_input(out));
    PGMP_ASSERT_EQ(out.input_id, 1u);
    PGMP_ASSERT(stage.violation_log().empty());
}

} // namespace

void run_stage_contract_tests() {
    test_lifecycle_prepare_bind_present_teardown();
    test_present_before_bind_rejected();
    test_unsupported_cue_degrades_without_revision_change();
    test_duplicate_cue_id_ignored();
    test_duplicate_input_id_rejected();
    test_input_rejected_when_paused_or_revision_mismatch();
    test_input_arg2_default_and_roundtrip();
    test_fenced_native_mutations_blocked_and_logged();
    test_teardown_resets_state_and_allows_reprepare();
    std::printf("[PASS] stage contract tests\n");
}
