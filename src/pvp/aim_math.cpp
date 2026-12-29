#include "aim_math.hpp"

#include <cmath>

namespace pgmp::pvp {

namespace {

constexpr double kPi = 3.14159265358979323846;

double deg_to_rad(double degrees) {
    return degrees * (kPi / 180.0);
}

} // namespace

Vec3 forward_from_rotator(const Rotator& rot) {
    const double pitch = deg_to_rad(rot.pitch);
    const double yaw = deg_to_rad(rot.yaw);
    const double cos_pitch = std::cos(pitch);
    return Vec3{cos_pitch * std::cos(yaw), cos_pitch * std::sin(yaw), std::sin(pitch)};
}

AimTargetResult evaluate_aim_on_avatar(const Vec3& cam_loc,
                                       const Rotator& cam_rot,
                                       const AvatarBounds& avatar_bounds,
                                       double max_range_cm,
                                       double min_cos_angle,
                                       bool occluded) {
    AimTargetResult result;
    const Vec3 forward = forward_from_rotator(cam_rot);
    const double dx = avatar_bounds.center.x - cam_loc.x;
    const double dy = avatar_bounds.center.y - cam_loc.y;
    const double dz = avatar_bounds.center.z - cam_loc.z;
    const double distance_sq = dx * dx + dy * dy + dz * dz;
    result.distance_cm = std::sqrt(distance_sq);

    if (result.distance_cm <= 1e-9) {
        result.cos_angle = 1.0;
        result.hit = !occluded && max_range_cm >= 0.0 && result.cos_angle >= min_cos_angle;
        return result;
    }

    const double dot = dx * forward.x + dy * forward.y + dz * forward.z;
    result.cos_angle = dot / result.distance_cm;

    // Reject targets behind the camera plane before any cone/range decision.
    if (dot <= 0.0) {
        return result;
    }
    if (occluded) {
        return result;
    }
    if (result.distance_cm > max_range_cm) {
        return result;
    }
    if (result.cos_angle < min_cos_angle) {
        return result;
    }
    result.hit = true;
    return result;
}

InputRouteDecision decide_input_route(bool has_native_interact_focus,
                                      bool aim_hit_remote,
                                      bool has_pending_incoming_invite,
                                      bool in_idle_lobby,
                                      bool key_e_pressed,
                                      bool key_enter_pressed) {
    if (!in_idle_lobby) {
        return InputRouteDecision::None;
    }
    // Incoming invite owns E so the native interaction chain cannot double-fire.
    if (has_pending_incoming_invite && (key_e_pressed || key_enter_pressed)) {
        return InputRouteDecision::InviteAccept;
    }
    // A focused host-native interactable wins over a remote avatar behind it.
    if (has_native_interact_focus) {
        return InputRouteDecision::NativeInteract;
    }
    if (aim_hit_remote && key_e_pressed) {
        return InputRouteDecision::InviteSend;
    }
    return InputRouteDecision::None;
}

InputRouteDecision InputRouteRouter::route(bool has_native_interact_focus,
                                           bool aim_hit_remote,
                                           bool has_pending_incoming_invite,
                                           bool in_idle_lobby,
                                           bool key_e_down,
                                           bool key_enter_down) {
    const bool e_edge = key_e_down && !prev_e_down_;
    const bool enter_edge = key_enter_down && !prev_enter_down_;
    prev_e_down_ = key_e_down;
    prev_enter_down_ = key_enter_down;

    if (!e_edge && !enter_edge) {
        return InputRouteDecision::None;
    }
    return decide_input_route(has_native_interact_focus,
                              aim_hit_remote,
                              has_pending_incoming_invite,
                              in_idle_lobby,
                              e_edge,
                              enter_edge);
}

void InputRouteRouter::reset() {
    prev_e_down_ = false;
    prev_enter_down_ = false;
}

} // namespace pgmp::pvp
