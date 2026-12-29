#pragma once

#include "../src/pvp/remote_avatar.hpp"
#include "avatar_invite_fakes.hpp"
#include "test_support.hpp"

#include <cmath>
#include <string>

namespace pgmp::pvp::test {

inline bool near_avatar(double actual, double expected, double eps = 1e-3) {
    return std::fabs(actual - expected) <= eps;
}

inline void check_avatar_specs_and_single_proxy() {
    PGMP_ASSERT_EQ(kHostTintRgba, 0xFFB84DFFU);
    PGMP_ASSERT_EQ(kClientTintRgba, 0x4DD8FFFFU);
    PGMP_ASSERT(kHostTintRgba != kClientTintRgba);
    PGMP_ASSERT(std::string(kFamStandbyFrontFlipbook) ==
                "/Game/Bacchus/Art/Character/Fam/Animation/PF_FAM_STANDBY_A_TYPEA_FRONT");

    FakeAvatarBridge host_bridge;
    RemoteAvatarController host(host_bridge);
    const AvatarSpec host_spec = make_avatar_spec(0, 11, kHostTintRgba, "HostAmber");
    const AvatarTransform sample = make_avatar_transform(10, 20, 30, 45, 0);
    PGMP_ASSERT(host.apply_sample(host_spec, sample));
    PGMP_ASSERT_EQ(host_bridge.spawn_calls, 1u);
    PGMP_ASSERT_EQ(host_bridge.active_count(), 1u);
    PGMP_ASSERT_EQ(host.proxy_handle(), 100u);
    PGMP_ASSERT(host_bridge.is_active(100));
    const AvatarSpec& stored = host_bridge.active_specs.at(100);
    PGMP_ASSERT_EQ(stored.seat, 0);
    PGMP_ASSERT_EQ(stored.tint_rgba, 0xFFB84DFFU);
    PGMP_ASSERT(std::string(stored.flipbook_asset_path) == kFamStandbyFrontFlipbook);
    PGMP_ASSERT(std::string(stored.display_name) == "HostAmber");
    PGMP_ASSERT(near_avatar(host_bridge.spawn_transforms.at(100).x, 10.0));

    PGMP_ASSERT(host.apply_sample(host_spec, make_avatar_transform(50, 20, 30, 45, 100)));
    PGMP_ASSERT_EQ(host_bridge.spawn_calls, 1u);
    PGMP_ASSERT_EQ(host_bridge.active_count(), 1u);
    PGMP_ASSERT_EQ(host.proxy_handle(), 100u);

    FakeAvatarBridge client_bridge;
    RemoteAvatarController client(client_bridge);
    const AvatarSpec client_spec = make_avatar_spec(1, 22, kClientTintRgba, "ClientCyan");
    PGMP_ASSERT(client.apply_sample(client_spec, sample));
    PGMP_ASSERT_EQ(client_bridge.spawn_calls, 1u);
    PGMP_ASSERT_EQ(client_bridge.active_count(), 1u);
    const AvatarSpec& client_stored = client_bridge.active_specs.at(client.proxy_handle());
    PGMP_ASSERT_EQ(client_stored.tint_rgba, 0x4DD8FFFFU);
    PGMP_ASSERT(std::string(client_stored.display_name) == "ClientCyan");
    PGMP_ASSERT(std::string(client_stored.display_name) != stored.display_name);
    PGMP_ASSERT(client_stored.tint_rgba != stored.tint_rgba);

    FakeAvatarBridge failing_bridge;
    failing_bridge.fail_spawn = true;
    RemoteAvatarController failing(failing_bridge);
    PGMP_ASSERT(!failing.apply_sample(host_spec, sample));
    PGMP_ASSERT(!failing.has_proxy());
    PGMP_ASSERT_EQ(failing.proxy_handle(), 0u);
    PGMP_ASSERT_EQ(failing_bridge.spawn_calls, 1u);
    PGMP_ASSERT_EQ(failing_bridge.active_count(), 0u);
    failing_bridge.fail_spawn = false;
    PGMP_ASSERT(failing.apply_sample(host_spec, sample));
    PGMP_ASSERT_EQ(failing_bridge.spawn_calls, 2u);
    PGMP_ASSERT_EQ(failing_bridge.active_count(), 1u);
}

inline void check_avatar_interpolation_and_billboard() {
    FakeAvatarBridge bridge;
    RemoteAvatarConfig config;
    config.position_speed_cm_per_s = 900.0;
    config.yaw_speed_deg_per_s = 90.0;
    config.snap_distance_cm = 2000.0;
    RemoteAvatarController controller(bridge, config);
    controller.set_flipbook_for_anim(3, 777);
    const AvatarSpec spec = make_avatar_spec(1, 11, kClientTintRgba, "ClientCyan");

    PGMP_ASSERT(controller.apply_sample(spec, make_avatar_transform(0, 0, 0, 0, 1000, 0)));
    PGMP_ASSERT_EQ(bridge.update_calls, 0u);
    PGMP_ASSERT(controller.apply_sample(spec, make_avatar_transform(900, 0, 0, 90, 2000, 3)));
    PGMP_ASSERT_EQ(bridge.update_calls, 0u);
    PGMP_ASSERT(controller.tick(1500));
    PGMP_ASSERT_EQ(bridge.update_calls, 1u);
    const RecordedUpdate& first = bridge.updates.back();
    PGMP_ASSERT(near_avatar(first.transform.x, 450.0));
    PGMP_ASSERT(near_avatar(first.transform.yaw, 45.0));
    PGMP_ASSERT_EQ(first.flipbook_id, 777u);
    PGMP_ASSERT_EQ(first.transform.anim_state, 3u);
    PGMP_ASSERT_EQ(first.transform.timestamp_ms, 1500u);
    PGMP_ASSERT(controller.tick(2000));
    const RecordedUpdate& second = bridge.updates.back();
    PGMP_ASSERT(near_avatar(second.transform.x, 900.0));
    PGMP_ASSERT(near_avatar(second.transform.yaw, 90.0));
    PGMP_ASSERT_EQ(bridge.update_calls, 2u);

    // Shortest-arc yaw: 90 -> -10 (350) travels -100 deg, not +260 deg.
    PGMP_ASSERT(controller.apply_sample(spec, make_avatar_transform(900, 0, 0, 350, 3000, 3)));
    PGMP_ASSERT(controller.tick(3000));
    PGMP_ASSERT(near_avatar(bridge.updates.back().transform.yaw, 0.0));
    PGMP_ASSERT(controller.tick(4000));
    PGMP_ASSERT(near_avatar(bridge.updates.back().transform.yaw, -10.0));

    const uint64_t before_snap = bridge.update_calls;
    PGMP_ASSERT(controller.apply_sample(spec, make_avatar_transform(10000, 0, 0, -10, 5000, 3)));
    PGMP_ASSERT_EQ(bridge.update_calls, before_snap + 1);
    PGMP_ASSERT(near_avatar(bridge.updates.back().transform.x, 10000.0));
    PGMP_ASSERT(!controller.tick(1000));

    FakeAvatarBridge billboard_bridge;
    RemoteAvatarController billboard(billboard_bridge);
    billboard.set_local_camera(Vec3{0.0, 500.0, 0.0});
    PGMP_ASSERT(billboard.apply_sample(spec, make_avatar_transform(0, 0, 0, 0, 0)));
    PGMP_ASSERT(near_avatar(billboard.current_transform().yaw, 90.0));
    billboard.set_local_camera(Vec3{100.0, 0.0, 0.0});
    PGMP_ASSERT(billboard.tick(100));
    PGMP_ASSERT(near_avatar(billboard_bridge.updates.back().transform.yaw, 36.0));
    PGMP_ASSERT(billboard.tick(1000));
    PGMP_ASSERT(near_avatar(billboard.current_transform().yaw, 0.0));

    PGMP_ASSERT(near_avatar(
        RemoteAvatarController::billboard_yaw_deg(make_avatar_transform(0, 0, 0, 0, 0),
                                                 Vec3{0, 500, 0}),
        90.0));
    PGMP_ASSERT(near_avatar(
        std::fabs(RemoteAvatarController::billboard_yaw_deg(
            make_avatar_transform(0, 0, 0, 0, 0), Vec3{-500, 0, 0})),
        180.0));
    PGMP_ASSERT(near_avatar(
        RemoteAvatarController::billboard_yaw_deg(make_avatar_transform(0, 0, 0, 33, 0),
                                                 Vec3{0, -500, 0}),
        -90.0));
    PGMP_ASSERT(near_avatar(
        RemoteAvatarController::billboard_yaw_deg(make_avatar_transform(0, 0, 0, 33, 0),
                                                 Vec3{0, 0, 10}),
        33.0));
}

inline void check_avatar_map_unload_teardown() {
    FakeAvatarBridge bridge;
    RemoteAvatarController controller(bridge);
    const AvatarSpec spec = make_avatar_spec(1, 11, kClientTintRgba, "ClientCyan");
    PGMP_ASSERT(controller.apply_sample(spec, make_avatar_transform(0, 0, 0, 0, 0)));
    PGMP_ASSERT_EQ(controller.spawn_count(), 1u);
    PGMP_ASSERT_EQ(bridge.active_count(), 1u);
    const uint64_t first_handle = controller.proxy_handle();
    PGMP_ASSERT_EQ(first_handle, 100u);
    PGMP_ASSERT(controller.apply_sample(spec, make_avatar_transform(50, 0, 0, 0, 100)));
    PGMP_ASSERT_EQ(bridge.spawn_calls, 1u);
    PGMP_ASSERT_EQ(bridge.active_count(), 1u);

    controller.on_map_unload();
    PGMP_ASSERT_EQ(controller.destroy_count(), 1u);
    PGMP_ASSERT_EQ(bridge.destroy_calls, 1u);
    PGMP_ASSERT_EQ(bridge.destroyed_handles.size(), 1u);
    PGMP_ASSERT_EQ(bridge.destroyed_handles[0], first_handle);
    PGMP_ASSERT_EQ(bridge.active_count(), 0u);
    PGMP_ASSERT(!controller.has_proxy());
    PGMP_ASSERT_EQ(controller.proxy_handle(), 0u);
    PGMP_ASSERT(controller.spec().display_name.empty());
    PGMP_ASSERT(!controller.tick(500));
    PGMP_ASSERT_EQ(bridge.update_calls, 0u);
    controller.on_map_unload();
    PGMP_ASSERT_EQ(bridge.destroy_calls, 1u);

    PGMP_ASSERT(controller.apply_sample(spec, make_avatar_transform(10, 0, 0, 0, 2000)));
    PGMP_ASSERT_EQ(bridge.spawn_calls, 2u);
    PGMP_ASSERT_EQ(bridge.active_count(), 1u);
    const uint64_t second_handle = controller.proxy_handle();
    PGMP_ASSERT(second_handle != first_handle);
    PGMP_ASSERT(bridge.is_active(second_handle));
    PGMP_ASSERT(controller.tick(2100));
    PGMP_ASSERT_EQ(bridge.update_calls, 1u);

    controller.on_peer_disconnect();
    PGMP_ASSERT_EQ(bridge.destroy_calls, 2u);
    PGMP_ASSERT_EQ(bridge.active_count(), 0u);
    PGMP_ASSERT(!controller.has_proxy());
    PGMP_ASSERT_EQ(controller.proxy_handle(), 0u);
    PGMP_ASSERT_EQ(bridge.destroyed_handles[1], second_handle);

    PGMP_ASSERT(controller.apply_sample(spec, make_avatar_transform(20, 0, 0, 0, 3000)));
    PGMP_ASSERT_EQ(bridge.spawn_calls, 3u);
    PGMP_ASSERT_EQ(bridge.active_count(), 1u);
    PGMP_ASSERT(bridge.is_active(controller.proxy_handle()));
    PGMP_ASSERT_EQ(controller.spawn_count(), 3u);
}

} // namespace pgmp::pvp::test
