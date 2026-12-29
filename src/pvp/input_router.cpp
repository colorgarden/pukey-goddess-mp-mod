#include "input_router.hpp"

namespace pgmp::pvp {

InputRouter::InputRouter(const StagePresentationFence* fence) : fence_(fence) {}

InputRouter::InputRouter(const StagePresentationFence& fence) : fence_(&fence) {}

InputRouter::InputRouter(bool pvp_fenced) : pvp_fenced_(pvp_fenced) {}

bool InputRouter::pvp_fenced() const {
    return pvp_fenced_ || (fence_ != nullptr && fence_->fencing_active());
}

void InputRouter::reset() {
    lobby_router_.reset();
}

InputRouteDecision InputRouter::route_lobby(bool has_native_interact_focus,
                                            bool aim_hit_remote,
                                            bool has_pending_incoming_invite,
                                            bool in_idle_lobby,
                                            bool key_e_down,
                                            bool key_enter_down) {
    const InputRouteDecision decision = lobby_router_.route(has_native_interact_focus,
                                                            aim_hit_remote,
                                                            has_pending_incoming_invite,
                                                            in_idle_lobby,
                                                            key_e_down,
                                                            key_enter_down);
    if (pvp_fenced() && decision == InputRouteDecision::NativeInteract) {
        return InputRouteDecision::None;
    }
    return decision;
}

InputRouteDecision InputRouter::route_lobby(const LobbyInputSnapshot& snapshot) {
    return route_lobby(snapshot.has_native_interact_focus,
                       snapshot.aim_hit_remote,
                       snapshot.has_pending_incoming_invite,
                       snapshot.in_idle_lobby,
                       snapshot.key_e_down,
                       snapshot.key_enter_down);
}

bool InputRouter::route_duel_click(const StageFrame& frame,
                                   StageInputKind kind,
                                   int32_t arg0,
                                   int32_t arg1,
                                   uint64_t input_id,
                                   StageInputEvent& out_event,
                                   uint64_t request_id) {
    if (frame.paused || frame.phase == StagePhase::Paused) {
        return false;
    }
    if (kind == StageInputKind::InviteSend || kind == StageInputKind::InviteAccept ||
        kind == StageInputKind::InviteReject) {
        return false;
    }
    if (frame.phase == StagePhase::MatchEnd && kind != StageInputKind::LeaveMatch) {
        return false;
    }
    StageInputEvent event;
    event.input_id = input_id;
    event.expected_revision = frame.revision;
    event.request_id =
        request_id != 0 ? request_id : frame.prompt.request_id;
    event.kind = kind;
    event.arg0 = arg0;
    event.arg1 = arg1;
    out_event = event;
    return true;
}

bool InputRouter::route_duel_input(const StageFrame& frame,
                                   StageInputKind kind,
                                   int32_t arg0,
                                   int32_t arg1,
                                   uint64_t input_id,
                                   StageInputEvent& out_event,
                                   uint64_t request_id) {
    return route_duel_click(frame, kind, arg0, arg1, input_id, out_event, request_id);
}

bool InputRouter::route_duel_ui(const StageFrame& frame,
                                StageInputKind kind,
                                int32_t arg0,
                                int32_t arg1,
                                uint64_t input_id,
                                StageInputEvent& out_event,
                                uint64_t request_id) {
    return route_duel_click(frame, kind, arg0, arg1, input_id, out_event, request_id);
}

bool InputRouter::route_duel(const StageFrame& frame,
                             const DuelInputSnapshot& snapshot,
                             StageInputEvent& out_event) {
    if (!snapshot.ui_submit) {
        return false;
    }
    return route_duel_click(frame,
                            snapshot.kind,
                            snapshot.arg0,
                            snapshot.arg1,
                            snapshot.input_id,
                            out_event,
                            snapshot.request_id);
}

UnifiedRouteResult InputRouter::dispatch(const LobbyInputSnapshot& lobby,
                                         const DuelInputSnapshot& duel,
                                         bool in_duel,
                                         const StageFrame& frame) {
    UnifiedRouteResult result;
    if (in_duel) {
        if (duel.ui_submit && route_duel(frame, duel, result.input)) {
            result.kind = UnifiedRouteKind::DuelStageInput;
            return result;
        }
        const bool native_key =
            duel.native_key_e || duel.native_key_enter || duel.native_key_space;
        if (native_key && pvp_fenced()) {
            result.kind = UnifiedRouteKind::NativeBlocked;
            result.native_blocked = true;
            return result;
        }
        return result;
    }

    const InputRouteDecision lobby_decision = route_lobby(lobby);
    if (lobby_decision != InputRouteDecision::None) {
        result.kind = UnifiedRouteKind::LobbyRoute;
        result.lobby = lobby_decision;
    }
    return result;
}

} // namespace pgmp::pvp
