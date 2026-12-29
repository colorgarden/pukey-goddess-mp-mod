#pragma once

#include "../src/pvp/invite_controller.hpp"
#include "test_support.hpp"

namespace pgmp::pvp::test {

inline InviteContext make_ctx(uint32_t rev, uint32_t hash, uint64_t now_ms,
                              uint32_t timeout_ms = 10000) {
    InviteContext ctx;
    ctx.settings_revision = rev;
    ctx.profile_hash = hash;
    ctx.timeout_ms = timeout_ms;
    ctx.now_ms = now_ms;
    return ctx;
}

inline void check_invite_outgoing_and_monotonic_ids() {
    InviteController invites;
    PGMP_ASSERT_EQ(invites.state(), InviteState::Idle);
    PGMP_ASSERT(!invites.is_pending());

    pgmp::v3::InviteOfferV3 offer;
    const InviteResult sent = invites.send_offer(make_ctx(7, 0xAABBCCDDu, 1000), offer);
    PGMP_ASSERT(sent.ok);
    PGMP_ASSERT_EQ(invites.state(), InviteState::OutgoingPending);
    PGMP_ASSERT_EQ(offer.invite_id, 1u);
    PGMP_ASSERT_EQ(offer.settings_revision, 7u);
    PGMP_ASSERT_EQ(offer.profile_hash, 0xAABBCCDDu);
    PGMP_ASSERT_EQ(offer.timeout_ms, 10000u);
    PGMP_ASSERT_EQ(invites.deadline_ms(), 11000u);

    PGMP_ASSERT(!invites.send_offer(make_ctx(7, 0xAABBCCDDu, 1200), offer).ok);
    pgmp::v3::InviteOfferV3 incoming;
    incoming.invite_id = 9;
    incoming.settings_revision = 7;
    incoming.profile_hash = 0xAABBCCDDu;
    incoming.timeout_ms = 5000;
    PGMP_ASSERT_EQ(invites.on_offer_received(incoming, make_ctx(7, 0xAABBCCDDu, 1200)).error,
                   InviteError::OfferAlreadyActive);

    pgmp::v3::InviteResponseV3 bad;
    bad.invite_id = 99;
    bad.accepted = true;
    PGMP_ASSERT_EQ(invites.on_response_received(bad, make_ctx(7, 0xAABBCCDDu, 1300)).error,
                   InviteError::InviteIdMismatch);
    PGMP_ASSERT_EQ(invites.state(), InviteState::OutgoingPending);

    pgmp::v3::InviteResponseV3 accepted;
    accepted.invite_id = 1;
    accepted.accepted = true;
    PGMP_ASSERT(invites.on_response_received(accepted, make_ctx(7, 0xAABBCCDDu, 1500)).ok);
    PGMP_ASSERT_EQ(invites.state(), InviteState::Accepted);
    PGMP_ASSERT_EQ(invites.active_invite_id(), 0u);
    PGMP_ASSERT_EQ(invites.last_invite_id(), 1u);
    PGMP_ASSERT_EQ(invites.deadline_ms(), 0u);
    PGMP_ASSERT(invites.last_response().accepted);

    PGMP_ASSERT(invites.reset_to_idle());
    PGMP_ASSERT_EQ(invites.state(), InviteState::Idle);
    pgmp::v3::InviteOfferV3 second;
    PGMP_ASSERT(invites.send_offer(make_ctx(7, 0xAABBCCDDu, 2000), second).ok);
    PGMP_ASSERT_EQ(second.invite_id, 2u);
    PGMP_ASSERT(second.invite_id > offer.invite_id);
}

inline void check_invite_incoming_accept_reject() {
    InviteController invites;
    pgmp::v3::InviteOfferV3 offer;
    offer.invite_id = 42;
    offer.settings_revision = 5;
    offer.profile_hash = 0x1234u;
    offer.timeout_ms = 4000;
    PGMP_ASSERT(invites.on_offer_received(offer, make_ctx(5, 0x1234u, 2000)).ok);
    PGMP_ASSERT_EQ(invites.state(), InviteState::IncomingPending);
    PGMP_ASSERT_EQ(invites.deadline_ms(), 6000u);
    PGMP_ASSERT_EQ(invites.last_offer().invite_id, 42u);

    pgmp::v3::InviteOfferV3 duplicate = offer;
    duplicate.invite_id = 43;
    PGMP_ASSERT_EQ(invites.on_offer_received(duplicate, make_ctx(5, 0x1234u, 2100)).error,
                   InviteError::OfferAlreadyActive);

    pgmp::v3::InviteResponseV3 response;
    PGMP_ASSERT(invites.accept_incoming(make_ctx(5, 0x1234u, 2500), response).ok);
    PGMP_ASSERT_EQ(invites.state(), InviteState::Accepted);
    PGMP_ASSERT_EQ(response.invite_id, 42u);
    PGMP_ASSERT(response.accepted);
    PGMP_ASSERT_EQ(response.reject_reason, pgmp::v3::InviteRejectReasonV3::None);

    PGMP_ASSERT(invites.reset_to_idle());
    pgmp::v3::InviteOfferV3 reject_offer = offer;
    reject_offer.invite_id = 43;
    PGMP_ASSERT(invites.on_offer_received(reject_offer, make_ctx(5, 0x1234u, 3000)).ok);
    PGMP_ASSERT(invites.reject_incoming(make_ctx(5, 0x1234u, 3100), response).ok);
    PGMP_ASSERT_EQ(invites.state(), InviteState::Cancelled);
    PGMP_ASSERT(!response.accepted);
    PGMP_ASSERT_EQ(response.invite_id, 43u);
    PGMP_ASSERT_EQ(response.reject_reason, pgmp::v3::InviteRejectReasonV3::Declined);
    PGMP_ASSERT_EQ(invites.last_cancel_reason(), InviteCancelReason::Rejected);
}

inline void check_invite_timeout_and_cancel_paths() {
    InviteController invites;
    pgmp::v3::InviteOfferV3 offer;
    PGMP_ASSERT(invites.send_offer(make_ctx(1, 2, 0, 10000), offer).ok);
    PGMP_ASSERT_EQ(invites.deadline_ms(), 10000u);
    PGMP_ASSERT(!invites.tick(9999));
    PGMP_ASSERT_EQ(invites.state(), InviteState::OutgoingPending);
    PGMP_ASSERT(invites.tick(10000));
    PGMP_ASSERT_EQ(invites.state(), InviteState::Cancelled);
    PGMP_ASSERT_EQ(invites.last_cancel_reason(), InviteCancelReason::Timeout);
    PGMP_ASSERT(!invites.tick(20000));

    PGMP_ASSERT(invites.reset_to_idle());
    pgmp::v3::InviteOfferV3 incoming;
    incoming.invite_id = 8;
    incoming.settings_revision = 1;
    incoming.profile_hash = 2;
    incoming.timeout_ms = 10000;
    PGMP_ASSERT(invites.on_offer_received(incoming, make_ctx(1, 2, 5000)).ok);
    PGMP_ASSERT_EQ(invites.deadline_ms(), 15000u);
    PGMP_ASSERT(invites.tick(15000));
    PGMP_ASSERT_EQ(invites.state(), InviteState::Cancelled);
    PGMP_ASSERT_EQ(invites.last_cancel_reason(), InviteCancelReason::Timeout);

    PGMP_ASSERT(invites.reset_to_idle());
    PGMP_ASSERT(invites.on_offer_received(incoming, make_ctx(1, 2, 0)).ok);
    pgmp::v3::InviteResponseV3 response;
    PGMP_ASSERT_EQ(invites.accept_incoming(make_ctx(1, 2, 10000), response).error,
                   InviteError::TimedOut);
    PGMP_ASSERT_EQ(invites.state(), InviteState::Cancelled);

    PGMP_ASSERT(invites.reset_to_idle());
    PGMP_ASSERT(invites.send_offer(make_ctx(1, 2, 0, 0), offer).ok);
    PGMP_ASSERT_EQ(invites.deadline_ms(), 10000u);

    PGMP_ASSERT_EQ(invites.cancel_on_disconnect().error, InviteError::None);
    PGMP_ASSERT_EQ(invites.state(), InviteState::Cancelled);
    PGMP_ASSERT_EQ(invites.last_cancel_reason(), InviteCancelReason::Disconnected);
    PGMP_ASSERT_EQ(invites.cancel_on_disconnect().error, InviteError::NoActiveOffer);

    PGMP_ASSERT(invites.reset_to_idle());
    PGMP_ASSERT(invites.on_offer_received(incoming, make_ctx(1, 2, 0)).ok);
    PGMP_ASSERT(invites.cancel_on_phase_leave().ok);
    PGMP_ASSERT_EQ(invites.state(), InviteState::Cancelled);
    PGMP_ASSERT_EQ(invites.last_cancel_reason(), InviteCancelReason::PhaseLeft);
    PGMP_ASSERT_EQ(invites.make_cancel_message(7).invite_id, 8u);
    PGMP_ASSERT_EQ(invites.make_cancel_message(7).reason, 7u);
}

inline void check_invite_drift_and_readiness() {
    InviteController invites;
    pgmp::v3::InviteOfferV3 incoming;
    incoming.invite_id = 5;
    incoming.settings_revision = 3;
    incoming.profile_hash = 0xAAu;
    incoming.timeout_ms = 10000;

    PGMP_ASSERT(invites.on_offer_received(incoming, make_ctx(3, 0xAAu, 0)).ok);
    pgmp::v3::InviteResponseV3 response;
    PGMP_ASSERT_EQ(invites.accept_incoming(make_ctx(4, 0xAAu, 100), response).error,
                   InviteError::SettingsDrift);
    PGMP_ASSERT_EQ(invites.state(), InviteState::Cancelled);
    PGMP_ASSERT_EQ(invites.last_cancel_reason(), InviteCancelReason::SettingsChanged);

    PGMP_ASSERT(invites.reset_to_idle());
    PGMP_ASSERT(invites.on_offer_received(incoming, make_ctx(3, 0xAAu, 0)).ok);
    PGMP_ASSERT_EQ(invites.accept_incoming(make_ctx(3, 0xBBu, 100), response).error,
                   InviteError::ProfileDrift);
    PGMP_ASSERT_EQ(invites.state(), InviteState::Cancelled);

    PGMP_ASSERT(invites.reset_to_idle());
    pgmp::v3::InviteOfferV3 outgoing;
    PGMP_ASSERT(invites.send_offer(make_ctx(3, 0xAAu, 0), outgoing).ok);
    pgmp::v3::InviteResponseV3 accepted;
    accepted.invite_id = outgoing.invite_id;
    accepted.accepted = true;
    PGMP_ASSERT_EQ(invites.on_response_received(accepted, make_ctx(4, 0xAAu, 100)).error,
                   InviteError::SettingsDrift);
    PGMP_ASSERT_EQ(invites.state(), InviteState::Cancelled);

    PGMP_ASSERT(invites.reset_to_idle());
    PGMP_ASSERT(invites.send_offer(make_ctx(3, 0xAAu, 0), outgoing).ok);
    accepted.invite_id = outgoing.invite_id;
    PGMP_ASSERT_EQ(invites.on_response_received(accepted, make_ctx(3, 0xBBu, 100)).error,
                   InviteError::ProfileDrift);
    PGMP_ASSERT_EQ(invites.state(), InviteState::Cancelled);

    PGMP_ASSERT(invites.reset_to_idle());
    PGMP_ASSERT(invites.on_offer_received(incoming, make_ctx(3, 0xAAu, 0)).ok);
    InviteContext not_local = make_ctx(3, 0xAAu, 100);
    not_local.local_lobby_ready = false;
    PGMP_ASSERT_EQ(invites.accept_incoming(not_local, response).error, InviteError::NotInLobby);
    PGMP_ASSERT_EQ(invites.state(), InviteState::IncomingPending);
    InviteContext not_remote = make_ctx(3, 0xAAu, 100);
    not_remote.remote_lobby_ready = false;
    PGMP_ASSERT_EQ(invites.accept_incoming(not_remote, response).error,
                   InviteError::PeerNotReady);
    PGMP_ASSERT_EQ(invites.state(), InviteState::IncomingPending);
    PGMP_ASSERT(invites.accept_incoming(make_ctx(3, 0xAAu, 200), response).ok);

    PGMP_ASSERT(invites.reset_to_idle());
    InviteContext send_local = make_ctx(3, 0xAAu, 0);
    send_local.local_lobby_ready = false;
    PGMP_ASSERT_EQ(invites.send_offer(send_local, outgoing).error, InviteError::NotInLobby);
    PGMP_ASSERT_EQ(invites.state(), InviteState::Idle);
    InviteContext send_remote = make_ctx(3, 0xAAu, 0);
    send_remote.remote_lobby_ready = false;
    PGMP_ASSERT_EQ(invites.send_offer(send_remote, outgoing).error, InviteError::PeerNotReady);
    PGMP_ASSERT_EQ(invites.state(), InviteState::Idle);

    InviteContext recv_local = make_ctx(3, 0xAAu, 0);
    recv_local.local_lobby_ready = false;
    PGMP_ASSERT_EQ(invites.on_offer_received(incoming, recv_local).error,
                   InviteError::NotInLobby);
    PGMP_ASSERT(invites.on_offer_received(incoming, make_ctx(3, 0xAAu, 0)).ok);
    PGMP_ASSERT(invites.cancel_on_settings_change().ok);
    PGMP_ASSERT_EQ(invites.state(), InviteState::Cancelled);
    PGMP_ASSERT_EQ(invites.last_cancel_reason(), InviteCancelReason::SettingsChanged);
}

} // namespace pgmp::pvp::test
