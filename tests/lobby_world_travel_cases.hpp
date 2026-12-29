#pragma once

#include "../src/pvp/world_link.hpp"
#include "avatar_invite_fakes.hpp"
#include "lobby_world_fakes.hpp"
#include "test_support.hpp"

#include <string>

namespace pgmp::pvp::test {

inline void check_host_lobby_gate() {
    using R = pgmp::v3::RejectReasonV3;
    HostLobbyGate gate;
    PGMP_ASSERT_EQ(gate.can_accept_client(false, false, false, false), R::HostNotInLobby);
    PGMP_ASSERT_EQ(gate.can_accept_client(true, true, false, false), R::HostNotInLobby);
    PGMP_ASSERT_EQ(gate.can_accept_client(true, false, true, false), R::HostNotInLobby);
    PGMP_ASSERT_EQ(gate.can_accept_client(true, false, false, true), R::RoomFull);
    PGMP_ASSERT_EQ(gate.can_accept_client(false, false, false, true), R::RoomFull);
    PGMP_ASSERT_EQ(gate.can_accept_client(true, false, false, false), R::None);

    FakeWorldBridge world;
    FakeAvatarBridge avatar_bridge;
    WorldLink host(make_config(WorldRole::Host, 0), world, avatar_bridge);
    PGMP_ASSERT_EQ(host.can_accept_client(false), R::HostNotInLobby);
    world.search_mode = true;
    PGMP_ASSERT_EQ(host.can_accept_client(false), R::None);
    PGMP_ASSERT_EQ(host.can_accept_client(true), R::RoomFull);
    world.main_game = true;
    PGMP_ASSERT_EQ(host.can_accept_client(false), R::HostNotInLobby);
    world.main_game = false;
    PGMP_ASSERT(host.travel().begin_travel(lobby_map_path(), 0));
    PGMP_ASSERT_EQ(host.can_accept_client(false), R::HostNotInLobby);
}

inline void check_client_auto_travel_and_stale_presence() {
    FakeWorldBridge world;
    world.current_map = "/Game/Maps/Menu";
    world.complete_open_immediately = false;
    FakeAvatarBridge avatar_bridge;
    WorldLink client(make_config(WorldRole::Client, 1), world, avatar_bridge);
    const std::string map_path = lobby_map_path();

    PGMP_ASSERT(client.begin_client_travel(map_path, 1000));
    PGMP_ASSERT_EQ(client.travel_generation(), 1u);
    PGMP_ASSERT_EQ(client.travel().state(), TravelState::TravelRequested);
    PGMP_ASSERT_EQ(world.open_calls, 1u);
    PGMP_ASSERT(world.last_open_map == map_path);
    PGMP_ASSERT(client.fence().is_active());

    PGMP_ASSERT(!client.tick_travel(1100));
    PGMP_ASSERT_EQ(client.travel().state(), TravelState::LoadingMap);

    pgmp::v3::PresenceBatchV3 batch;
    batch.samples.push_back(make_presence_sample(0, 10.0f, 2.0f, 3.0f, 0.0f, 100));
    const AvatarSpec remote_spec = make_avatar_spec(0, 11, kHostTintRgba, "HostAmber");
    PGMP_ASSERT(!client.ingest_presence(batch, 0, remote_spec));
    PGMP_ASSERT_EQ(client.stale_presence_dropped(), 1u);
    PGMP_ASSERT_EQ(avatar_bridge.spawn_calls, 0u);
    PGMP_ASSERT(!client.ingest_presence(batch, 1, remote_spec));
    PGMP_ASSERT_EQ(client.stale_presence_dropped(), 1u);
    PGMP_ASSERT_EQ(avatar_bridge.spawn_calls, 0u);

    world.current_map = map_path;
    PGMP_ASSERT(!client.tick_travel(1200));
    PGMP_ASSERT_EQ(client.travel().state(), TravelState::AwaitingWorldReady);
    PGMP_ASSERT_EQ(world.start_search_calls, 1u);
    PGMP_ASSERT(world.search_mode);
    PGMP_ASSERT(client.tick_travel(1300));
    PGMP_ASSERT_EQ(client.travel().state(), TravelState::Ready);

    pgmp::v3::LobbyReadyV3 ready;
    PGMP_ASSERT(client.poll_lobby_ready(ready));
    PGMP_ASSERT(ready.map_path == map_path);
    PGMP_ASSERT_EQ(ready.travel_generation, 1u);
    PGMP_ASSERT(!client.poll_lobby_ready(ready));
    PGMP_ASSERT(client.in_idle_lobby());
    PGMP_ASSERT(client.fence().is_active());

    batch.samples[0] = make_presence_sample(0, 120.0f, 2.0f, 3.0f, 45.0f, 200, 2);
    PGMP_ASSERT(client.ingest_presence(batch, 1, remote_spec));
    PGMP_ASSERT_EQ(avatar_bridge.spawn_calls, 1u);
    PGMP_ASSERT_EQ(avatar_bridge.active_count(), 1u);

    batch.samples[0] = make_presence_sample(1, 150.0f, 2.0f, 3.0f, 0.0f, 250);
    PGMP_ASSERT(!client.ingest_presence(batch, 1, remote_spec));
    batch.samples[0] = make_presence_sample(0, 150.0f, 2.0f, 3.0f, 0.0f, 150);
    PGMP_ASSERT(!client.ingest_presence(batch, 1, remote_spec));
    batch.samples[0] = make_presence_sample(0, 200.0f, 2.0f, 3.0f, 0.0f, 300);
    PGMP_ASSERT(client.ingest_presence(batch, 1, remote_spec));
    PGMP_ASSERT_EQ(avatar_bridge.spawn_calls, 1u);
    PGMP_ASSERT_EQ(avatar_bridge.active_count(), 1u);
}

inline void check_travel_failures_report_cleanly() {
    FakeWorldBridge world;
    world.current_map = "/Game/Maps/Menu";
    world.fail_open = true;
    FakeAvatarBridge avatar_bridge;
    WorldLink client(make_config(WorldRole::Client, 1), world, avatar_bridge);
    const std::string map_path = lobby_map_path();
    pgmp::v3::LobbyReadyV3 ready;

    PGMP_ASSERT(!client.begin_client_travel(map_path, 0));
    PGMP_ASSERT_EQ(client.travel_generation(), 1u);
    PGMP_ASSERT_EQ(client.travel().state(), TravelState::Failed);
    PGMP_ASSERT(!client.travel().last_error().empty());
    PGMP_ASSERT(!client.poll_lobby_ready(ready));
    PGMP_ASSERT(!client.tick_travel(100));

    world.fail_open = false;
    world.complete_open_immediately = false;
    client.travel().reset_after_failure();
    client.travel().set_timeout_ms(500);
    PGMP_ASSERT(client.begin_client_travel(map_path, 1000));
    PGMP_ASSERT_EQ(client.travel_generation(), 2u);
    PGMP_ASSERT(!client.tick_travel(1499));
    PGMP_ASSERT_EQ(client.travel().state(), TravelState::LoadingMap);
    PGMP_ASSERT(!client.tick_travel(1500));
    PGMP_ASSERT_EQ(client.travel().state(), TravelState::Failed);
    PGMP_ASSERT(client.travel().last_error().find("timed out") != std::string::npos);

    world.current_map = map_path;
    world.fail_start_search = true;
    world.complete_open_immediately = true;
    client.travel().reset_after_failure();
    client.travel().set_timeout_ms(30000);
    PGMP_ASSERT(client.begin_client_travel(map_path, 2000));
    PGMP_ASSERT_EQ(client.travel_generation(), 3u);
    PGMP_ASSERT(!client.tick_travel(2100));
    PGMP_ASSERT_EQ(client.travel().state(), TravelState::Failed);
    PGMP_ASSERT(client.travel().last_error().find("start_guest_search_mode") !=
                std::string::npos);

    PGMP_ASSERT(!client.travel().fail("map load failed"));
    PGMP_ASSERT(client.travel().last_error() == "map load failed");
    PGMP_ASSERT(!client.poll_lobby_ready(ready));
}

inline void check_world_unload_coordination() {
    FakeWorldBridge world;
    world.search_mode = true;
    world.complete_open_immediately = true;
    FakeAvatarBridge avatar_bridge;
    WorldLink client(make_config(WorldRole::Client, 1), world, avatar_bridge);
    const std::string map_path = lobby_map_path();

    PGMP_ASSERT(client.enter_idle_lobby());
    pgmp::v3::InviteOfferV3 offer;
    offer.invite_id = 5;
    offer.settings_revision = 5;
    offer.profile_hash = 0x12345678u;
    offer.timeout_ms = 10000;
    PGMP_ASSERT(client.receive_invite(offer, 100).ok);
    PGMP_ASSERT_EQ(client.invites().state(), InviteState::IncomingPending);

    PGMP_ASSERT(client.begin_client_travel(map_path, 200));
    PGMP_ASSERT_EQ(client.travel_generation(), 1u);
    PGMP_ASSERT(!client.tick_travel(300));
    PGMP_ASSERT(client.tick_travel(400));
    pgmp::v3::LobbyReadyV3 ready;
    PGMP_ASSERT(client.poll_lobby_ready(ready));

    pgmp::v3::PresenceBatchV3 batch;
    batch.samples.push_back(make_presence_sample(0, 11.0f, 22.0f, 33.0f, 0.0f, 100));
    const AvatarSpec remote_spec = make_avatar_spec(0, 11, kHostTintRgba, "HostAmber");
    PGMP_ASSERT(client.ingest_presence(batch, 1, remote_spec));
    PGMP_ASSERT_EQ(avatar_bridge.active_count(), 1u);

    pgmp::v3::PresenceBatchV3 emitted;
    const pgmp::v3::PresenceSampleV3 local =
        make_presence_sample(1, 1.0f, 2.0f, 3.0f, 0.0f, 450);
    PGMP_ASSERT(client.emit_presence(500, local, emitted));
    PGMP_ASSERT(client.has_emitted_presence());

    const uint32_t generation_before = client.travel_generation();
    client.on_world_unloading();
    PGMP_ASSERT_EQ(client.travel_generation(), generation_before + 1u);
    PGMP_ASSERT_EQ(avatar_bridge.active_count(), 0u);
    PGMP_ASSERT_EQ(avatar_bridge.destroy_calls, 1u);
    PGMP_ASSERT(!client.remote_avatar().has_proxy());
    PGMP_ASSERT_EQ(client.invites().state(), InviteState::Cancelled);
    PGMP_ASSERT_EQ(client.invites().last_cancel_reason(), InviteCancelReason::Disconnected);
    PGMP_ASSERT(!client.in_idle_lobby());
    PGMP_ASSERT(!client.fence().is_active());
    PGMP_ASSERT(!client.has_emitted_presence());
    PGMP_ASSERT_EQ(client.travel().state(), TravelState::Idle);

    PGMP_ASSERT(!client.ingest_presence(batch, 1, remote_spec));
    PGMP_ASSERT_EQ(client.stale_presence_dropped(), 1u);
    PGMP_ASSERT_EQ(avatar_bridge.active_count(), 0u);
}

} // namespace pgmp::pvp::test
