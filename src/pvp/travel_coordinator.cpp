#include "travel_coordinator.hpp"

namespace pgmp::pvp {

TravelCoordinator::TravelCoordinator(IWorldBridge& bridge) : bridge_(bridge) {}

void TravelCoordinator::set_timeout_ms(uint64_t timeout_ms) {
    timeout_ms_ = timeout_ms;
}

bool TravelCoordinator::begin_travel(const std::string& map_path, uint64_t now_ms) {
    if (state_ == TravelState::TravelRequested || state_ == TravelState::LoadingMap ||
        state_ == TravelState::AwaitingWorldReady) {
        return false;
    }
    if (map_path.empty()) {
        return fail_internal("empty lobby map path");
    }

    ++travel_generation_;
    state_ = TravelState::TravelRequested;
    advertised_map_path_ = map_path;
    deadline_ms_ = now_ms + timeout_ms_;
    search_start_attempted_ = false;
    ready_pending_ = false;
    last_error_.clear();

    if (!bridge_.request_open_level(map_path)) {
        return fail_internal("request_open_level failed for " + map_path);
    }
    return true;
}

bool TravelCoordinator::tick(uint64_t now_ms) {
    const bool pending = state_ == TravelState::TravelRequested ||
                         state_ == TravelState::LoadingMap ||
                         state_ == TravelState::AwaitingWorldReady;
    if (!pending) {
        return false;
    }

    if (now_ms >= deadline_ms_) {
        fail_internal("travel timed out waiting for " + advertised_map_path_);
        return false;
    }

    if (state_ == TravelState::TravelRequested || state_ == TravelState::LoadingMap) {
        if (bridge_.current_map_path() != advertised_map_path_) {
            state_ = TravelState::LoadingMap;
            return false;
        }
        if (bridge_.is_in_main_game()) {
            fail_internal("entered main game while loading lobby map");
            return false;
        }
        if (bridge_.is_in_search_mode()) {
            return enter_ready();
        }
        if (!search_start_attempted_) {
            search_start_attempted_ = true;
            if (!bridge_.start_guest_search_mode()) {
                fail_internal("start_guest_search_mode failed for " + advertised_map_path_);
                return false;
            }
        }
        state_ = TravelState::AwaitingWorldReady;
        return false;
    }

    // AwaitingWorldReady
    if (bridge_.is_in_main_game()) {
        fail_internal("entered main game instead of guest search mode");
        return false;
    }
    if (bridge_.current_map_path() != advertised_map_path_) {
        fail_internal("map changed after load: " + bridge_.current_map_path());
        return false;
    }
    if (bridge_.is_in_search_mode()) {
        return enter_ready();
    }
    return false;
}

bool TravelCoordinator::enter_ready() {
    state_ = TravelState::Ready;
    ready_pending_ = true;
    return true;
}

bool TravelCoordinator::poll_ready(pgmp::v3::LobbyReadyV3& out) {
    if (!ready_pending_ || state_ != TravelState::Ready) {
        return false;
    }
    ready_pending_ = false;
    out.map_path = advertised_map_path_;
    out.travel_generation = travel_generation_;
    return true;
}

bool TravelCoordinator::fail(const std::string& reason) {
    return fail_internal(reason);
}

bool TravelCoordinator::fail_internal(const std::string& reason) {
    state_ = TravelState::Failed;
    last_error_ = reason;
    ready_pending_ = false;
    return false;
}

void TravelCoordinator::on_world_unloaded() {
    ++travel_generation_;
    state_ = TravelState::Idle;
    advertised_map_path_.clear();
    deadline_ms_ = 0;
    search_start_attempted_ = false;
    ready_pending_ = false;
    last_error_.clear();
}

void TravelCoordinator::reset_after_failure() {
    if (state_ != TravelState::Failed) {
        return;
    }
    state_ = TravelState::Idle;
    advertised_map_path_.clear();
    deadline_ms_ = 0;
    search_start_attempted_ = false;
    ready_pending_ = false;
    last_error_.clear();
}

} // namespace pgmp::pvp
