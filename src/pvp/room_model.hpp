#pragma once

#include "fair_profile.hpp"

#include "../pgmpx/messages.hpp"

#include <cstdint>
#include <string>

namespace pgmp::pvp {

enum class RoomLockState : uint8_t {
    Editable = 0,
    LockedByInvite = 1,
    LockedByMatch = 2,
};

enum class FairPreset : uint8_t {
    Default = 0,
    Classic = 1,
    FullUnlock = 2,
};

struct RoomConfig {
    uint32_t settings_revision = 0;
    PvpMode mode = PvpMode::ModeA_Symmetric;
    FairProfile profile;
    uint32_t invite_timeout_ms = 10000;
    float aim_range_cm = 300.0f;
    uint32_t profile_hash = 0;
};

class RoomModel {
public:
    RoomModel();

    const RoomConfig& config() const noexcept { return config_; }
    const FairProfile& profile() const noexcept { return config_.profile; }
    PvpMode mode() const noexcept { return config_.mode; }
    uint32_t settings_revision() const noexcept { return config_.settings_revision; }
    uint32_t profile_hash() const noexcept { return config_.profile_hash; }
    RoomLockState lock_state() const noexcept { return lock_state_; }
    bool is_editable() const noexcept { return lock_state_ == RoomLockState::Editable; }
    bool is_locked() const noexcept { return lock_state_ != RoomLockState::Editable; }

    bool set_mode(PvpMode mode, std::string* err = nullptr,
                  bool* invalidated_invite = nullptr);
    bool set_profile(const FairProfile& profile, std::string* err = nullptr,
                     bool* invalidated_invite = nullptr);
    bool apply_preset(const FairProfile& preset, std::string* err = nullptr,
                      bool* invalidated_invite = nullptr);
    bool apply_preset(FairPreset preset, std::string* err = nullptr,
                      bool* invalidated_invite = nullptr);
    bool apply_room_preset(PvpMode mode, const FairProfile& profile,
                           std::string* err = nullptr,
                           bool* invalidated_invite = nullptr);

    bool lock_for_invite();
    bool lock_for_match();
    bool unlock_to_lobby();

    bool apply_remote_settings(const pgmp::v3::RoomSettingsV3& settings,
                               std::string* err = nullptr);
    bool verify_accepted_hash(uint32_t offered_revision, uint32_t offered_hash) const;

private:
    bool allow_edit(bool* invalidated_invite, std::string* err);

    RoomConfig config_;
    RoomLockState lock_state_ = RoomLockState::Editable;
};

} // namespace pgmp::pvp
