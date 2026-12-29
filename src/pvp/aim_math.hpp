#pragma once

#include <cstdint>

namespace pgmp::pvp {

struct Vec3 {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

struct Rotator {
    double pitch = 0.0;
    double yaw = 0.0;
    double roll = 0.0;
};

struct AvatarBounds {
    Vec3 center{};
    double radius = 0.0;
    double half_height = 0.0;
};

constexpr double kDefaultAimRangeCm = 300.0;
// cos(18 degrees): the default interaction cone around camera forward.
constexpr double kDefaultMinCosAngle = 0.9510565162951535;

// UE convention: Pitch up, Yaw right/left, Roll unused for forward.
Vec3 forward_from_rotator(const Rotator& rot);

struct AimTargetResult {
    bool hit = false;
    double distance_cm = 0.0;
    double cos_angle = 0.0;
};

AimTargetResult evaluate_aim_on_avatar(const Vec3& cam_loc,
                                       const Rotator& cam_rot,
                                       const AvatarBounds& avatar_bounds,
                                       double max_range_cm = kDefaultAimRangeCm,
                                       double min_cos_angle = kDefaultMinCosAngle,
                                       bool occluded = false);

enum class InputRouteDecision : uint8_t {
    None = 0,
    NativeInteract,
    InviteSend,
    InviteAccept,
};

// Pure combinational routing for one input snapshot.
InputRouteDecision decide_input_route(bool has_native_interact_focus,
                                      bool aim_hit_remote,
                                      bool has_pending_incoming_invite,
                                      bool in_idle_lobby,
                                      bool key_e_pressed,
                                      bool key_enter_pressed);

// Edge-triggered wrapper: at most one dispatch per key-down edge.
class InputRouteRouter {
public:
    InputRouteDecision route(bool has_native_interact_focus,
                             bool aim_hit_remote,
                             bool has_pending_incoming_invite,
                             bool in_idle_lobby,
                             bool key_e_down,
                             bool key_enter_down);
    void reset();

private:
    bool prev_e_down_ = false;
    bool prev_enter_down_ = false;
};

} // namespace pgmp::pvp
