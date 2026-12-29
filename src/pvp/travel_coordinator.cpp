#include "travel_coordinator.hpp"

#include <cctype>

namespace pgmp::pvp {

namespace {

std::string normalized_map_name(const std::string& path) {
    size_t begin = 0;
    size_t end = path.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(path[begin]))) ++begin;
    while (end > begin && std::isspace(static_cast<unsigned char>(path[end - 1]))) --end;
    std::string name = path.substr(begin, end - begin);
    const size_t slash = name.find_last_of('/');
    if (slash != std::string::npos) {
        name = name.substr(slash + 1);
    }
    const size_t dot = name.find('.');
    if (dot != std::string::npos) {
        name = name.substr(0, dot);
    }
    for (char& c : name) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return name;
}

bool same_map_path(const std::string& current, const std::string& advertised) {
    if (current.empty() || advertised.empty()) return false;
    const std::string lhs = normalized_map_name(current);
    const std::string rhs = normalized_map_name(advertised);
    return !lhs.empty() && lhs == rhs;
}

} // namespace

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

    const bool already_on_target_map = same_map_path(bridge_.current_map_path(), map_path);
    if (already_on_target_map && !bridge_.is_in_main_game()) {
        return true;
    }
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
        if (!same_map_path(bridge_.current_map_path(), advertised_map_path_)) {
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
    if (!same_map_path(bridge_.current_map_path(), advertised_map_path_)) {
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
