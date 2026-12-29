// allow: SIZE_OK — comprehensive T10 stage/HUD/router/native-bridge test suite
#include "fake_stage.hpp"
#include "test_support.hpp"

#include "../src/pvp/duel_engine.hpp"
#include "../src/pvp/duel_hud.hpp"
#include "../src/pvp/duel_rules.hpp"
#include "../src/pvp/input_router.hpp"
#include "../src/pvp/native_stage_ue.hpp"
#include "../src/pvp/stage_director.hpp"

#include <cstdio>
#include <deque>
#include <string>
#include <vector>

using namespace pgmp::pvp;

namespace {

DuelState make_state(PvpMode mode = PvpMode::ModeA_Symmetric) {
    DuelState s;
    s.match_id = "12345";
    s.revision = 7;
    s.mode = mode;
    s.phase = DuelPhase::DishDecision;
    s.round_number = 2;
    s.first_seat = SeatId::Host;
    s.seats[0].seat = SeatId::Host;
    s.seats[0].name = "HostPlayer";
    s.seats[0].cap = make_seat_capability(SeatId::Host, mode);
    s.seats[0].drinker.alcohol_current = 50;
    s.seats[0].drinker.alcohol_max = 99;
    s.seats[0].drinker.total_tp = 1;
    s.seats[0].drinker.alcohol_state = AlcoholState::Middle;
    s.seats[0].coins = 120;
    s.seats[0].cup_counter = 1;
    s.seats[0].base_hand_limit = 4;
    s.seats[0].unlocked_card_ids = {1u, 3u, 7u};
    s.seats[0].unlocked_drink_ids = {10u, 20u, 30u};
    CardInstance cool;
    cool.instance_id = 11;
    cool.card_id = 3;
    cool.rank = 1;
    CardInstance sealed;
    sealed.instance_id = 12;
    sealed.card_id = 1;
    sealed.rank = 1;
    sealed.sealed = true;
    CardInstance status;
    status.instance_id = 13;
    status.card_id = 101;
    status.rank = 1;
    status.remaining_turns = 2;
    s.seats[0].hand = {cool, sealed, status};

    s.seats[1].seat = SeatId::Client;
    s.seats[1].name = "ClientPlayer";
    s.seats[1].cap = make_seat_capability(SeatId::Client, mode);
    s.seats[1].drinker.alcohol_current = 4;
    s.seats[1].drinker.alcohol_max = 15;
    s.seats[1].drinker.total_tp = 0;
    s.seats[1].coins = 80;
    s.seats[1].cup_counter = 2;
    s.seats[1].base_hand_limit = 3;
    s.seats[1].unlocked_card_ids = {1u, 2u, 7u};
    s.seats[1].unlocked_drink_ids = {10u, 20u, 30u};
    CardInstance remote;
    remote.instance_id = 22;
    remote.card_id = 7;
    remote.rank = 1;
    s.seats[1].hand = {remote};

    s.board[0] = GlassState{0, 20u, 5, 5, 1, 0u, 0u, false, 0u};
    s.board[1] = GlassState{1, 10u, 1, 1, 1, 0u, 0u, false, 0u};
    s.board[2] = GlassState{2, 30u, -3, -3, 1, 0u, 0u, false, 0u};
    s.dish_drink_ids = {20u, 10u, 30u};
    s.pending_decision.active = true;
    s.pending_decision.decision_id = 4;
    s.pending_decision.seat = SeatId::Host;
    s.pending_decision.kind = 1;
    s.pending_decision.option_ids = {0u, 1u};
    return s;
}

std::string join_lines(const std::vector<std::string>& lines) {
    std::string out;
    for (const std::string& line : lines) {
        out += line;
        out += '\n';
    }
    return out;
}

bool contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

bool has_card(const std::vector<CardView>& cards, int32_t card_id) {
    for (const CardView& card : cards) {
        if (card.card_id == card_id) {
            return true;
        }
    }
    return false;
}

StageFrame make_frame(uint64_t revision,
                      StageMode mode = StageMode::ModeA_Symmetric,
                      StageSeatView viewer = StageSeatView::Host,
                      bool paused = false) {
    StageFrame frame;
    frame.match_id = 12345;
    frame.revision = revision;
    frame.mode = mode;
    frame.viewer_seat = viewer;
    frame.phase = StagePhase::DishDecision;
    frame.paused = paused;
    return frame;
}

class RawAdapter final : public IStageAdapter {
public:
    bool prepare(StageMode mode, StageSeatView viewer) override {
        mode_ = mode;
        viewer_ = viewer;
        state_ = StageLifecycleState::Prepared;
        return true;
    }
    bool bind() override {
        state_ = StageLifecycleState::Bound;
        return true;
    }
    bool present(const StageFrame& frame) override {
        if (fail_present) {
            error_ = "present forced failure";
            return false;
        }
        if (frame.mode != mode_ || frame.viewer_seat != viewer_) {
            error_ = "present mismatch";
            return false;
        }
        state_ = frame.paused ? StageLifecycleState::Paused : StageLifecycleState::Active;
        return true;
    }
    bool enqueue_cue(const StageCue& cue) override {
        cues.push_back(cue);
        return true;
    }
    bool poll_input(StageInputEvent& out) override {
        if (queue.empty()) {
            return false;
        }
        out = queue.front();
        queue.erase(queue.begin());
        return true;
    }
    void teardown() override { state_ = StageLifecycleState::Uninitialized; }
    StageLifecycleState state() const override { return state_; }
    const std::string& last_error() const override { return error_; }

