// allow: SIZE_OK — single perspective projection, cue mapping and director facade
#include "stage_director.hpp"

#include "duel_cards.hpp"
#include "duel_catalog.hpp"
#include "effect_ops.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdlib>

namespace pgmp::pvp {

namespace {

constexpr uint32_t kDecisionDish = 1;
constexpr uint32_t kDecisionCard = 2;
constexpr uint32_t kDecisionGlass = 3;
constexpr uint32_t kDecisionRule = 4;

size_t seat_index(SeatId seat) {
    return static_cast<size_t>(seat);
}

uint64_t parse_match_id(const std::string& raw) {
    if (raw.empty()) {
        return 0;
    }
    const int base = (raw.size() > 2 && raw[0] == '0' && (raw[1] == 'x' || raw[1] == 'X'))
                         ? 16
                         : 10;
    errno = 0;
    char* end = nullptr;
    const unsigned long long parsed = std::strtoull(raw.c_str(), &end, base);
    if (errno == 0 && end != nullptr && *end == '\0' && end != raw.c_str()) {
        return static_cast<uint64_t>(parsed);
    }
    uint64_t hash = 1469598103934665603ULL;
    for (unsigned char c : raw) {
        hash ^= static_cast<uint64_t>(c);
        hash *= 1099511628211ULL;
    }
    return hash;
}

StagePhase map_phase(const DuelState& state) {
    switch (state.phase) {
    case DuelPhase::Idle:
        return StagePhase::LobbyIdle;
    case DuelPhase::RoundPrepare:
        return StagePhase::RoundPrepare;
    case DuelPhase::CoinFlip:
        return StagePhase::CoinFlip;
    case DuelPhase::DishDecision:
        return StagePhase::DishDecision;
    case DuelPhase::CardPhaseFirst:
        return state.first_seat == SeatId::Host ? StagePhase::CardPhaseHost
                                                 : StagePhase::CardPhaseClient;
    case DuelPhase::CardPhaseSecond:
        return other_seat(state.first_seat) == SeatId::Host ? StagePhase::CardPhaseHost
                                                            : StagePhase::CardPhaseClient;
    case DuelPhase::GlassCommitFirst:
        return StagePhase::GlassCommitFirst;
    case DuelPhase::GlassCommitSecond:
        return StagePhase::GlassCommitSecond;
    case DuelPhase::GlassReveal:
        return StagePhase::GlassReveal;
    case DuelPhase::DrinkResolve:
        return StagePhase::DrinkResolve;
    case DuelPhase::RuleProposal:
        return StagePhase::FamRuleProposal;
    case DuelPhase::RoundEnd:
        return StagePhase::RoundEnd;
    case DuelPhase::MatchEnd:
        return StagePhase::MatchEnd;
    }
    return StagePhase::LobbyIdle;
}

DecisionKind map_decision_kind(uint32_t kind) {
    switch (kind) {
    case kDecisionDish:
        return DecisionKind::DishReroll;
    case kDecisionCard:
        return DecisionKind::CardPlay;
    case kDecisionGlass:
        return DecisionKind::GlassPick;
    case kDecisionRule:
        return DecisionKind::RuleDecision;
    default:
        return DecisionKind::None;
    }
}

std::vector<std::string> decision_labels(DecisionKind kind,
                                         const std::vector<uint32_t>& option_ids) {
    std::vector<std::string> labels;
    labels.reserve(option_ids.size());
    for (uint32_t id : option_ids) {
        switch (kind) {
        case DecisionKind::DishReroll:
            labels.push_back(id == 0u ? u8"接受酒单" : u8"重掷酒单");
            break;
        case DecisionKind::CardPlay:
            labels.push_back(id == 0u ? u8"出牌" : u8"结束出牌阶段");
            break;
        case DecisionKind::GlassPick:
            labels.push_back(std::string(u8"酒杯 ") + std::to_string(id + 1u));
            break;
        case DecisionKind::RuleDecision:
            labels.push_back(id == 0u ? u8"接受规则" : u8"重掷规则");
            break;
        case DecisionKind::None:
        case DecisionKind::PaidFamRule:
            labels.push_back(std::string(u8"选项 ") + std::to_string(id));
            break;
        }
    }
    return labels;
}

SeatHudView build_seat_hud(const SeatState& seat, bool is_local) {
    SeatHudView hud;
    hud.name = seat.name;
    hud.seat_is_local = is_local;
    hud.has_player_kit = seat.cap.has_player_kit;
    hud.alcohol_current = seat.drinker.alcohol_current;
    hud.alcohol_max = seat.drinker.alcohol_max;
    hud.alcohol_state = static_cast<int32_t>(seat.drinker.alcohol_state);
    hud.tp = static_cast<int32_t>(seat.drinker.total_tp);
    hud.coins = seat.coins;
    hud.hand_count = static_cast<int32_t>(seat.hand.size());
    hud.cup_counter = static_cast<int32_t>(seat.cup_counter);
    hud.busted = seat.drinker.busted;
    hud.overkill = seat.drinker.overkill;
    return hud;
}

int32_t effective_rule_cost(const DuelState& state, uint32_t rule_id) {
    const RuleDef* def = catalog::find_rule(rule_id);
    if (def == nullptr) {
        return 0;
    }
    return static_cast<int32_t>(def->cost) * std::max(1, state.coin_used_mult);
}

std::string outcome_summary(MatchOutcome outcome) {
    switch (outcome) {
    case MatchOutcome::HostWin:
        return u8"房主胜利";
    case MatchOutcome::ClientWin:
        return u8"客机胜利";
    case MatchOutcome::Draw:
        return u8"平局";
    case MatchOutcome::Aborted:
        return u8"对局中止";
    case MatchOutcome::Ongoing:
        return std::string();
    }
    return std::string();
}

SeatId expected_turn_seat(const DuelState& state) {
    if (state.pending_decision.active) {
        return state.pending_decision.seat;
    }
    switch (state.phase) {
    case DuelPhase::DishDecision:
        return state.mode == PvpMode::ModeB_ClientFam ? SeatId::Host : state.first_seat;
    case DuelPhase::CardPhaseFirst:
        return state.first_seat;
    case DuelPhase::CardPhaseSecond:
        return other_seat(state.first_seat);
    case DuelPhase::GlassCommitFirst:
        return state.first_seat;
    case DuelPhase::GlassCommitSecond:
        return other_seat(state.first_seat);
    case DuelPhase::RuleProposal:
        return state.mode == PvpMode::ModeB_ClientFam ? SeatId::Host
                                                       : state.active_rule_proposal_seat;
    default:
        return state.first_seat;
    }
}

} // namespace

StageFrame project_stage_frame(const DuelState& state,
                               SeatId viewer_seat,
                               const IEffectExecutor* effects,
                               const std::string& pause_reason) {
    StageFrame frame;
    frame.match_id = parse_match_id(state.match_id);
    frame.revision = state.revision;
    frame.mode = to_stage_mode(state.mode);
    frame.viewer_seat = to_stage_seat(viewer_seat);
    frame.turn = static_cast<int32_t>(state.round_number);
    frame.first_seat = to_stage_seat(state.first_seat);

    const bool paused = state.paused || !pause_reason.empty();
    frame.paused = paused;
    if (paused) {
        frame.phase = StagePhase::Paused;
        frame.pause_reason =
            pause_reason.empty() ? std::string(u8"对局已暂停，等待重连") : pause_reason;
    } else {
        frame.phase = map_phase(state);
    }

    const SeatId remote_seat = other_seat(viewer_seat);
    frame.local_seat_hud = build_seat_hud(state.seats[seat_index(viewer_seat)], true);
    frame.remote_seat_hud = build_seat_hud(state.seats[seat_index(remote_seat)], false);

    const uint8_t local_bit = static_cast<uint8_t>(1u << seat_index(viewer_seat));
    const uint8_t remote_bit = static_cast<uint8_t>(1u << seat_index(remote_seat));
    const bool reveal_phase = state.phase == DuelPhase::GlassReveal ||
                              state.phase == DuelPhase::DrinkResolve ||
                              state.phase == DuelPhase::MatchEnd;
    const bool commit_phase = state.phase == DuelPhase::GlassCommitFirst ||
                              state.phase == DuelPhase::GlassCommitSecond;
    const int8_t local_commit = viewer_seat == SeatId::Host ? state.glass_commit_seat0
                                                            : state.glass_commit_seat1;

    frame.board_glasses.reserve(state.board.size());
    for (size_t i = 0; i < state.board.size(); ++i) {
        const GlassState& glass = state.board[i];
        GlassView view;
        view.slot_index = static_cast<int32_t>(i);
        view.drink_id = static_cast<int32_t>(glass.drink_id);
        view.visible_to_viewer = !glass.destroyed;
        view.multiplier = glass.multiplier > 0 ? static_cast<float>(glass.multiplier) : 1.0f;
        view.opened = (glass.opened_by_mask & local_bit) != 0u;
        if (reveal_phase) {
            view.selected_by_local = (glass.selected_by_mask & local_bit) != 0u;
            view.selected_by_remote = (glass.selected_by_mask & remote_bit) != 0u;
        } else if (commit_phase) {
            view.selected_by_local =
                (glass.selected_by_mask & local_bit) != 0u ||
                local_commit == static_cast<int8_t>(i);
            // Secret commitment: the opponent's committed slot stays hidden
            // until GlassReveal/DrinkResolve.
            view.selected_by_remote = false;
        }
        frame.board_glasses.push_back(view);
    }

    const SeatState& local = state.seats[seat_index(viewer_seat)];
    frame.local_hand.reserve(local.hand.size());
    for (const CardInstance& card : local.hand) {
        CardView view;
        view.card_id = static_cast<int32_t>(card.card_id);
        view.rank = static_cast<int32_t>(card.rank);
        CardPlayRequest req;
        req.actor = viewer_seat;
        req.instance_id = card.instance_id;
        req.target_glass = -1;
        req.coin_choice = 0;
        if (effects != nullptr) {
            view.required_alcohol =
                effects->effective_card_required_alcohol(state, viewer_seat, card);
            view.playable = effects->can_play_card(state, req) == TrickDenyReason::None;
        } else {
            view.required_alcohol =
                card_exec::effective_card_required_alcohol(state, viewer_seat, card);
            view.playable = card_exec::can_play_card(state, req) == TrickDenyReason::None;
        }
        view.sealed = card.sealed;
        view.face_down = card.face_down;
        const CardDef* def = catalog::find_card(card.card_id);
        view.is_status =
            def != nullptr && (def->is_status || def->pool == CardPool::Status);
        view.remaining_turns = static_cast<int32_t>(card.remaining_turns);
        frame.local_hand.push_back(view);
    }

    for (uint32_t rule_id : state.active_rules) {
        RuleView view;
        view.rule_id = static_cast<int32_t>(rule_id);
        view.pending_next_round = false;
        view.cost = effective_rule_cost(state, rule_id);
        frame.active_rules.push_back(view);
    }
    for (uint32_t rule_id : state.pending_next_round_rules) {
        RuleView view;
        view.rule_id = static_cast<int32_t>(rule_id);
        view.pending_next_round = true;
        view.cost = effective_rule_cost(state, rule_id);
        frame.pending_rules.push_back(view);
    }

    if (state.pending_decision.active) {
        frame.prompt.request_id = state.pending_decision.decision_id;
        frame.prompt.for_local_seat = state.pending_decision.seat == viewer_seat;
        frame.prompt.kind = map_decision_kind(state.pending_decision.kind);
        frame.prompt.revision = state.revision;
        frame.prompt.option_labels =
            decision_labels(frame.prompt.kind, state.pending_decision.option_ids);
        frame.prompt.option_ids.reserve(state.pending_decision.option_ids.size());
        for (uint32_t id : state.pending_decision.option_ids) {
            frame.prompt.option_ids.push_back(static_cast<int32_t>(id));
        }
    }

    frame.result_summary = outcome_summary(state.outcome);
    return frame;
}

StageCue translate_duel_event_to_cue(const DuelEvent& ev, SeatId viewer_seat) {
    (void)viewer_seat;
    StageCue cue;
    cue.cue_id = ev.event_id;
    cue.revision = ev.revision;
    cue.kind = StageCueKind::NeutralTransition;
    cue.actor_seat = to_stage_seat(ev.actor_seat);
    cue.primary_id = static_cast<int32_t>(ev.arg0);
    cue.secondary_id = static_cast<int32_t>(ev.arg1);
    cue.value = static_cast<float>(ev.arg2);
    cue.supported_hint = true;

    switch (ev.kind) {
    case engine_event::MatchStarted:
    case engine_event::RoundPrepared:
    case engine_event::DishAccepted:
    case engine_event::CardPhaseEnded:
        cue.kind = StageCueKind::PhaseBanner;
        break;
    case engine_event::CoinFlipped:
        cue.kind = StageCueKind::CoinFlipAnim;
        break;
    case engine_event::DishDrawn:
    case engine_event::DishRerolled:
        cue.kind = StageCueKind::DishShowcase;
        break;
    case engine_event::GlassCommitted:
        cue.kind = StageCueKind::GlassSelectHidden;
        break;
    case engine_event::GlassesRevealed:
        cue.kind = StageCueKind::GlassRevealAnim;
        break;
    case engine_event::Drank:
    case engine_event::LastCallReset:
    case effect_ops::event_kind::PostDrinkPenalty:
        cue.kind = StageCueKind::DrinkAnim;
        break;
    case engine_event::Busted:
        cue.kind = StageCueKind::BustAnim;
        break;
    case engine_event::RuleProposed:
    case engine_event::RuleAccepted:
    case engine_event::RuleRerolled:
    case effect_ops::event_kind::RuleActivated:
    case effect_ops::event_kind::PaidFamRuleCast:
        cue.kind = StageCueKind::FamRuleCutIn;
        break;
    case engine_event::MatchEnded:
    case engine_event::MatchAborted:
        cue.kind = StageCueKind::MatchResultBanner;
        break;
    case effect_ops::event_kind::CardPlayed:
    case effect_ops::event_kind::CardEffect:
        cue.kind = StageCueKind::CardPlayedAnim;
        break;
    case engine_event::CardsDrawn:
    case effect_ops::event_kind::RuleEffect:
        cue.kind = StageCueKind::NeutralTransition;
        break;
    default:
        cue.kind = StageCueKind::NeutralTransition;
        cue.supported_hint = false;
        break;
    }
    return cue;
}

bool validate_local_stage_input(const StageInputEvent& input,
                                const DuelState& state,
                                SeatId viewer_seat) {
    const SeatState& local = state.seats[seat_index(viewer_seat)];
    const bool local_turn = expected_turn_seat(state) == viewer_seat;
    switch (input.kind) {
    case StageInputKind::DishAccept:
    case StageInputKind::DishReroll:
        return state.phase == DuelPhase::DishDecision && local_turn;
    case StageInputKind::PlayCard:
    case StageInputKind::EndCardPhase:
        return (state.phase == DuelPhase::CardPhaseFirst ||
                state.phase == DuelPhase::CardPhaseSecond) &&
               local_turn && local.cap.can_play_cards;
    case StageInputKind::PickGlass:
        return (state.phase == DuelPhase::GlassCommitFirst ||
                state.phase == DuelPhase::GlassCommitSecond) &&
               local_turn && local.cap.can_pick_glass;
    case StageInputKind::AcceptRule:
    case StageInputKind::RerollRule:
        return state.phase == DuelPhase::RuleProposal && local_turn &&
               local.cap.can_accept_or_change_rule;
    case StageInputKind::CastPaidFamRule:
        return state.mode == PvpMode::ModeB_ClientFam && viewer_seat == SeatId::Client &&
               local.cap.can_cast_paid_fam_rule &&
               (state.phase == DuelPhase::DishDecision ||
                state.phase == DuelPhase::CardPhaseFirst ||
                state.phase == DuelPhase::CardPhaseSecond ||
                state.phase == DuelPhase::GlassCommitFirst ||
                state.phase == DuelPhase::GlassCommitSecond);
    case StageInputKind::InviteSend:
    case StageInputKind::InviteAccept:
    case StageInputKind::InviteReject:
        return state.phase == DuelPhase::Idle;
    case StageInputKind::LeaveMatch:
        // Allowed while the match is ongoing (abort) and after MatchEnd
        // (return to lobby); never reject a player's leave request.
        return true;
    }
    return false;
}

bool translate_stage_input(const StageInputEvent& input,
                           const DuelState& state,
                           SeatId viewer_seat,
                           DuelIntent& out_intent) {
    out_intent = DuelIntent{};
    out_intent.seat = viewer_seat;
    out_intent.expected_revision = input.expected_revision;
    out_intent.idempotency_key = input.input_id;
    out_intent.decision_id = state.pending_decision.decision_id;
    switch (input.kind) {
    case StageInputKind::DishAccept:
        out_intent.kind = DuelIntentKind::AcceptDish;
        return true;
    case StageInputKind::DishReroll:
        out_intent.kind = DuelIntentKind::RerollDish;
        return true;
    case StageInputKind::PlayCard:
        out_intent.kind = DuelIntentKind::PlayCard;
        out_intent.arg0 = input.arg0;
        out_intent.arg1 = input.arg1;
        out_intent.arg2 = input.arg2;
        return true;
    case StageInputKind::EndCardPhase:
        out_intent.kind = DuelIntentKind::PassCardPhase;
        return true;
    case StageInputKind::PickGlass:
        out_intent.kind = DuelIntentKind::CommitGlassPick;
        out_intent.arg0 = input.arg0;
        out_intent.arg1 = -1;
        return true;
    case StageInputKind::AcceptRule:
        out_intent.kind = DuelIntentKind::AcceptRuleProposal;
        return true;
    case StageInputKind::RerollRule:
        out_intent.kind = DuelIntentKind::RerollRuleProposal;
        return true;
    case StageInputKind::CastPaidFamRule:
        out_intent.kind = DuelIntentKind::CastPaidFamRule;
        out_intent.arg0 = input.arg0;
        return true;
    case StageInputKind::LeaveMatch: {
        out_intent.kind = DuelIntentKind::AbortMatch;
        const bool post_match = state.phase == DuelPhase::MatchEnd ||
                                state.outcome != MatchOutcome::Ongoing;
        out_intent.arg0 = post_match ? 1 : input.arg0;
        return true;
    }
    case StageInputKind::InviteSend:
    case StageInputKind::InviteAccept:
    case StageInputKind::InviteReject:
        return false;
    }
    return false;
}

StageDirector::StageDirector(IStageAdapter& adapter, SeatId viewer_seat)
    : StageDirector(&adapter, viewer_seat) {}

StageDirector::StageDirector(IStageAdapter* adapter, SeatId viewer_seat)
    : adapter_(adapter), viewer_seat_(viewer_seat) {}

void StageDirector::record_error(const std::string& message) {
    last_error_ = message;
}

void StageDirector::record_warning(const std::string& message) {
    last_warning_ = message;
    warnings_.push_back(message);
}

bool StageDirector::prepare(StageMode mode) {
    if (adapter_ == nullptr) {
        record_error("StageDirector::prepare: null adapter");
        return false;
    }
    if (!adapter_->prepare(mode, to_stage_seat(viewer_seat_))) {
        record_error(adapter_->last_error());
        return false;
    }
    fence_.reset();
    fence_.set_fencing_active(true);
    has_frame_ = false;
    last_frame_ = StageFrame{};
    last_error_.clear();
    return true;
}

bool StageDirector::bind() {
    if (adapter_ == nullptr) {
        record_error("StageDirector::bind: null adapter");
        return false;
    }
    if (!adapter_->bind()) {
        record_error(adapter_->last_error());
        return false;
    }
    last_error_.clear();
    return true;
}

void StageDirector::teardown() {
    if (adapter_ != nullptr) {
        adapter_->teardown();
    }
    fence_.reset();
    fence_.set_fencing_active(false);
    has_frame_ = false;
    last_frame_ = StageFrame{};
    last_error_.clear();
    last_warning_.clear();
    warnings_.clear();
}

bool StageDirector::sync_state(const DuelState& state,
                               const IEffectExecutor* effects,
                               const std::string& pause_reason) {
    if (adapter_ == nullptr) {
        record_warning("StageDirector::sync_state: null adapter");
        return false;
    }
    const StageFrame frame =
        project_stage_frame(state, viewer_seat_, effects, pause_reason);
    last_frame_ = frame;
    if (!adapter_->present(frame)) {
        const std::string reason = adapter_->last_error();
        record_warning(reason.empty() ? "present rejected by stage adapter" : reason);
        return false;
    }
    has_frame_ = true;
    fence_.set_fencing_active(true);
    last_error_.clear();
    return true;
}

size_t StageDirector::dispatch_events(const std::vector<DuelEvent>& events) {
    if (adapter_ == nullptr) {
        record_warning("StageDirector::dispatch_events: null adapter");
        return 0;
    }
    size_t dispatched = 0;
    for (const DuelEvent& event : events) {
        StageCue cue = translate_duel_event_to_cue(event, viewer_seat_);
        if (cue.cue_id == 0) {
            cue.cue_id = ++synthetic_cue_id_;
        }
        StageCue normalized;
        if (!fence_.allow_cue(cue, normalized)) {
            continue;
        }
        if (adapter_->enqueue_cue(normalized)) {
            ++dispatched;
        } else {
            const std::string reason = adapter_->last_error();
            if (!reason.empty()) {
                record_warning(reason);
            }
        }
    }
    return dispatched;
}

bool StageDirector::poll_intent(const DuelState& state, DuelIntent& out_intent) {
    if (adapter_ == nullptr) {
        return false;
    }
    StageInputEvent input;
    while (adapter_->poll_input(input)) {
        if (adapter_->state() != StageLifecycleState::Active) {
            continue;
        }
        if (state.paused || !has_frame_ || last_frame_.paused) {
            continue;
        }
        if (input.expected_revision != state.revision ||
            last_frame_.revision != state.revision) {
            continue;
        }
        StageFrame validation_frame = last_frame_;
        validation_frame.revision = state.revision;
        if (!fence_.accept_input(input, validation_frame, adapter_->state())) {
            continue;
        }
        if (!validate_local_stage_input(input, state, viewer_seat_)) {
            continue;
        }
        if (!translate_stage_input(input, state, viewer_seat_, out_intent)) {
            continue;
        }
        last_error_.clear();
        return true;
    }
    return false;
}

} // namespace pgmp::pvp
