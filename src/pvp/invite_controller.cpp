#include "invite_controller.hpp"

namespace pgmp::pvp {

namespace {

InviteResult fail(InviteError error) {
    InviteResult result;
    result.error = error;
    return result;
}

InviteResult pass() {
    InviteResult result;
    result.ok = true;
    return result;
}

} // namespace

uint64_t InviteController::effective_timeout(uint32_t requested_ms) const {
    if (requested_ms == 0) {
        return kDefaultTimeoutMs;
    }
    return requested_ms;
}

InviteResult InviteController::send_offer(const InviteContext& ctx,
                                          pgmp::v3::InviteOfferV3& out) {
    if (is_pending()) {
        return fail(InviteError::OfferAlreadyActive);
    }
    if (!ctx.local_lobby_ready) {
        return fail(InviteError::NotInLobby);
    }
    if (!ctx.remote_lobby_ready) {
        return fail(InviteError::PeerNotReady);
    }

    const uint64_t timeout = effective_timeout(ctx.timeout_ms);
    const uint32_t invite_id = ++next_invite_id_;
    state_ = InviteState::OutgoingPending;
    active_invite_id_ = invite_id;
    last_invite_id_ = invite_id;
    settings_revision_ = ctx.settings_revision;
    profile_hash_ = ctx.profile_hash;
    timeout_ms_ = static_cast<uint32_t>(timeout);
    deadline_ms_ = ctx.now_ms + timeout;
    last_cancel_reason_ = InviteCancelReason::None;
    last_offer_.invite_id = invite_id;
    last_offer_.settings_revision = ctx.settings_revision;
    last_offer_.profile_hash = ctx.profile_hash;
    last_offer_.timeout_ms = timeout_ms_;
    out = last_offer_;
    return pass();
}

InviteResult InviteController::on_offer_received(const pgmp::v3::InviteOfferV3& offer,
                                                 const InviteContext& ctx) {
    if (is_pending()) {
        return fail(InviteError::OfferAlreadyActive);
    }
    if (offer.invite_id == 0) {
        return fail(InviteError::InviteIdMismatch);
    }
    if (!ctx.local_lobby_ready) {
        return fail(InviteError::NotInLobby);
    }
    if (!ctx.remote_lobby_ready) {
        return fail(InviteError::PeerNotReady);
    }

    const uint32_t requested_timeout =
        offer.timeout_ms != 0 ? offer.timeout_ms : ctx.timeout_ms;
    const uint64_t timeout = effective_timeout(requested_timeout);
    state_ = InviteState::IncomingPending;
    active_invite_id_ = offer.invite_id;
    last_invite_id_ = offer.invite_id;
    settings_revision_ = offer.settings_revision;
    profile_hash_ = offer.profile_hash;
    timeout_ms_ = static_cast<uint32_t>(timeout);
    deadline_ms_ = ctx.now_ms + timeout;
    last_cancel_reason_ = InviteCancelReason::None;
    last_offer_ = offer;
    last_offer_.timeout_ms = timeout_ms_;
    return pass();
}

InviteResult InviteController::accept_incoming(const InviteContext& ctx,
                                               pgmp::v3::InviteResponseV3& out) {
    if (state_ != InviteState::IncomingPending) {
        return fail(InviteError::NoActiveOffer);
    }
    if (!ctx.local_lobby_ready) {
        return fail(InviteError::NotInLobby);
    }
    if (!ctx.remote_lobby_ready) {
        return fail(InviteError::PeerNotReady);
    }
    if (ctx.now_ms >= deadline_ms_) {
        cancel_internal(InviteCancelReason::Timeout);
        return fail(InviteError::TimedOut);
    }
    if (ctx.settings_revision != settings_revision_) {
        cancel_internal(InviteCancelReason::SettingsChanged);
        return fail(InviteError::SettingsDrift);
    }
    if (ctx.profile_hash != profile_hash_) {
        cancel_internal(InviteCancelReason::SettingsChanged);
        return fail(InviteError::ProfileDrift);
    }

    out.invite_id = active_invite_id_;
    out.accepted = true;
    out.reject_reason = pgmp::v3::InviteRejectReasonV3::None;
    last_response_ = out;
    state_ = InviteState::Accepted;
    active_invite_id_ = 0;
    deadline_ms_ = 0;
    return pass();
}

InviteResult InviteController::reject_incoming(const InviteContext& ctx,
                                               pgmp::v3::InviteResponseV3& out,
                                               pgmp::v3::InviteRejectReasonV3 reason) {
    (void)ctx;
    if (state_ != InviteState::IncomingPending) {
        return fail(InviteError::NoActiveOffer);
    }
    out.invite_id = active_invite_id_;
    out.accepted = false;
    out.reject_reason = reason;
    last_response_ = out;
    state_ = InviteState::Cancelled;
    active_invite_id_ = 0;
    deadline_ms_ = 0;
    last_cancel_reason_ = InviteCancelReason::Rejected;
    return pass();
}

InviteResult InviteController::on_response_received(const pgmp::v3::InviteResponseV3& resp,
                                                    const InviteContext& ctx) {
    if (state_ != InviteState::OutgoingPending) {
        return fail(InviteError::NoActiveOffer);
    }
    if (resp.invite_id != active_invite_id_) {
        return fail(InviteError::InviteIdMismatch);
    }
    last_response_ = resp;

    if (!resp.accepted) {
        state_ = InviteState::Cancelled;
        active_invite_id_ = 0;
        deadline_ms_ = 0;
        last_cancel_reason_ = InviteCancelReason::Rejected;
        return pass();
    }
    if (ctx.now_ms >= deadline_ms_) {
        cancel_internal(InviteCancelReason::Timeout);
        return fail(InviteError::TimedOut);
    }
    if (!ctx.local_lobby_ready) {
        cancel_internal(InviteCancelReason::PhaseLeft);
        return fail(InviteError::NotInLobby);
    }
    if (!ctx.remote_lobby_ready) {
        cancel_internal(InviteCancelReason::Rejected);
        return fail(InviteError::PeerNotReady);
    }
    if (ctx.settings_revision != settings_revision_) {
        cancel_internal(InviteCancelReason::SettingsChanged);
        return fail(InviteError::SettingsDrift);
    }
    if (ctx.profile_hash != profile_hash_) {
        cancel_internal(InviteCancelReason::SettingsChanged);
        return fail(InviteError::ProfileDrift);
    }

    state_ = InviteState::Accepted;
    active_invite_id_ = 0;
    deadline_ms_ = 0;
    return pass();
}

InviteResult InviteController::cancel_internal(InviteCancelReason reason) {
    if (state_ != InviteState::OutgoingPending && state_ != InviteState::IncomingPending &&
        state_ != InviteState::Accepted) {
        return fail(InviteError::NoActiveOffer);
    }
    state_ = InviteState::Cancelled;
    active_invite_id_ = 0;
    deadline_ms_ = 0;
    last_cancel_reason_ = reason;
    return pass();
}

InviteResult InviteController::cancel_on_settings_change() {
    return cancel_internal(InviteCancelReason::SettingsChanged);
}

InviteResult InviteController::cancel_on_disconnect() {
    return cancel_internal(InviteCancelReason::Disconnected);
}

InviteResult InviteController::cancel_on_phase_leave() {
    return cancel_internal(InviteCancelReason::PhaseLeft);
}

bool InviteController::tick(uint64_t now_ms) {
    if (!is_pending()) {
        return false;
    }
    if (now_ms < deadline_ms_) {
        return false;
    }
    cancel_internal(InviteCancelReason::Timeout);
    return true;
}

bool InviteController::reset_to_idle() {
    if (is_pending()) {
        return false;
    }
    state_ = InviteState::Idle;
    active_invite_id_ = 0;
    deadline_ms_ = 0;
    settings_revision_ = 0;
    profile_hash_ = 0;
    last_cancel_reason_ = InviteCancelReason::None;
    last_response_ = pgmp::v3::InviteResponseV3{};
    return true;
}

pgmp::v3::InviteCancelV3 InviteController::make_cancel_message(uint32_t reason) const {
    pgmp::v3::InviteCancelV3 msg;
    msg.invite_id = active_invite_id_ != 0 ? active_invite_id_ : last_invite_id_;
    msg.reason = reason;
    return msg;
}

} // namespace pgmp::pvp
