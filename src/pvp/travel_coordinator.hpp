#pragma once

#include "../pgmpx/messages.hpp"

#include <cstdint>
#include <string>

namespace pgmp::pvp {

enum class TravelState : uint8_t {
    Idle = 0,
    TravelRequested,
    LoadingMap,
    AwaitingWorldReady,
    Ready,
    Failed,
};

class IWorldBridge {
public:
    virtual ~IWorldBridge() = default;
    virtual std::string current_map_path() const = 0;
    virtual bool is_in_search_mode() const = 0;
    virtual bool is_in_main_game() const = 0;
    virtual bool request_open_level(const std::string& map_path) = 0;
    virtual bool start_guest_search_mode() = 0;
    virtual bool start_duel_phase() = 0;
};

class TravelCoordinator {
public:
    static constexpr uint64_t kDefaultTimeoutMs = 30000;

    explicit TravelCoordinator(IWorldBridge& bridge);

    void set_timeout_ms(uint64_t timeout_ms);
    bool begin_travel(const std::string& map_path, uint64_t now_ms);
    bool tick(uint64_t now_ms);
    bool poll_ready(pgmp::v3::LobbyReadyV3& out);
    bool fail(const std::string& reason);
    void on_world_unloaded();
    void reset_after_failure();

    TravelState state() const { return state_; }
    uint32_t travel_generation() const { return travel_generation_; }
    const std::string& advertised_map_path() const { return advertised_map_path_; }
    const std::string& last_error() const { return last_error_; }
    uint64_t deadline_ms() const { return deadline_ms_; }
    uint64_t timeout_ms() const { return timeout_ms_; }
    bool is_current_generation(uint32_t generation) const {
        return generation == travel_generation_;
    }
    bool is_ready() const { return state_ == TravelState::Ready; }

private:
    bool fail_internal(const std::string& reason);
    bool enter_ready();

    IWorldBridge& bridge_;
    TravelState state_ = TravelState::Idle;
    uint32_t travel_generation_ = 0;
    uint64_t timeout_ms_ = kDefaultTimeoutMs;
    uint64_t deadline_ms_ = 0;
    bool search_start_attempted_ = false;
    bool ready_pending_ = false;
    std::string advertised_map_path_;
    std::string last_error_;
};

} // namespace pgmp::pvp
