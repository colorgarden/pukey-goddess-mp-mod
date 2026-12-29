#include "room_model.hpp"

#include <utility>

namespace pgmp::pvp {

namespace {

bool fail(std::string* err, const std::string& message) {
    if (err != nullptr) {
        *err = message;
    }
    return false;
}

FairProfile preset_profile(FairPreset preset) {
    switch (preset) {
    case FairPreset::Default:
        return make_default_fair_profile();
    case FairPreset::Classic:
        return make_classic_preset();
    case FairPreset::FullUnlock:
        return make_full_unlock_preset();
    }
    return FairProfile{};
}

} // namespace

RoomModel::RoomModel() {
    config_.profile = make_default_fair_profile();
    config_.profile_hash = compute_fair_profile_hash(config_.profile);
}

bool RoomModel::allow_edit(bool* invalidated_invite, std::string* err) {
    if (invalidated_invite != nullptr) {
        *invalidated_invite = false;
    }
    if (lock_state_ == RoomLockState::LockedByMatch) {
        return fail(err, "room is locked for an active match");
    }
    if (lock_state_ == RoomLockState::LockedByInvite) {
        if (invalidated_invite == nullptr) {
            return fail(err, "room is locked by a pending invite");
        }
        lock_state_ = RoomLockState::Editable;
        *invalidated_invite = true;
    }
    return true;
}

bool RoomModel::set_mode(PvpMode mode, std::string* err, bool* invalidated_invite) {
    if (mode != PvpMode::ModeA_Symmetric && mode != PvpMode::ModeB_ClientFam) {
        if (invalidated_invite != nullptr) {
            *invalidated_invite = false;
        }
        return fail(err, "invalid pvp mode");
    }
    if (!allow_edit(invalidated_invite, err)) {
        return false;
    }
    config_.mode = mode;
    ++config_.settings_revision;
    config_.profile_hash = compute_fair_profile_hash(config_.profile);
    if (err != nullptr) {
        err->clear();
    }
    return true;
}

bool RoomModel::set_profile(const FairProfile& profile, std::string* err,
                            bool* invalidated_invite) {
    if (!validate_fair_profile(profile, err)) {
        if (invalidated_invite != nullptr) {
            *invalidated_invite = false;
        }
        return false;
    }
    if (!allow_edit(invalidated_invite, err)) {
        return false;
    }
    config_.profile = profile;
    config_.profile_hash = compute_fair_profile_hash(config_.profile);
    ++config_.settings_revision;
    if (err != nullptr) {
        err->clear();
    }
    return true;
}

bool RoomModel::apply_preset(const FairProfile& preset, std::string* err,
                             bool* invalidated_invite) {
    return set_profile(preset, err, invalidated_invite);
}

bool RoomModel::apply_preset(FairPreset preset, std::string* err, bool* invalidated_invite) {
    return set_profile(preset_profile(preset), err, invalidated_invite);
}

bool RoomModel::apply_room_preset(PvpMode mode, const FairProfile& profile, std::string* err,
                                  bool* invalidated_invite) {
    if (mode != PvpMode::ModeA_Symmetric && mode != PvpMode::ModeB_ClientFam) {
        if (invalidated_invite != nullptr) {
            *invalidated_invite = false;
        }
        return fail(err, "invalid pvp mode");
    }
    if (!validate_fair_profile(profile, err)) {
        if (invalidated_invite != nullptr) {
            *invalidated_invite = false;
        }
        return false;
    }
    if (!allow_edit(invalidated_invite, err)) {
        return false;
    }
    config_.mode = mode;
    config_.profile = profile;
    config_.profile_hash = compute_fair_profile_hash(config_.profile);
    ++config_.settings_revision;
    if (err != nullptr) {
        err->clear();
    }
    return true;
}

bool RoomModel::lock_for_invite() {
    if (lock_state_ == RoomLockState::LockedByMatch) {
        return false;
    }
    lock_state_ = RoomLockState::LockedByInvite;
    return true;
}

bool RoomModel::lock_for_match() {
    if (lock_state_ == RoomLockState::LockedByMatch) {
        return false;
    }
    lock_state_ = RoomLockState::LockedByMatch;
    return true;
}

bool RoomModel::unlock_to_lobby() {
    lock_state_ = RoomLockState::Editable;
    return true;
}

bool RoomModel::apply_remote_settings(const pgmp::v3::RoomSettingsV3& settings,
                                      std::string* err) {
    if (lock_state_ == RoomLockState::LockedByMatch) {
        return fail(err, "room is locked for an active match");
    }
    RoomConfig next;
    if (!from_room_settings_v3(settings, next, err)) {
        return false;
    }
    const uint32_t recomputed = compute_fair_profile_hash(next.profile);
    if (settings.profile_hash != recomputed) {
        return fail(err, "remote profile_hash does not match profile contents");
    }
    next.profile_hash = recomputed;
    next.invite_timeout_ms = config_.invite_timeout_ms;
    next.aim_range_cm = config_.aim_range_cm;
    config_ = std::move(next);
    if (err != nullptr) {
        err->clear();
    }
    return true;
}

bool RoomModel::verify_accepted_hash(uint32_t offered_revision, uint32_t offered_hash) const {
    const uint32_t recomputed = compute_fair_profile_hash(config_.profile);
    if (config_.profile_hash != recomputed) {
        return false;
    }
    return offered_revision == config_.settings_revision && offered_hash == recomputed;
}

} // namespace pgmp::pvp
