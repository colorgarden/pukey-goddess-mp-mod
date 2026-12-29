#pragma once

#include "../src/pvp/world_link.hpp"
#include "avatar_invite_fakes.hpp"
#include "lobby_world_fakes.hpp"
#include "test_support.hpp"

namespace pgmp::pvp::test {

inline void check_world_invite_and_reinvite_lifecycle() {
    FakeWorldBridge world;
    world.search_mode = true;
    FakeAvatarBridge avatar_bridge;
    WorldLinkConfig host_config = make_config(WorldRole::Host, 0);
    host_config.settings_revision = 4;
    host_config.profile_hash = 0xCAFEu;
    WorldLink host(host_config, world, avatar_bridge);

    pgmp::v3::InviteOfferV3 offer;
    PGMP_ASSERT(!host.in_idle_lobby());
    const InviteResult early = host.send_invite(0, offer);
    PGMP_ASSERT(!early.ok);
    PGMP_ASSERT_EQ(early.error, InviteError::NotInLobby);

    PGMP_ASSERT(host.enter_idle_lobby());
    PGMP_ASSERT(host.in_idle_lobby());
    PGMP_ASSERT(host.send_invite(1000, offer).ok);
    PGMP_ASSERT_EQ(offer.invite_id, 1u);
    PGMP_ASSERT_EQ(offer.settings_revision, 4u);
    PGMP_ASSERT_EQ(offer.profile_hash, 0xCAFEu);
    PGMP_ASSERT_EQ(offer.timeout_ms, 10000u);
    PGMP_ASSERT(!host.send_invite(1100, offer).ok);

    pgmp::v3::InviteResponseV3 response;
    response.invite_id = 1;
    response.accepted = true;
    PGMP_ASSERT(host.receive_invite_response(response, 1200).ok);
    PGMP_ASSERT_EQ(host.invites().state(), InviteState::Accepted);

    pgmp::v3::InviteOfferV3 second;
    PGMP_ASSERT_EQ(host.send_invite(1300, second).error, InviteError::NotInLobby);

    host.leave_idle_lobby();
    PGMP_ASSERT(!host.in_idle_lobby());
    PGMP_ASSERT_EQ(host.invites().state(), InviteState::Cancelled);
    PGMP_ASSERT_EQ(host.invites().last_cancel_reason(), InviteCancelReason::PhaseLeft);
    PGMP_ASSERT_EQ(host.route_input(false, true, true, false), InputRouteDecision::None);
    PGMP_ASSERT_EQ(host.route_input(false, true, false, false), InputRouteDecision::None);
    PGMP_ASSERT_EQ(host.send_invite(1400, second).error, InviteError::NotInLobby);

    PGMP_ASSERT(host.enter_idle_lobby());
    PGMP_ASSERT_EQ(host.invites().state(), InviteState::Idle);
    PGMP_ASSERT(host.send_invite(2000, second).ok);
    PGMP_ASSERT_EQ(second.invite_id, 2u);
    PGMP_ASSERT(second.invite_id > offer.invite_id);
    PGMP_ASSERT_EQ(host.route_input(false, true, true, false), InputRouteDecision::InviteSend);
    PGMP_ASSERT_EQ(host.route_input(false, true, true, false), InputRouteDecision::None);
    PGMP_ASSERT_EQ(host.route_input(false, true, false, false), InputRouteDecision::None);
    host.reset_input_router();

    WorldLinkConfig client_config = make_config(WorldRole::Client, 1);
    client_config.settings_revision = 4;
    client_config.profile_hash = 0xCAFEu;
    WorldLink client(client_config, world, avatar_bridge);
    PGMP_ASSERT(client.enter_idle_lobby());
    PGMP_ASSERT(client.fence().is_active());

    pgmp::v3::InviteOfferV3 incoming;
    incoming.invite_id = 9;
    incoming.settings_revision = 4;
    incoming.profile_hash = 0xCAFEu;
    incoming.timeout_ms = 10000;
    PGMP_ASSERT(client.receive_invite(incoming, 5000).ok);
    PGMP_ASSERT(client.invites().is_incoming());
    client.reset_input_router();
    PGMP_ASSERT_EQ(client.route_input(true, true, true, false), InputRouteDecision::InviteAccept);
    PGMP_ASSERT_EQ(client.route_input(true, true, true, false), InputRouteDecision::None);
    PGMP_ASSERT_EQ(client.route_input(true, true, false, false), InputRouteDecision::None);

    pgmp::v3::InviteResponseV3 accepted;
    PGMP_ASSERT(client.accept_invite(5500, accepted).ok);
    PGMP_ASSERT(accepted.accepted);
    PGMP_ASSERT_EQ(accepted.invite_id, 9u);
    PGMP_ASSERT_EQ(client.invites().state(), InviteState::Accepted);

    WorldLink client_timeout(client_config, world, avatar_bridge);
    PGMP_ASSERT(client_timeout.enter_idle_lobby());
    PGMP_ASSERT(client_timeout.receive_invite(incoming, 0).ok);
    client_timeout.tick(9999);
    PGMP_ASSERT_EQ(client_timeout.invites().state(), InviteState::IncomingPending);
    client_timeout.tick(10000);
    PGMP_ASSERT_EQ(client_timeout.invites().state(), InviteState::Cancelled);
    PGMP_ASSERT_EQ(client_timeout.invites().last_cancel_reason(), InviteCancelReason::Timeout);

    PGMP_ASSERT(client_timeout.enter_idle_lobby());
    PGMP_ASSERT(client_timeout.receive_invite(incoming, 0).ok);
    pgmp::v3::InviteResponseV3 rejected;
    PGMP_ASSERT(client_timeout.reject_invite(100, rejected,
                                             pgmp::v3::InviteRejectReasonV3::Declined).ok);
    PGMP_ASSERT(!rejected.accepted);
    PGMP_ASSERT_EQ(rejected.invite_id, 9u);
    PGMP_ASSERT_EQ(client_timeout.invites().state(), InviteState::Cancelled);
}

inline void check_world_lobby_gate_rejects_active_client() {
    FakeWorldBridge world;
    world.search_mode = true;
    FakeAvatarBridge avatar_bridge;
    WorldLink host(make_config(WorldRole::Host, 0), world, avatar_bridge);
    PGMP_ASSERT_EQ(host.can_accept_client(false), pgmp::v3::RejectReasonV3::None);
    PGMP_ASSERT_EQ(host.can_accept_client(true), pgmp::v3::RejectReasonV3::RoomFull);
    world.search_mode = false;
    PGMP_ASSERT_EQ(host.can_accept_client(false), pgmp::v3::RejectReasonV3::HostNotInLobby);
    world.search_mode = true;
    world.main_game = true;
    PGMP_ASSERT_EQ(host.can_accept_client(false), pgmp::v3::RejectReasonV3::HostNotInLobby);
}

} // namespace pgmp::pvp::test
