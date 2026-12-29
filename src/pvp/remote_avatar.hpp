#pragma once

#include "aim_math.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>

namespace pgmp::pvp {

constexpr uint32_t kHostTintRgba = 0xFFB84DFFU;
constexpr uint32_t kClientTintRgba = 0x4DD8FFFFU;
constexpr const char* kFamStandbyFrontFlipbook =
    "/Game/Bacchus/Art/Character/Fam/Animation/PF_FAM_STANDBY_A_TYPEA_FRONT";

struct AvatarSpec {
    uint8_t seat = 0;
    uint32_t flipbook_id = 0;
    std::string flipbook_asset_path;
    uint32_t tint_rgba = kHostTintRgba;
    std::string display_name;
};

struct AvatarTransform {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float yaw = 0.0f;
    uint32_t anim_state = 0;
    uint64_t timestamp_ms = 0;
};

// Proxy actor bridge. Implementations must create a custom PaperFlipbook actor and
// must never register MainGameSubsystem->Bartender or SearchModeSubsystem->SearchModePlayer.
class IAvatarBridge {
public:
    virtual ~IAvatarBridge() = default;
    virtual bool spawn_unregistered_proxy(const AvatarSpec& spec,
                                          const AvatarTransform& transform,
                                          uint64_t& out_handle) = 0;
    virtual bool update_proxy(uint64_t handle,
                              const AvatarTransform& transform,
                              uint32_t flipbook_id) = 0;
    virtual void destroy_proxy(uint64_t handle) = 0;
};

struct RemoteAvatarConfig {
    double position_speed_cm_per_s = 900.0;
    double yaw_speed_deg_per_s = 540.0;
    double snap_distance_cm = 1200.0;
};

class RemoteAvatarController {
public:
    explicit RemoteAvatarController(IAvatarBridge& bridge,
                                    RemoteAvatarConfig config = RemoteAvatarConfig{});

    bool apply_sample(const AvatarSpec& spec, const AvatarTransform& sample);
    bool tick(uint64_t now_ms);

    void set_local_camera(const Vec3& camera_location);
    void clear_local_camera();
    void set_flipbook_for_anim(uint32_t anim_state, uint32_t flipbook_id);

    void on_map_unload();
    void on_peer_disconnect();

    bool has_proxy() const { return has_proxy_; }
    uint64_t proxy_handle() const { return has_proxy_ ? handle_ : 0; }
    const AvatarSpec& spec() const { return spec_; }
    AvatarTransform current_transform() const { return current_; }
    AvatarTransform target_transform() const { return target_; }
    uint32_t current_flipbook_id() const { return current_flipbook_id_; }
    uint64_t spawn_count() const { return spawn_count_; }
    uint64_t destroy_count() const { return destroy_count_; }

    static float billboard_yaw_deg(const AvatarTransform& from, const Vec3& camera);

private:
    uint32_t flipbook_for_anim(uint32_t anim_state) const;
    void teardown();
    void refresh_target_yaw();
    bool push_update();

    IAvatarBridge& bridge_;
    RemoteAvatarConfig config_;
    bool has_proxy_ = false;
    uint64_t handle_ = 0;
    uint32_t current_flipbook_id_ = 0;
    AvatarSpec spec_{};
    AvatarTransform current_{};
    AvatarTransform target_{};
    uint64_t last_tick_ms_ = 0;
    bool has_tick_ = false;
    bool has_camera_ = false;
    Vec3 camera_loc_{};
    std::unordered_map<uint32_t, uint32_t> flipbook_by_anim_;
    uint64_t spawn_count_ = 0;
    uint64_t destroy_count_ = 0;
};

} // namespace pgmp::pvp