    void push(const StageInputEvent& event) { queue.push_back(event); }

    bool fail_present = false;
    std::vector<StageCue> cues;

private:
    StageMode mode_ = StageMode::ModeA_Symmetric;
    StageSeatView viewer_ = StageSeatView::Host;
    StageLifecycleState state_ = StageLifecycleState::Uninitialized;
    std::deque<StageInputEvent> queue;
    std::string error_;
};

StageInputEvent make_input(uint64_t input_id,
                           uint64_t revision,
                           StageInputKind kind,
                           int32_t arg0 = 0,
                           int32_t arg1 = 0,
                           int32_t arg2 = 0) {
    StageInputEvent input;
    input.input_id = input_id;
    input.expected_revision = revision;
    input.kind = kind;
    input.arg0 = arg0;
    input.arg1 = arg1;
    input.arg2 = arg2;
    return input;
}

void test_projection_perspective_and_remote_privacy() {
    DefaultEffectExecutor exec;
    const DuelState state = make_state();

    const StageFrame host = project_stage_frame(state, SeatId::Host, &exec, "");
    PGMP_ASSERT_EQ(host.match_id, 12345u);
    PGMP_ASSERT_EQ(host.revision, 7u);
    PGMP_ASSERT_EQ(host.viewer_seat, StageSeatView::Host);
    PGMP_ASSERT_EQ(host.mode, StageMode::ModeA_Symmetric);
    PGMP_ASSERT_EQ(host.local_seat_hud.name, std::string("HostPlayer"));
    PGMP_ASSERT_EQ(host.remote_seat_hud.name, std::string("ClientPlayer"));
    PGMP_ASSERT(host.local_seat_hud.seat_is_local);
    PGMP_ASSERT(!host.remote_seat_hud.seat_is_local);
    PGMP_ASSERT_EQ(host.local_seat_hud.hand_count, 3);
    PGMP_ASSERT_EQ(host.remote_seat_hud.hand_count, 1);
    PGMP_ASSERT_EQ(host.remote_seat_hud.alcohol_current, 4);
    PGMP_ASSERT_EQ(host.local_seat_hud.cup_counter, 1);
    PGMP_ASSERT_EQ(host.remote_seat_hud.cup_counter, 2);
    PGMP_ASSERT_EQ(host.local_hand.size(), 3u);
    PGMP_ASSERT(has_card(host.local_hand, 3));
    PGMP_ASSERT(!has_card(host.local_hand, 7));
    PGMP_ASSERT_EQ(host.local_hand[0].required_alcohol, 2);
    PGMP_ASSERT(host.local_hand[0].playable);
    PGMP_ASSERT(!host.local_hand[1].playable);
    PGMP_ASSERT(!host.local_hand[2].playable);
    PGMP_ASSERT(host.local_hand[2].is_status);
    PGMP_ASSERT(host.prompt.for_local_seat);
    PGMP_ASSERT_EQ(host.prompt.request_id, 4u);

    const StageFrame client = project_stage_frame(state, SeatId::Client, &exec, "");
    PGMP_ASSERT_EQ(client.viewer_seat, StageSeatView::Client);
    PGMP_ASSERT_EQ(client.local_seat_hud.name, std::string("ClientPlayer"));
    PGMP_ASSERT_EQ(client.remote_seat_hud.name, std::string("HostPlayer"));
    PGMP_ASSERT_EQ(client.local_seat_hud.hand_count, 1);
    PGMP_ASSERT_EQ(client.remote_seat_hud.hand_count, 3);
    PGMP_ASSERT_EQ(client.local_hand.size(), 1u);
    PGMP_ASSERT(has_card(client.local_hand, 7));
    PGMP_ASSERT(!has_card(client.local_hand, 3));
    PGMP_ASSERT(!client.prompt.for_local_seat);
}

void test_secret_glass_commit_and_reveal() {
    DuelState state = make_state();
    state.phase = DuelPhase::GlassCommitSecond;
    state.first_seat = SeatId::Host;
    state.glass_commit_seat0 = 0;
    state.glass_commit_seat1 = -1;
    for (GlassState& glass : state.board) {
        glass.selected_by_mask = 0u;
    }

    const StageFrame client_view = project_stage_frame(state, SeatId::Client, nullptr, "");
    PGMP_ASSERT_EQ(client_view.board_glasses.size(), 3u);
    PGMP_ASSERT(!client_view.board_glasses[0].selected_by_remote);
    PGMP_ASSERT_EQ(client_view.board_glasses[0].slot_index, 0);

    const StageFrame host_view = project_stage_frame(state, SeatId::Host, nullptr, "");
    PGMP_ASSERT(host_view.board_glasses[0].selected_by_local);
    PGMP_ASSERT(!host_view.board_glasses[0].selected_by_remote);

    state.phase = DuelPhase::GlassReveal;
    state.board[0].selected_by_mask = static_cast<uint8_t>(1u << 1);
    state.board[1].selected_by_mask = static_cast<uint8_t>(1u << 0);
    const StageFrame revealed = project_stage_frame(state, SeatId::Client, nullptr, "");
    PGMP_ASSERT(revealed.board_glasses[0].selected_by_local);
    PGMP_ASSERT(revealed.board_glasses[1].selected_by_remote);

    state.phase = DuelPhase::DrinkResolve;
    const StageFrame drinking = project_stage_frame(state, SeatId::Client, nullptr, "");
    PGMP_ASSERT(drinking.board_glasses[1].selected_by_remote);
}

void test_projection_pause_and_result() {
    DuelState state = make_state();
    state.paused = true;
    StageFrame paused = project_stage_frame(state, SeatId::Host, nullptr, "");
    PGMP_ASSERT(paused.paused);
    PGMP_ASSERT_EQ(paused.phase, StagePhase::Paused);
    PGMP_ASSERT(!paused.pause_reason.empty());

    DuelState clear = make_state();
    StageFrame reconnecting =
        project_stage_frame(clear, SeatId::Host, nullptr, u8"连接中断");
    PGMP_ASSERT(reconnecting.paused);
    PGMP_ASSERT_EQ(reconnecting.pause_reason, std::string(u8"连接中断"));
    PGMP_ASSERT_EQ(reconnecting.phase, StagePhase::Paused);

    DuelState ended = make_state();
    ended.phase = DuelPhase::MatchEnd;
    ended.outcome = MatchOutcome::Draw;
    ended.pending_decision = PendingDecision{};
    StageFrame result = project_stage_frame(ended, SeatId::Client, nullptr, "");
    PGMP_ASSERT_EQ(result.phase, StagePhase::MatchEnd);
    PGMP_ASSERT(contains(result.result_summary, u8"平局"));
}

void test_cue_translation_and_unknown_degrade() {
    DuelEvent coin;
    coin.event_id = 77;
    coin.revision = 7;
    coin.kind = engine_event::CoinFlipped;
    coin.actor_seat = SeatId::Client;
    coin.arg0 = 3;
    coin.arg1 = 4;
    coin.arg2 = 5;
    const StageCue cue = translate_duel_event_to_cue(coin, SeatId::Host);
    PGMP_ASSERT_EQ(cue.cue_id, 77u);
    PGMP_ASSERT_EQ(cue.revision, 7u);
    PGMP_ASSERT_EQ(cue.kind, StageCueKind::CoinFlipAnim);
    PGMP_ASSERT_EQ(cue.actor_seat, StageSeatView::Client);
    PGMP_ASSERT_EQ(cue.primary_id, 3);
    PGMP_ASSERT_EQ(cue.secondary_id, 4);
    PGMP_ASSERT_EQ(cue.value, 5.0f);
    PGMP_ASSERT(cue.supported_hint);

    DuelEvent unknown;
    unknown.event_id = 78;
    unknown.revision = 8;
    unknown.kind = 999999;
    const StageCue degraded = translate_duel_event_to_cue(unknown, SeatId::Host);
    PGMP_ASSERT_EQ(degraded.kind, StageCueKind::NeutralTransition);
    PGMP_ASSERT(!degraded.supported_hint);
}

void test_director_lifecycle_cues_and_failure() {
    FakeStage stage;
    StageDirector director(stage, SeatId::Host);
    DuelState state = make_state();
    DefaultEffectExecutor exec;

    PGMP_ASSERT(!director.sync_state(state, &exec, ""));
    PGMP_ASSERT(!director.last_warning().empty());
    PGMP_ASSERT(stage.presented_frames().empty());

    PGMP_ASSERT(director.prepare(StageMode::ModeA_Symmetric));
    PGMP_ASSERT(director.fence().fencing_active());
    PGMP_ASSERT(director.bind());
    PGMP_ASSERT(director.sync_state(state, &exec, ""));
    PGMP_ASSERT(director.has_frame());
    PGMP_ASSERT_EQ(stage.presented_frames().size(), 1u);
    PGMP_ASSERT_EQ(stage.last_frame().revision, 7u);

    std::vector<DuelEvent> events;
    DuelEvent flip;
    flip.event_id = 100;
    flip.revision = 7;
    flip.kind = engine_event::CoinFlipped;
    events.push_back(flip);
    events.push_back(flip);
    PGMP_ASSERT_EQ(director.dispatch_events(events), 1u);
    PGMP_ASSERT_EQ(stage.enqueued_cues().size(), 1u);
    PGMP_ASSERT_EQ(stage.enqueued_cues().front().kind, StageCueKind::CoinFlipAnim);

    std::vector<DuelEvent> unsupported;
    DuelEvent weird;
    weird.event_id = 101;
    weird.revision = 999;
    weird.kind = 424242;
    weird.arg0 = 6;
    unsupported.push_back(weird);
    PGMP_ASSERT_EQ(director.dispatch_events(unsupported), 1u);
    PGMP_ASSERT_EQ(stage.enqueued_cues().size(), 2u);
    PGMP_ASSERT_EQ(stage.enqueued_cues().back().kind, StageCueKind::NeutralTransition);
    PGMP_ASSERT_EQ(stage.enqueued_cues().back().revision, 999u);
    PGMP_ASSERT_EQ(stage.enqueued_cues().back().primary_id, 6);
    PGMP_ASSERT_EQ(stage.last_frame().revision, 7u);
    PGMP_ASSERT_EQ(stage.presented_frames().back().revision, 7u);
}

void test_director_input_validation_and_translation() {
    DefaultEffectExecutor exec;
    RawAdapter adapter;
    StageDirector director(adapter, SeatId::Host);
    DuelState state = make_state();
    state.phase = DuelPhase::DishDecision;
    PGMP_ASSERT(director.prepare(StageMode::ModeA_Symmetric));
    PGMP_ASSERT(director.bind());
    PGMP_ASSERT(director.sync_state(state, &exec, ""));

    StageInputEvent valid = make_input(10, 7, StageInputKind::DishAccept);
    adapter.push(valid);
    DuelIntent intent;
    PGMP_ASSERT(director.poll_intent(state, intent));
    PGMP_ASSERT_EQ(intent.kind, DuelIntentKind::AcceptDish);
    PGMP_ASSERT_EQ(intent.seat, SeatId::Host);
    PGMP_ASSERT_EQ(intent.expected_revision, 7u);
    PGMP_ASSERT_EQ(intent.idempotency_key, 10u);
    PGMP_ASSERT_EQ(intent.decision_id, 4u);

    adapter.push(valid);
    PGMP_ASSERT(!director.poll_intent(state, intent));

    adapter.push(make_input(11, 6, StageInputKind::DishAccept));
    PGMP_ASSERT(!director.poll_intent(state, intent));

    state.phase = DuelPhase::GlassCommitFirst;
    state.pending_decision.seat = SeatId::Client;
    state.pending_decision.kind = 3;
    state.pending_decision.option_ids = {0u, 1u, 2u};
    PGMP_ASSERT(director.sync_state(state, &exec, ""));
    adapter.push(make_input(12, 7, StageInputKind::PickGlass, 1));
    PGMP_ASSERT(!director.poll_intent(state, intent));

    state.pending_decision.seat = SeatId::Host;
    PGMP_ASSERT(director.sync_state(state, &exec, ""));
    adapter.push(make_input(13, 7, StageInputKind::PickGlass, 2));
    PGMP_ASSERT(director.poll_intent(state, intent));
    PGMP_ASSERT_EQ(intent.kind, DuelIntentKind::CommitGlassPick);
    PGMP_ASSERT_EQ(intent.arg0, 2);
    PGMP_ASSERT_EQ(intent.arg1, -1);

    state.paused = true;
    PGMP_ASSERT(director.sync_state(state, &exec, ""));
    adapter.push(make_input(14, 7, StageInputKind::PickGlass, 0));
    PGMP_ASSERT(!director.poll_intent(state, intent));

    DuelState mode_b = make_state(PvpMode::ModeB_ClientFam);
    mode_b.phase = DuelPhase::DishDecision;
    mode_b.seats[1].coins = 500;
    mode_b.pending_decision.seat = SeatId::Host;
    StageDirector client_director(adapter, SeatId::Client);
    PGMP_ASSERT(adapter.state() == StageLifecycleState::Paused);
    adapter.fail_present = false;
    PGMP_ASSERT(client_director.prepare(StageMode::ModeB_ClientFam));
    PGMP_ASSERT(client_director.bind());
    PGMP_ASSERT(client_director.sync_state(mode_b, &exec, ""));
    adapter.push(make_input(20, 7, StageInputKind::CastPaidFamRule, 3));
    PGMP_ASSERT(client_director.poll_intent(mode_b, intent));
    PGMP_ASSERT_EQ(intent.kind, DuelIntentKind::CastPaidFamRule);
    PGMP_ASSERT_EQ(intent.seat, SeatId::Client);
    PGMP_ASSERT_EQ(intent.arg0, 3);

    adapter.push(make_input(21, 7, StageInputKind::PlayCard, 1, 0));
    PGMP_ASSERT(!client_director.poll_intent(mode_b, intent));

    adapter.fail_present = true;
    PGMP_ASSERT(!client_director.sync_state(mode_b, &exec, ""));
    PGMP_ASSERT(!client_director.last_warning().empty());
}

void test_leave_match_and_heaven_or_hell_coin_choice() {
    DefaultEffectExecutor exec;
    RawAdapter adapter;
    StageDirector director(adapter, SeatId::Host);
    DuelState state = make_state();
    state.phase = DuelPhase::CardPhaseFirst;
    state.first_seat = SeatId::Host;
    state.pending_decision.active = true;
    state.pending_decision.decision_id = 6;
    state.pending_decision.seat = SeatId::Host;
    state.pending_decision.kind = 2;
    state.pending_decision.option_ids = {0u, 1u};
    PGMP_ASSERT(director.prepare(StageMode::ModeA_Symmetric));
    PGMP_ASSERT(director.bind());
    PGMP_ASSERT(director.sync_state(state, &exec, ""));

    adapter.push(make_input(30, 7, StageInputKind::PlayCard, 11, 1, 1));
    DuelIntent intent;
    PGMP_ASSERT(director.poll_intent(state, intent));
    PGMP_ASSERT_EQ(intent.kind, DuelIntentKind::PlayCard);
    PGMP_ASSERT_EQ(intent.arg0, 11);
    PGMP_ASSERT_EQ(intent.arg1, 1);
    PGMP_ASSERT_EQ(intent.arg2, 1);

    adapter.push(make_input(31, 7, StageInputKind::LeaveMatch, 0));
    PGMP_ASSERT(director.poll_intent(state, intent));
    PGMP_ASSERT_EQ(intent.kind, DuelIntentKind::AbortMatch);
    PGMP_ASSERT_EQ(intent.arg0, 0);

    DuelState ended = make_state();
    ended.phase = DuelPhase::MatchEnd;
    ended.outcome = MatchOutcome::HostWin;
    ended.pending_decision = PendingDecision{};
    PGMP_ASSERT(director.sync_state(ended, &exec, ""));
    adapter.push(make_input(32, 7, StageInputKind::LeaveMatch, 0));
    PGMP_ASSERT(director.poll_intent(ended, intent));
    PGMP_ASSERT_EQ(intent.kind, DuelIntentKind::AbortMatch);
    PGMP_ASSERT_EQ(intent.arg0, 1);

    DuelState draw = ended;
    draw.outcome = MatchOutcome::Draw;
    PGMP_ASSERT(director.sync_state(draw, &exec, ""));
    adapter.push(make_input(33, 7, StageInputKind::LeaveMatch, 0));
    PGMP_ASSERT(director.poll_intent(draw, intent));
    PGMP_ASSERT_EQ(intent.kind, DuelIntentKind::AbortMatch);
    PGMP_ASSERT_EQ(intent.arg0, 1);
}

void test_hud_lines_mode_a_pause_result_and_invite() {
    DefaultEffectExecutor exec;
    DuelState state = make_state();
    state.seats[1].played_cards_this_round = {4u, 2u};
    const StageFrame frame = project_stage_frame(state, SeatId::Host, &exec, "");
    const std::string text = join_lines(build_duel_hud_lines(frame, &state, SeatId::Host));
    PGMP_ASSERT(contains(text, u8"阶段"));
    PGMP_ASSERT(contains(text, u8"酒量"));
    PGMP_ASSERT(contains(text, u8"金币"));
    PGMP_ASSERT(contains(text, u8"酒杯计数"));
    PGMP_ASSERT(contains(text, u8"酒量需求"));
    PGMP_ASSERT(contains(text, u8"可出牌"));
    PGMP_ASSERT(contains(text, u8"不可出牌"));
    PGMP_ASSERT(contains(text, u8"对手公开出牌记录"));
    PGMP_ASSERT(contains(text, u8"恶魔的祝福"));
    PGMP_ASSERT(contains(text, u8"双杯双饮"));
    PGMP_ASSERT(!contains(text, u8"兴奋剂"));
    PGMP_ASSERT(!contains(text, "LP"));

    StageFrame paused = frame;
    paused.paused = true;
    paused.phase = StagePhase::Paused;
    paused.pause_reason = u8"连接中断";
    const std::string pause_text =
        join_lines(build_duel_hud_lines(paused, &state, SeatId::Host));
    PGMP_ASSERT(contains(pause_text, u8"已暂停"));
    PGMP_ASSERT(contains(pause_text, u8"连接中断"));
    PGMP_ASSERT(contains(pause_text, u8"重连"));

    StageFrame ended = frame;
    ended.phase = StagePhase::MatchEnd;
    ended.result_summary = u8"房主胜利";
    const std::string result_text =
        join_lines(build_duel_hud_lines(ended, &state, SeatId::Host));
    PGMP_ASSERT(contains(result_text, u8"对局结果"));
    PGMP_ASSERT(contains(result_text, u8"房主胜利"));

    StageFrame lobby = frame;
    lobby.phase = StagePhase::LobbyIdle;
    const std::string lobby_text =
        join_lines(build_duel_hud_lines(lobby, nullptr, SeatId::Host));
    PGMP_ASSERT(contains(lobby_text, u8"邀请"));
    const std::vector<std::string> incoming = build_invite_prompt_lines(true, true);
    PGMP_ASSERT(contains(join_lines(incoming), u8"接受"));
    PGMP_ASSERT(build_invite_prompt_lines(true, false).empty());
}

void test_hud_lines_mode_b_client_fam_surface() {
    DefaultEffectExecutor exec;
    DuelState state = make_state(PvpMode::ModeB_ClientFam);
    state.seats[1].coins = 250;
    state.phase = DuelPhase::GlassCommitFirst;
    state.first_seat = SeatId::Client;
    state.pending_decision.active = true;
    state.pending_decision.decision_id = 9;
    state.pending_decision.seat = SeatId::Client;
    state.pending_decision.kind = 3;
    state.pending_decision.option_ids = {0u, 1u, 2u};
    CardInstance stray;
    stray.instance_id = 99;
    stray.card_id = 7;
    stray.rank = 1;
    state.seats[1].hand.push_back(stray);

    const StageFrame frame = project_stage_frame(state, SeatId::Client, &exec, "");
    PGMP_ASSERT_EQ(frame.mode, StageMode::ModeB_ClientFam);
    PGMP_ASSERT(!frame.local_seat_hud.has_player_kit);
    const std::string text =
        join_lines(build_duel_hud_lines(frame, &state, SeatId::Client));
    PGMP_ASSERT(contains(text, u8"梵侧选杯"));
    PGMP_ASSERT(contains(text, u8"酒杯#"));
    PGMP_ASSERT(contains(text, u8"梵侧付费规则施放"));
    PGMP_ASSERT(contains(text, u8"酒后水"));
    PGMP_ASSERT(contains(text, u8"费用"));
    PGMP_ASSERT(contains(text, u8"可施放"));
    PGMP_ASSERT(contains(text, u8"金币不足"));
    PGMP_ASSERT(!contains(text, u8"出牌"));
    PGMP_ASSERT(!contains(text, u8"兴奋剂"));
    PGMP_ASSERT(!contains(text, "LP"));

    StageFrame host_card_turn = frame;
    host_card_turn.phase = StagePhase::CardPhaseHost;
    host_card_turn.prompt.kind = DecisionKind::CardPlay;
    host_card_turn.prompt.for_local_seat = false;
    const std::string waiting =
        join_lines(build_duel_hud_lines(host_card_turn, &state, SeatId::Client));
    PGMP_ASSERT(!contains(waiting, u8"出牌"));
    PGMP_ASSERT(contains(waiting, u8"等待对手行动"));
}

void test_input_router_lobby_and_duel_dispatch() {
    InputRouter router;
    PGMP_ASSERT_EQ(router.route_lobby(false, true, false, true, true, false),
                   InputRouteDecision::InviteSend);
    PGMP_ASSERT_EQ(router.route_lobby(false, true, false, true, true, false),
                   InputRouteDecision::None);
    PGMP_ASSERT_EQ(router.route_lobby(false, true, false, true, false, false),
                   InputRouteDecision::None);
    PGMP_ASSERT_EQ(router.route_lobby(false, true, false, true, true, false),
                   InputRouteDecision::InviteSend);
    PGMP_ASSERT_EQ(router.route_lobby(false, false, true, true, false, true),
                   InputRouteDecision::InviteAccept);
    PGMP_ASSERT_EQ(router.route_lobby(true, true, true, true, true, false),
                   InputRouteDecision::InviteAccept);
    PGMP_ASSERT_EQ(router.route_lobby(true, true, false, true, false, false),
                   InputRouteDecision::None);
    PGMP_ASSERT_EQ(router.route_lobby(true, true, false, true, true, false),
                   InputRouteDecision::NativeInteract);
    PGMP_ASSERT_EQ(router.route_lobby(true, true, false, true, false, false),
                   InputRouteDecision::None);
    PGMP_ASSERT_EQ(router.route_lobby(true, true, false, false, true, false),
                   InputRouteDecision::None);

    StagePresentationFence fence;
    fence.set_fencing_active(true);
    InputRouter fenced(&fence);
    PGMP_ASSERT(fenced.pvp_fenced());
    PGMP_ASSERT(fenced.block_native_input());
    PGMP_ASSERT(!fenced.allow_native_interact(true));
    PGMP_ASSERT_EQ(fenced.route_lobby(true, true, false, true, true, false),
                   InputRouteDecision::None);
    PGMP_ASSERT_EQ(fenced.route_lobby(false, false, true, true, false, true),
                   InputRouteDecision::InviteAccept);
    PGMP_ASSERT_EQ(fenced.route_lobby(false, true, false, true, true, false),
                   InputRouteDecision::InviteSend);

    StageFrame frame = make_frame(12);
    frame.prompt.request_id = 33;
    StageInputEvent out;
    PGMP_ASSERT(router.route_duel_click(frame, StageInputKind::PickGlass, 2, 0, 77, out));
    PGMP_ASSERT_EQ(out.input_id, 77u);
    PGMP_ASSERT_EQ(out.expected_revision, 12u);
    PGMP_ASSERT_EQ(out.request_id, 33u);
    PGMP_ASSERT_EQ(out.kind, StageInputKind::PickGlass);
    PGMP_ASSERT_EQ(out.arg0, 2);

    StageFrame paused = frame;
    paused.paused = true;
    StageInputEvent paused_out;
    PGMP_ASSERT(!router.route_duel_click(paused, StageInputKind::PickGlass, 0, 0, 1,
                                        paused_out));

    DuelInputSnapshot duel;
    duel.native_key_e = true;
    const UnifiedRouteResult blocked =
        fenced.dispatch(LobbyInputSnapshot{}, duel, true, frame);
    PGMP_ASSERT_EQ(blocked.kind, UnifiedRouteKind::NativeBlocked);
    PGMP_ASSERT(blocked.native_blocked);
    const UnifiedRouteResult unfenced_blocked =
        router.dispatch(LobbyInputSnapshot{}, duel, true, frame);
    PGMP_ASSERT_EQ(unfenced_blocked.kind, UnifiedRouteKind::None);

    DuelInputSnapshot click;
    click.ui_submit = true;
    click.kind = StageInputKind::DishAccept;
    click.input_id = 88;
    const UnifiedRouteResult clicked = fenced.dispatch(LobbyInputSnapshot{}, click, true, frame);
    PGMP_ASSERT_EQ(clicked.kind, UnifiedRouteKind::DuelStageInput);
    PGMP_ASSERT_EQ(clicked.input.kind, StageInputKind::DishAccept);
    PGMP_ASSERT_EQ(clicked.input.input_id, 88u);

    LobbyInputSnapshot lobby;
    lobby.in_idle_lobby = true;
    lobby.aim_hit_remote = true;
    lobby.key_e_down = true;
    router.reset();
    const UnifiedRouteResult invited = router.dispatch(lobby, DuelInputSnapshot{}, false, frame);
    PGMP_ASSERT_EQ(invited.kind, UnifiedRouteKind::LobbyRoute);
    PGMP_ASSERT_EQ(invited.lobby, InputRouteDecision::InviteSend);
}

void test_native_stage_ue_lifecycle_and_recording() {
    NativeStageUe native;
    PGMP_ASSERT_EQ(native.state(), StageLifecycleState::Uninitialized);
    PGMP_ASSERT(native.prepare(StageMode::ModeB_ClientFam, StageSeatView::Client));
    PGMP_ASSERT(native.fence().fencing_active());
    PGMP_ASSERT(native.bind());
    PGMP_ASSERT_EQ(native.state(), StageLifecycleState::Bound);

    StageFrame frame = make_frame(2, StageMode::ModeB_ClientFam, StageSeatView::Client);
    PGMP_ASSERT(native.present(frame));
    PGMP_ASSERT_EQ(native.state(), StageLifecycleState::Active);
    PGMP_ASSERT(native.has_frame());
    PGMP_ASSERT_EQ(native.last_frame().revision, 2u);

    StageCue cue;
    cue.cue_id = 5;
    cue.revision = 2;
    cue.kind = StageCueKind::CoinFlipAnim;
    PGMP_ASSERT(native.enqueue_cue(cue));
    PGMP_ASSERT(!native.enqueue_cue(cue));
    PGMP_ASSERT_EQ(native.enqueued_cues().size(), 1u);
    StageCue unsupported = cue;
    unsupported.cue_id = 6;
    unsupported.kind = StageCueKind::DrinkAnim;
    unsupported.supported_hint = false;
    PGMP_ASSERT(native.enqueue_cue(unsupported));
    PGMP_ASSERT_EQ(native.enqueued_cues().back().kind, StageCueKind::NeutralTransition);
    PGMP_ASSERT_EQ(native.last_frame().revision, 2u);

    const StageInputEvent input =
        make_input(10, 2, StageInputKind::PickGlass, 1);
    PGMP_ASSERT(native.inject_input(input));
    PGMP_ASSERT(!native.inject_input(input));
    StageInputEvent polled;
    PGMP_ASSERT(native.poll_input(polled));
    PGMP_ASSERT_EQ(polled.input_id, 10u);
    PGMP_ASSERT(!native.poll_input(polled));

    StageFrame paused = frame;
    paused.paused = true;
    PGMP_ASSERT(native.present(paused));
    PGMP_ASSERT_EQ(native.state(), StageLifecycleState::Paused);
    PGMP_ASSERT(!native.inject_input(make_input(11, 2, StageInputKind::PickGlass, 0)));

    PGMP_ASSERT(native.request_open_level("/Game/Bacchus/Maps/L_SearchMode"));
    PGMP_ASSERT_EQ(native.current_map_path(), std::string("/Game/Bacchus/Maps/L_SearchMode"));
    PGMP_ASSERT(native.is_in_search_mode());
    PGMP_ASSERT(native.start_guest_search_mode());
    PGMP_ASSERT(native.start_duel_phase());
    PGMP_ASSERT(native.is_in_main_game());

    AvatarSpec spec;
    spec.seat = 1;
    spec.flipbook_id = 5;
    spec.flipbook_asset_path = kFamStandbyFrontFlipbook;
    spec.tint_rgba = kClientTintRgba;
    spec.display_name = u8"客机梵";
    AvatarTransform transform;
    transform.x = 10.0f;
    transform.y = 20.0f;
    transform.z = 30.0f;
    transform.yaw = 90.0f;
    uint64_t handle = 0;
    PGMP_ASSERT(native.spawn_unregistered_proxy(spec, transform, handle));
    PGMP_ASSERT(handle != 0);
    PGMP_ASSERT(native.has_proxy(handle));
    PGMP_ASSERT_EQ(native.proxy_count(), 1u);
    PGMP_ASSERT_EQ(native.spawn_count(), 1u);
    ActiveProxyVisuals visuals = native.active_proxy_visuals();
    PGMP_ASSERT(visuals.active);
    PGMP_ASSERT_EQ(visuals.handle, handle);
    PGMP_ASSERT_EQ(visuals.spec.flipbook_id, 5u);
    PGMP_ASSERT_EQ(visuals.spec.tint_rgba, kClientTintRgba);
    PGMP_ASSERT_EQ(visuals.spec.display_name, std::string(u8"客机梵"));
    PGMP_ASSERT_EQ(visuals.flipbook_id, 5u);
    PGMP_ASSERT_EQ(visuals.transform.x, 10.0f);
    transform.x = 55.0f;
    transform.yaw = 180.0f;
    PGMP_ASSERT(native.update_proxy(handle, transform, 2));
    visuals = native.active_proxy_visuals();
    PGMP_ASSERT(visuals.active);
    PGMP_ASSERT_EQ(visuals.spec.flipbook_id, 2u);
    PGMP_ASSERT_EQ(visuals.flipbook_id, 2u);
    PGMP_ASSERT_EQ(visuals.transform.x, 55.0f);
    PGMP_ASSERT_EQ(visuals.transform.yaw, 180.0f);
    for (const NativeMutationAttempt& attempt : native.violation_log()) {
        PGMP_ASSERT(attempt.kind != NativeMutationKind::SubsystemRegistration);
    }
    PGMP_ASSERT(!native.update_proxy(handle + 99, transform, 5));
    native.destroy_proxy(handle);
    PGMP_ASSERT(!native.has_proxy(handle));
    PGMP_ASSERT(!native.active_proxy_visuals().active);
    PGMP_ASSERT_EQ(native.destroy_count(), 1u);
    native.destroy_proxy(handle);
    PGMP_ASSERT_EQ(native.destroy_count(), 1u);

    PGMP_ASSERT(!native.simulate_native_mutation(NativeMutationKind::ProgressionWrite,
                                                 "Progress::SetCoinInternal"));
    PGMP_ASSERT_EQ(native.violation_log().size(), 1u);

    native.teardown();
    PGMP_ASSERT_EQ(native.state(), StageLifecycleState::Uninitialized);
    PGMP_ASSERT(!native.fence().fencing_active());
    PGMP_ASSERT(native.presented_frames().empty());
    PGMP_ASSERT(native.enqueued_cues().empty());
    PGMP_ASSERT_EQ(native.proxy_count(), 0u);
    PGMP_ASSERT(native.prepare(StageMode::ModeA_Symmetric, StageSeatView::Host));
    PGMP_ASSERT(native.bind());
    StageFrame host_frame = make_frame(0, StageMode::ModeA_Symmetric, StageSeatView::Host);
    PGMP_ASSERT(native.present(host_frame));
    PGMP_ASSERT_EQ(native.state(), StageLifecycleState::Active);
    native.teardown();
    PGMP_ASSERT_EQ(native.state(), StageLifecycleState::Uninitialized);
}

} // namespace

void run_stage_director_tests() {
    test_projection_perspective_and_remote_privacy();
    test_secret_glass_commit_and_reveal();
    test_projection_pause_and_result();
    test_cue_translation_and_unknown_degrade();
    test_director_lifecycle_cues_and_failure();
    test_director_input_validation_and_translation();
    test_leave_match_and_heaven_or_hell_coin_choice();
    test_hud_lines_mode_a_pause_result_and_invite();
    test_hud_lines_mode_b_client_fam_surface();
    test_input_router_lobby_and_duel_dispatch();
    test_native_stage_ue_lifecycle_and_recording();
    std::printf("[PASS] stage director tests\n");
}
