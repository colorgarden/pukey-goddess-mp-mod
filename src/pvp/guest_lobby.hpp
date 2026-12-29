#pragma once

#include "../pgmpx/messages.hpp"

#include <cstdint>
#include <vector>

namespace pgmp::pvp {

class HostLobbyGate {
public:
    // Frozen predicate: host accepts a client only while idle in SearchMode lobby.
    pgmp::v3::RejectReasonV3 can_accept_client(bool is_in_search_mode,
                                               bool is_in_main_game,
                                               bool is_in_travel,
                                               bool has_connected_client) const;
};

enum class GuestAction : uint8_t {
    Move = 0,
    Camera,
    RenderRemoteAvatar,
    InviteRoute,
    InteractObject,
    CollectSoul,
    InteractRabbit,
    OpenDoor,
    PickupKeyItem,
    NativeStartMainGame,
    ProgressionWrite,
    SaveWrite,
};

class GuestLobbyFence {
public:
    void set_active(bool active) { active_ = active; }
    bool is_active() const { return active_; }

    bool allow(GuestAction action);
    static bool is_blocked_action(GuestAction action);

    uint64_t blocked_count() const { return blocked_count_; }
    uint64_t blocked_count(GuestAction action) const;
    const std::vector<GuestAction>& blocked_log() const { return blocked_log_; }
    void reset();

private:
    bool active_ = false;
    uint64_t blocked_count_ = 0;
    std::vector<GuestAction> blocked_log_;
};

} // namespace pgmp::pvp
