#pragma once

#include "../src/pvp/world_link.hpp"

#include <cstdint>
#include <string>

namespace pgmp::pvp::test {

class FakeWorldBridge final : public IWorldBridge {
public:
    std::string current_map_path() const override { return current_map; }
    bool is_in_search_mode() const override { return search_mode; }
    bool is_in_main_game() const override { return main_game; }

    bool request_open_level(const std::string& map_path) override {
        ++open_calls;
        last_open_map = map_path;
        if (fail_open) {
            return false;
        }
        if (complete_open_immediately) {
            current_map = map_path;
            search_mode = false;
        }
        return true;
    }

    bool start_guest_search_mode() override {
        ++start_search_calls;
        if (fail_start_search) {
            return false;
        }
        search_mode = true;
        return true;
    }

    bool start_duel_phase() override {
        ++start_duel_calls;
        return true;
    }

    std::string current_map = "Menu";
    bool search_mode = false;
    bool main_game = false;
    bool fail_open = false;
    bool fail_start_search = false;
    bool complete_open_immediately = true;
    uint64_t open_calls = 0;
    uint64_t start_search_calls = 0;
    uint64_t start_duel_calls = 0;
    std::string last_open_map;
};

inline pgmp::v3::PresenceSampleV3 make_presence_sample(uint8_t seat, float x, float y,
                                                       float z, float yaw,
                                                       uint64_t timestamp_ms,
                                                       uint32_t anim_state = 0) {
    pgmp::v3::PresenceSampleV3 sample;
    sample.seat = seat;
    sample.x = x;
    sample.y = y;
    sample.z = z;
    sample.yaw = yaw;
    sample.anim_state = anim_state;
    sample.timestamp_ms = timestamp_ms;
    return sample;
}

inline std::string lobby_map_path() {
    return "/Game/Bacchus/Maps/L_SearchMode";
}

inline WorldLinkConfig make_config(WorldRole role, uint8_t local_seat) {
    WorldLinkConfig config;
    config.role = role;
    config.local_seat = local_seat;
    config.settings_revision = 5;
    config.profile_hash = 0x12345678u;
    return config;
}

} // namespace pgmp::pvp::test
