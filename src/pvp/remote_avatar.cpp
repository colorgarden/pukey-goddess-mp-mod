#include "remote_avatar.hpp"

#include <cmath>

namespace pgmp::pvp {

namespace {

constexpr double kPi = 3.14159265358979323846;

double normalize_yaw(double yaw) {
    double result = std::fmod(yaw + 180.0, 360.0);
    if (result < 0.0) {
        result += 360.0;
    }
    return result - 180.0;
}

double shortest_yaw_delta(double from, double to) {
    return normalize_yaw(to - from);
}

double distance_between(const AvatarTransform& a, const AvatarTransform& b) {
    const double dx = static_cast<double>(b.x) - static_cast<double>(a.x);
    const double dy = static_cast<double>(b.y) - static_cast<double>(a.y);
    const double dz = static_cast<double>(b.z) - static_cast<double>(a.z);
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

} // namespace

RemoteAvatarController::RemoteAvatarController(IAvatarBridge& bridge,
                                               RemoteAvatarConfig config)
    : bridge_(bridge), config_(config) {}

float RemoteAvatarController::billboard_yaw_deg(const AvatarTransform& from,
                                                const Vec3& camera) {
    const double dx = camera.x - static_cast<double>(from.x);
    const double dy = camera.y - static_cast<double>(from.y);
    if (std::fabs(dx) <= 1e-9 && std::fabs(dy) <= 1e-9) {
        return from.yaw;
    }
    return static_cast<float>(normalize_yaw(std::atan2(dy, dx) * (180.0 / kPi)));
}

uint32_t RemoteAvatarController::flipbook_for_anim(uint32_t anim_state) const {
    const auto it = flipbook_by_anim_.find(anim_state);
    if (it != flipbook_by_anim_.end()) {
        return it->second;
    }
    return spec_.flipbook_id;
}

void RemoteAvatarController::refresh_target_yaw() {
    if (has_camera_) {
        target_.yaw = billboard_yaw_deg(target_, camera_loc_);
    }
    target_.yaw = static_cast<float>(normalize_yaw(target_.yaw));
}

void RemoteAvatarController::set_local_camera(const Vec3& camera_location) {
    has_camera_ = true;
    camera_loc_ = camera_location;
    if (has_proxy_) {
        refresh_target_yaw();
    }
}

void RemoteAvatarController::clear_local_camera() {
    has_camera_ = false;
    camera_loc_ = Vec3{};
}

void RemoteAvatarController::set_flipbook_for_anim(uint32_t anim_state,
                                                   uint32_t flipbook_id) {
    flipbook_by_anim_[anim_state] = flipbook_id;
}

bool RemoteAvatarController::apply_sample(const AvatarSpec& spec,
                                          const AvatarTransform& sample) {
    if (!has_proxy_) {
        uint64_t new_handle = 0;
        if (!bridge_.spawn_unregistered_proxy(spec, sample, new_handle)) {
            return false;
        }
        has_proxy_ = true;
        handle_ = new_handle;
        spec_ = spec;
        current_ = sample;
        target_ = sample;
        target_.yaw = static_cast<float>(normalize_yaw(target_.yaw));
        refresh_target_yaw();
        if (has_camera_) {
            current_.yaw = target_.yaw;
        }
        current_.yaw = static_cast<float>(normalize_yaw(current_.yaw));
        current_flipbook_id_ = flipbook_for_anim(current_.anim_state);
        last_tick_ms_ = sample.timestamp_ms;
        has_tick_ = true;
        ++spawn_count_;
        return true;
    }

    target_ = sample;
    target_.yaw = static_cast<float>(normalize_yaw(target_.yaw));
    refresh_target_yaw();

    const double snap = config_.snap_distance_cm;
    if (snap > 0.0 && distance_between(current_, target_) > snap) {
        current_ = target_;
        current_.timestamp_ms = sample.timestamp_ms;
        current_flipbook_id_ = flipbook_for_anim(current_.anim_state);
        push_update();
    }
    return true;
}

bool RemoteAvatarController::tick(uint64_t now_ms) {
    if (!has_proxy_) {
        return false;
    }
    if (!has_tick_) {
        last_tick_ms_ = now_ms;
        has_tick_ = true;
        return false;
    }
    if (now_ms <= last_tick_ms_) {
        return false;
    }

    const double dt_seconds = static_cast<double>(now_ms - last_tick_ms_) / 1000.0;
    last_tick_ms_ = now_ms;

    const double dx = static_cast<double>(target_.x) - static_cast<double>(current_.x);
    const double dy = static_cast<double>(target_.y) - static_cast<double>(current_.y);
    const double dz = static_cast<double>(target_.z) - static_cast<double>(current_.z);
    const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    const double max_step = config_.position_speed_cm_per_s * dt_seconds;
    if (dist <= 1e-9) {
        current_.x = target_.x;
        current_.y = target_.y;
        current_.z = target_.z;
    } else if (config_.position_speed_cm_per_s <= 0.0 || dist <= max_step) {
        current_.x = target_.x;
        current_.y = target_.y;
        current_.z = target_.z;
    } else {
        const double ratio = max_step / dist;
        current_.x = static_cast<float>(static_cast<double>(current_.x) + dx * ratio);
        current_.y = static_cast<float>(static_cast<double>(current_.y) + dy * ratio);
        current_.z = static_cast<float>(static_cast<double>(current_.z) + dz * ratio);
    }

    const double yaw_delta = shortest_yaw_delta(current_.yaw, target_.yaw);
    const double max_yaw_step = config_.yaw_speed_deg_per_s * dt_seconds;
    if (config_.yaw_speed_deg_per_s <= 0.0 || std::fabs(yaw_delta) <= max_yaw_step) {
        current_.yaw = target_.yaw;
    } else {
        current_.yaw = static_cast<float>(
            normalize_yaw(static_cast<double>(current_.yaw) +
                          (yaw_delta > 0.0 ? max_yaw_step : -max_yaw_step)));
    }

    current_.anim_state = target_.anim_state;
    current_.timestamp_ms = now_ms;
    current_flipbook_id_ = flipbook_for_anim(target_.anim_state);
    return push_update();
}

bool RemoteAvatarController::push_update() {
    return bridge_.update_proxy(handle_, current_, current_flipbook_id_);
}

void RemoteAvatarController::teardown() {
    if (has_proxy_) {
        bridge_.destroy_proxy(handle_);
        ++destroy_count_;
    }
    has_proxy_ = false;
    handle_ = 0;
    current_flipbook_id_ = 0;
    spec_ = AvatarSpec{};
    current_ = AvatarTransform{};
    target_ = AvatarTransform{};
    last_tick_ms_ = 0;
    has_tick_ = false;
    has_camera_ = false;
    camera_loc_ = Vec3{};
}

void RemoteAvatarController::on_map_unload() {
    teardown();
}

void RemoteAvatarController::on_peer_disconnect() {
    teardown();
}

} // namespace pgmp::pvp
