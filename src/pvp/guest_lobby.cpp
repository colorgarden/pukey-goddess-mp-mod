#include "guest_lobby.hpp"

namespace pgmp::pvp {

pgmp::v3::RejectReasonV3 HostLobbyGate::can_accept_client(bool is_in_search_mode,
                                                          bool is_in_main_game,
                                                          bool is_in_travel,
                                                          bool has_connected_client) const {
    if (has_connected_client) {
        return pgmp::v3::RejectReasonV3::RoomFull;
    }
    if (!is_in_search_mode || is_in_main_game || is_in_travel) {
        return pgmp::v3::RejectReasonV3::HostNotInLobby;
    }
    return pgmp::v3::RejectReasonV3::None;
}

bool GuestLobbyFence::is_blocked_action(GuestAction action) {
    switch (action) {
    case GuestAction::Move:
    case GuestAction::Camera:
    case GuestAction::RenderRemoteAvatar:
    case GuestAction::InviteRoute:
        return false;
    case GuestAction::InteractObject:
    case GuestAction::CollectSoul:
    case GuestAction::InteractRabbit:
    case GuestAction::OpenDoor:
    case GuestAction::PickupKeyItem:
    case GuestAction::NativeStartMainGame:
    case GuestAction::ProgressionWrite:
    case GuestAction::SaveWrite:
        return true;
    }
    return true;
}

bool GuestLobbyFence::allow(GuestAction action) {
    if (!active_) {
        return true;
    }
    if (!is_blocked_action(action)) {
        return true;
    }
    ++blocked_count_;
    blocked_log_.push_back(action);
    return false;
}

uint64_t GuestLobbyFence::blocked_count(GuestAction action) const {
    uint64_t count = 0;
    for (GuestAction entry : blocked_log_) {
        if (entry == action) {
            ++count;
        }
    }
    return count;
}

void GuestLobbyFence::reset() {
    blocked_count_ = 0;
    blocked_log_.clear();
}

} // namespace pgmp::pvp
