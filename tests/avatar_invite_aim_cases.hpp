#pragma once

#include "../src/pvp/aim_math.hpp"
#include "../src/pvp/invite_controller.hpp"
#include "test_support.hpp"

#include <cmath>

namespace pgmp::pvp::test {

inline bool near_value(double actual, double expected, double eps = 1e-6) {
    return std::fabs(actual - expected) <= eps;
}

inline void check_aim_math() {
    const Vec3 forward = forward_from_rotator(Rotator{0.0, 0.0, 0.0});
    PGMP_ASSERT(near_value(forward.x, 1.0));
    PGMP_ASSERT(near_value(forward.y, 0.0));
    PGMP_ASSERT(near_value(forward.z, 0.0));

    const Vec3 right = forward_from_rotator(Rotator{0.0, 90.0, 0.0});
    PGMP_ASSERT(near_value(right.x, 0.0));
    PGMP_ASSERT(near_value(right.y, 1.0));

    const Vec3 up = forward_from_rotator(Rotator{90.0, 0.0, 0.0});
    PGMP_ASSERT(near_value(up.z, 1.0));

    const Vec3 tilted = forward_from_rotator(Rotator{30.0, 90.0, 45.0});
    PGMP_ASSERT(near_value(tilted.x, 0.0));
    PGMP_ASSERT(near_value(tilted.y, std::cos(30.0 * 3.14159265358979323846 / 180.0)));
    PGMP_ASSERT(near_value(tilted.z, 0.5));

    const AvatarBounds bounds{Vec3{150.0, 0.0, 0.0}, 40.0, 80.0};
    const AimTargetResult hit =
        evaluate_aim_on_avatar(Vec3{0.0, 0.0, 0.0}, Rotator{0.0, 0.0, 0.0}, bounds);
    PGMP_ASSERT(hit.hit);
    PGMP_ASSERT(near_value(hit.distance_cm, 150.0));
    PGMP_ASSERT(near_value(hit.cos_angle, 1.0));

    const AvatarBounds boundary{Vec3{300.0, 0.0, 0.0}, 40.0, 80.0};
    PGMP_ASSERT(evaluate_aim_on_avatar(Vec3{}, Rotator{}, boundary).hit);

    const AvatarBounds far_bounds{Vec3{301.0, 0.0, 0.0}, 40.0, 80.0};
    const AimTargetResult far =
        evaluate_aim_on_avatar(Vec3{}, Rotator{}, far_bounds);
    PGMP_ASSERT(!far.hit);
    PGMP_ASSERT(near_value(far.distance_cm, 301.0));

    const AvatarBounds behind_bounds{Vec3{-100.0, 0.0, 0.0}, 40.0, 80.0};
    const AimTargetResult behind =
        evaluate_aim_on_avatar(Vec3{}, Rotator{}, behind_bounds);
    PGMP_ASSERT(!behind.hit);
    PGMP_ASSERT(behind.cos_angle < 0.0);

    const AvatarBounds outside_cone{Vec3{100.0, 40.0, 0.0}, 30.0, 80.0};
    PGMP_ASSERT(!evaluate_aim_on_avatar(Vec3{}, Rotator{}, outside_cone).hit);

    const AvatarBounds inside_cone{Vec3{100.0, 20.0, 0.0}, 30.0, 80.0};
    PGMP_ASSERT(evaluate_aim_on_avatar(Vec3{}, Rotator{}, inside_cone).hit);

    const AvatarBounds occluded_bounds{Vec3{100.0, 0.0, 0.0}, 30.0, 80.0};
    PGMP_ASSERT(!evaluate_aim_on_avatar(Vec3{}, Rotator{}, occluded_bounds,
                                        300.0, kDefaultMinCosAngle, true).hit);

    const AvatarBounds diag{Vec3{100.0, 100.0, 0.0}, 30.0, 80.0};
    PGMP_ASSERT(evaluate_aim_on_avatar(Vec3{}, Rotator{}, diag, 300.0, 0.6).hit);
    PGMP_ASSERT(!evaluate_aim_on_avatar(Vec3{}, Rotator{}, diag, 300.0, 0.8).hit);

    const AvatarBounds aimed{Vec3{0.0, 150.0, 0.0}, 40.0, 80.0};
    PGMP_ASSERT(evaluate_aim_on_avatar(Vec3{}, Rotator{0.0, 90.0, 0.0}, aimed).hit);
}

inline void check_input_routing() {
    using D = InputRouteDecision;
    PGMP_ASSERT_EQ(decide_input_route(true, true, true, false, true, true), D::None);
    PGMP_ASSERT_EQ(decide_input_route(false, true, true, true, true, false), D::InviteAccept);
    PGMP_ASSERT_EQ(decide_input_route(true, true, true, true, false, true), D::InviteAccept);
    PGMP_ASSERT_EQ(decide_input_route(true, true, false, true, true, false), D::NativeInteract);
    PGMP_ASSERT_EQ(decide_input_route(false, true, false, true, true, false), D::InviteSend);
    PGMP_ASSERT_EQ(decide_input_route(false, false, false, true, true, false), D::None);
    PGMP_ASSERT_EQ(decide_input_route(false, true, false, true, false, true), D::None);

    InputRouteRouter router;
    PGMP_ASSERT_EQ(router.route(false, true, false, true, true, false), D::InviteSend);
    PGMP_ASSERT_EQ(router.route(false, true, false, true, true, false), D::None);
    PGMP_ASSERT_EQ(router.route(false, true, false, true, false, false), D::None);
    PGMP_ASSERT_EQ(router.route(false, true, false, true, true, false), D::InviteSend);
    PGMP_ASSERT_EQ(router.route(false, true, false, true, false, false), D::None);

    PGMP_ASSERT_EQ(router.route(true, true, true, true, true, false), D::InviteAccept);
    PGMP_ASSERT_EQ(router.route(true, true, true, true, true, false), D::None);
    PGMP_ASSERT_EQ(router.route(true, true, true, true, false, false), D::None);
    PGMP_ASSERT_EQ(router.route(true, true, true, true, false, true), D::InviteAccept);
    PGMP_ASSERT_EQ(router.route(true, true, true, true, false, true), D::None);
    PGMP_ASSERT_EQ(router.route(true, true, true, true, false, false), D::None);

    PGMP_ASSERT_EQ(router.route(false, true, false, false, true, false), D::None);
    PGMP_ASSERT_EQ(router.route(false, true, false, true, true, false), D::None);
    PGMP_ASSERT_EQ(router.route(false, true, false, true, false, false), D::None);
    PGMP_ASSERT_EQ(router.route(false, true, false, true, true, false), D::InviteSend);
}

} // namespace pgmp::pvp::test
