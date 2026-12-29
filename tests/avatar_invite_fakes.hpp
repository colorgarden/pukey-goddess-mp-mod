#pragma once

#include "../src/pvp/remote_avatar.hpp"

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace pgmp::pvp::test {

struct RecordedUpdate {
    uint64_t handle = 0;
    AvatarTransform transform;
    uint32_t flipbook_id = 0;
};

class FakeAvatarBridge final : public IAvatarBridge {
public:
    bool spawn_unregistered_proxy(const AvatarSpec& spec,
                                  const AvatarTransform& transform,
                                  uint64_t& out_handle) override {
        ++spawn_calls;
        last_spawn_spec = spec;
        if (fail_spawn) {
            return false;
        }
        out_handle = next_handle++;
        active_specs[out_handle] = spec;
        spawn_transforms[out_handle] = transform;
        return true;
    }

    bool update_proxy(uint64_t handle,
                      const AvatarTransform& transform,
                      uint32_t flipbook_id) override {
        ++update_calls;
        if (fail_update || active_specs.count(handle) == 0) {
            return false;
        }
        updates.push_back(RecordedUpdate{handle, transform, flipbook_id});
        return true;
    }

    void destroy_proxy(uint64_t handle) override {
        ++destroy_calls;
        destroyed_handles.push_back(handle);
        active_specs.erase(handle);
    }

    size_t active_count() const { return active_specs.size(); }
    bool is_active(uint64_t handle) const { return active_specs.count(handle) != 0; }

    uint64_t next_handle = 100;
    uint64_t spawn_calls = 0;
    uint64_t update_calls = 0;
    uint64_t destroy_calls = 0;
    bool fail_spawn = false;
    bool fail_update = false;
    std::unordered_map<uint64_t, AvatarSpec> active_specs;
    std::unordered_map<uint64_t, AvatarTransform> spawn_transforms;
    std::vector<RecordedUpdate> updates;
    std::vector<uint64_t> destroyed_handles;
    AvatarSpec last_spawn_spec;
};

inline AvatarTransform make_avatar_transform(float x, float y, float z, float yaw,
                                             uint64_t timestamp_ms,
                                             uint32_t anim_state = 0) {
    AvatarTransform transform;
    transform.x = x;
    transform.y = y;
    transform.z = z;
    transform.yaw = yaw;
    transform.timestamp_ms = timestamp_ms;
    transform.anim_state = anim_state;
    return transform;
}

inline AvatarSpec make_avatar_spec(uint8_t seat, uint32_t flipbook_id,
                                   uint32_t tint_rgba, const char* name) {
    AvatarSpec spec;
    spec.seat = seat;
    spec.flipbook_id = flipbook_id;
    spec.flipbook_asset_path = kFamStandbyFrontFlipbook;
    spec.tint_rgba = tint_rgba;
    spec.display_name = name;
    return spec;
}

} // namespace pgmp::pvp::test
