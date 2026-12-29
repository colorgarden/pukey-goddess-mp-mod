#pragma once

#include "../src/pvp/world_link.hpp"
#include "avatar_invite_fakes.hpp"
#include "lobby_world_fakes.hpp"
#include "test_support.hpp"

namespace pgmp::pvp::test {

inline void check_guest_lobby_fence_blocks_native_actions() {
    GuestLobbyFence fence;
    PGMP_ASSERT(!fence.is_active());
    PGMP_ASSERT(fence.allow(GuestAction::OpenDoor));
    PGMP_ASSERT_EQ(fence.blocked_count(), 0u);

    fence.set_active(true);
    PGMP_ASSERT(fence.is_active());
    const GuestAction blocked_actions[] = {
        GuestAction::InteractObject,   GuestAction::CollectSoul,
        GuestAction::InteractRabbit,   GuestAction::OpenDoor,
        GuestAction::PickupKeyItem,    GuestAction::NativeStartMainGame,
        GuestAction::ProgressionWrite, GuestAction::SaveWrite,
    };
    for (GuestAction action : blocked_actions) {
        PGMP_ASSERT(!fence.allow(action));
    }
    PGMP_ASSERT_EQ(fence.blocked_count(), 8u);
    PGMP_ASSERT_EQ(fence.blocked_log().size(), 8u);
    for (GuestAction action : blocked_actions) {
        PGMP_ASSERT_EQ(fence.blocked_count(action), 1u);
    }
    const GuestAction allowed_actions[] = {
        GuestAction::Move,
        GuestAction::Camera,
        GuestAction::RenderRemoteAvatar,
        GuestAction::InviteRoute,
    };
    for (GuestAction action : allowed_actions) {
        PGMP_ASSERT(fence.allow(action));
    }
    PGMP_ASSERT_EQ(fence.blocked_count(), 8u);
    PGMP_ASSERT_EQ(fence.blocked_log().front(), GuestAction::InteractObject);
    PGMP_ASSERT_EQ(fence.blocked_log().back(), GuestAction::SaveWrite);

    PGMP_ASSERT(!fence.allow(GuestAction::OpenDoor));
    PGMP_ASSERT_EQ(fence.blocked_count(), 9u);
    PGMP_ASSERT_EQ(fence.blocked_count(GuestAction::OpenDoor), 2u);
    fence.reset();
    PGMP_ASSERT_EQ(fence.blocked_count(), 0u);
    PGMP_ASSERT(fence.blocked_log().empty());
    PGMP_ASSERT(fence.is_active());
    PGMP_ASSERT(!fence.allow(GuestAction::CollectSoul));
    fence.set_active(false);
    PGMP_ASSERT(fence.allow(GuestAction::NativeStartMainGame));

    FakeWorldBridge world;
    FakeAvatarBridge avatar_bridge;
    WorldLink client(make_config(WorldRole::Client, 1), world, avatar_bridge);
    PGMP_ASSERT(!client.fence().is_active());
    client.set_client_guest_lobby(true);
    PGMP_ASSERT(client.fence().is_active());
    for (GuestAction action : blocked_actions) {
        PGMP_ASSERT(!client.allow_guest_action(action));
    }
    for (GuestAction action : allowed_actions) {
        PGMP_ASSERT(client.allow_guest_action(action));
    }
    PGMP_ASSERT_EQ(client.fence().blocked_count(), 8u);
    client.set_client_guest_lobby(false);
    PGMP_ASSERT(!client.fence().is_active());
    PGMP_ASSERT(client.allow_guest_action(GuestAction::OpenDoor));

    WorldLink host(make_config(WorldRole::Host, 0), world, avatar_bridge);
    host.set_client_guest_lobby(true);
    PGMP_ASSERT(!host.fence().is_active());
    PGMP_ASSERT(host.allow_guest_action(GuestAction::OpenDoor));
}

inline void check_presence_20hz_throttling() {
    FakeWorldBridge world;
    FakeAvatarBridge avatar_bridge;
    WorldLinkConfig config = make_config(WorldRole::Host, 0);
    config.presence_interval_ms = 50;
    WorldLink host(config, world, avatar_bridge);
    pgmp::v3::PresenceSampleV3 local = make_presence_sample(0, 1.0f, 2.0f, 3.0f, 4.0f, 1000, 7);
    pgmp::v3::PresenceBatchV3 out;

    PGMP_ASSERT(host.emit_presence(1000, local, out));
    PGMP_ASSERT_EQ(out.samples.size(), 1u);
    PGMP_ASSERT_EQ(out.samples[0].seat, 0);
    PGMP_ASSERT_EQ(out.samples[0].x, 1.0f);
    PGMP_ASSERT_EQ(out.samples[0].y, 2.0f);
    PGMP_ASSERT_EQ(out.samples[0].z, 3.0f);
    PGMP_ASSERT_EQ(out.samples[0].yaw, 4.0f);
    PGMP_ASSERT_EQ(out.samples[0].anim_state, 7u);
    PGMP_ASSERT_EQ(out.samples[0].timestamp_ms, 1000u);
    PGMP_ASSERT(host.has_emitted_presence());
    PGMP_ASSERT_EQ(host.last_presence_emit_ms(), 1000u);

    PGMP_ASSERT(!host.emit_presence(1024, local, out));
    PGMP_ASSERT(!host.emit_presence(1049, local, out));
    PGMP_ASSERT_EQ(out.samples[0].timestamp_ms, 1000u);
    local.timestamp_ms = 1050;
    PGMP_ASSERT(host.emit_presence(1050, local, out));
    PGMP_ASSERT_EQ(out.samples[0].timestamp_ms, 1050u);
    PGMP_ASSERT_EQ(host.last_presence_emit_ms(), 1050u);
    PGMP_ASSERT(!host.emit_presence(1075, local, out));
    PGMP_ASSERT(!host.emit_presence(1099, local, out));
    PGMP_ASSERT(host.emit_presence(1100, local, out));
    PGMP_ASSERT(!host.emit_presence(999, local, out));
    PGMP_ASSERT_EQ(host.last_presence_emit_ms(), 1100u);

    WorldLink host2(config, world, avatar_bridge);
    uint64_t emitted = 0;
    for (uint64_t t = 0; t <= 1000; t += 10) {
        if (host2.emit_presence(t, local, out)) {
            ++emitted;
        }
    }
    PGMP_ASSERT_EQ(emitted, 21u);
    PGMP_ASSERT(host2.emit_presence(1000 + 50, local, out));
}

} // namespace pgmp::pvp::test
