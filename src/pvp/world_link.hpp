#pragma once

#include "aim_math.hpp"
#include "guest_lobby.hpp"
#include "invite_controller.hpp"
#include "remote_avatar.hpp"
#include "travel_coordinator.hpp"

#include <cstdint>
#include <string>

namespace pgmp::pvp {

enum class WorldRole : uint8_t { Host = 0, Client = 1 };

struct WorldLinkConfig {
    WorldRole role = WorldRole::Host;
    uint8_t local_seat = 0;
    uint32_t settings_revision = 0;
    uint32_t profile_hash = 0;
    uint64_t presence_interval_ms = 50;
    uint32_t invite_timeout_ms = static_cast<uint32_t>(InviteController::kDefaultTimeoutMs);
};

class WorldLink {
public:
    WorldLink(const WorldLinkConfig& config, IWorldBridge& world, IAvatarBridge& avatar_bridge);

    // Host connection gate.
    pgmp::v3::RejectReasonV3 can_accept_client(bool has_connected_client) const;

    // Client auto-travel.
    bool begin_client_travel(const std::string& map_path, uint64_t now_ms);
    bool tick_travel(uint64_t now_ms);
    bool poll_lobby_ready(pgmp::v3::LobbyReadyV3& out);
    void on_world_unloading();

    // Idle-lobby lifecycle and invites.
    bool enter_idle_lobby();
    void leave_idle_lobby();
    bool in_idle_lobby() const { return in_idle_lobby_; }
    void set_remote_lobby_ready(bool ready) { remote_lobby_ready_ = ready; }
    void set_client_guest_lobby(bool connected);

    InviteResult send_invite(uint64_t now_ms, pgmp::v3::InviteOfferV3& out);
    InviteResult receive_invite(const pgmp::v3::InviteOfferV3& offer, uint64_t now_ms);
    InviteResult accept_invite(uint64_t now_ms, pgmp::v3::InviteResponseV3& out);
    InviteResult reject_invite(uint64_t now_ms,
                               pgmp::v3::InviteResponseV3& out,
                               pgmp::v3::InviteRejectReasonV3 reason =
                                   pgmp::v3::InviteRejectReasonV3::Declined);
    InviteResult receive_invite_response(const pgmp::v3::InviteResponseV3& resp,
                                         uint64_t now_ms);
    void tick(uint64_t now_ms);

    InputRouteDecision route_input(bool has_native_interact_focus,
                                   bool aim_hit_remote,
                                   bool key_e_down,
                                   bool key_enter_down);
    void reset_input_router();

    // 20 Hz presence emission and generation-gated ingestion.
    bool emit_presence(uint64_t now_ms,
                       const pgmp::v3::PresenceSampleV3& local_sample,
                       pgmp::v3::PresenceBatchV3& out);
    bool ingest_presence(const pgmp::v3::PresenceBatchV3& batch,
                         uint32_t generation,
                         const AvatarSpec& remote_spec);

    // Guest lobby fence.
    bool allow_guest_action(GuestAction action);
    GuestLobbyFence& fence() { return fence_; }
    const GuestLobbyFence& fence() const { return fence_; }
    HostLobbyGate& host_gate() { return host_gate_; }
    TravelCoordinator& travel() { return travel_; }
    const TravelCoordinator& travel() const { return travel_; }
    RemoteAvatarController& remote_avatar() { return avatar_; }
    const RemoteAvatarController& remote_avatar() const { return avatar_; }
    InviteController& invites() { return invites_; }
    const InviteController& invites() const { return invites_; }

    uint32_t travel_generation() const { return travel_.travel_generation(); }
    uint64_t presence_interval_ms() const { return config_.presence_interval_ms; }
    uint64_t last_presence_emit_ms() const { return last_emit_ms_; }
    bool has_emitted_presence() const { return has_emitted_; }
    uint64_t stale_presence_dropped() const { return stale_presence_dropped_; }

private:
    InviteContext make_invite_context(uint64_t now_ms) const;
    bool remote_avatar_allowed() const;

    WorldLinkConfig config_;
    IWorldBridge& world_;
    HostLobbyGate host_gate_;
    TravelCoordinator travel_;
    GuestLobbyFence fence_;
    RemoteAvatarController avatar_;
    InviteController invites_;
    InputRouteRouter router_;

    bool in_idle_lobby_ = false;
    bool local_lobby_ready_ = false;
    bool remote_lobby_ready_ = true;
    bool client_guest_connected_ = false;
    bool invite_completed_ = false;

    bool has_emitted_ = false;
    uint64_t last_emit_ms_ = 0;
    uint64_t stale_presence_dropped_ = 0;

    bool has_remote_sample_ = false;
    uint64_t last_remote_timestamp_ms_ = 0;
};

} // namespace pgmp::pvp
