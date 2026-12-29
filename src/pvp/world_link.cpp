#include "world_link.hpp"

namespace pgmp::pvp {

WorldLink::WorldLink(const WorldLinkConfig& config,
                     IWorldBridge& world,
                     IAvatarBridge& avatar_bridge)
    : config_(config),
      world_(world),
      travel_(world),
      avatar_(avatar_bridge),
      router_() {
    travel_.set_timeout_ms(TravelCoordinator::kDefaultTimeoutMs);
}

pgmp::v3::RejectReasonV3 WorldLink::can_accept_client(bool has_connected_client) const {
    const TravelState travel_state = travel_.state();
    const bool is_in_travel = travel_state != TravelState::Idle;
    return host_gate_.can_accept_client(world_.is_in_search_mode(),
                                        world_.is_in_main_game(),
                                        is_in_travel,
                                        has_connected_client);
}

bool WorldLink::begin_client_travel(const std::string& map_path, uint64_t now_ms) {
    if (config_.role != WorldRole::Client) {
        return false;
    }
    if (!travel_.begin_travel(map_path, now_ms)) {
        return false;
    }
    client_guest_connected_ = true;
    fence_.set_active(true);
    return true;
}

bool WorldLink::tick_travel(uint64_t now_ms) {
    if (config_.role != WorldRole::Client) {
        return false;
    }
    return travel_.tick(now_ms);
}

bool WorldLink::poll_lobby_ready(pgmp::v3::LobbyReadyV3& out) {
    if (!travel_.poll_ready(out)) {
        return false;
    }
    if (config_.role == WorldRole::Client) {
        in_idle_lobby_ = true;
        local_lobby_ready_ = true;
        client_guest_connected_ = true;
        fence_.set_active(true);
    }
    return true;
}

void WorldLink::set_client_guest_lobby(bool connected) {
    client_guest_connected_ = connected;
    fence_.set_active(config_.role == WorldRole::Client && connected);
}

bool WorldLink::enter_idle_lobby() {
    in_idle_lobby_ = true;
    local_lobby_ready_ = true;
    invite_completed_ = false;
    invites_.reset_to_idle();
    if (config_.role == WorldRole::Client) {
        set_client_guest_lobby(true);
    }
    return true;
}

void WorldLink::leave_idle_lobby() {
    in_idle_lobby_ = false;
    local_lobby_ready_ = false;
    invites_.cancel_on_phase_leave();
    if (config_.role == WorldRole::Client) {
        set_client_guest_lobby(false);
    }
}

InviteContext WorldLink::make_invite_context(uint64_t now_ms) const {
    InviteContext ctx;
    ctx.settings_revision = config_.settings_revision;
    ctx.profile_hash = config_.profile_hash;
    ctx.local_lobby_ready = local_lobby_ready_;
    ctx.remote_lobby_ready = remote_lobby_ready_;
    ctx.timeout_ms = config_.invite_timeout_ms;
    ctx.now_ms = now_ms;
    return ctx;
}

InviteResult WorldLink::send_invite(uint64_t now_ms, pgmp::v3::InviteOfferV3& out) {
    if (!in_idle_lobby_ || invite_completed_) {
        InviteResult result;
        result.error = InviteError::NotInLobby;
        return result;
    }
    return invites_.send_offer(make_invite_context(now_ms), out);
}

InviteResult WorldLink::receive_invite(const pgmp::v3::InviteOfferV3& offer,
                                       uint64_t now_ms) {
    if (!in_idle_lobby_) {
        InviteResult result;
        result.error = InviteError::NotInLobby;
        return result;
    }
    return invites_.on_offer_received(offer, make_invite_context(now_ms));
}

InviteResult WorldLink::accept_invite(uint64_t now_ms, pgmp::v3::InviteResponseV3& out) {
    const InviteResult result = invites_.accept_incoming(make_invite_context(now_ms), out);
    if (result.ok && out.accepted) {
        invite_completed_ = true;
    }
    return result;
}

InviteResult WorldLink::reject_invite(uint64_t now_ms,
                                      pgmp::v3::InviteResponseV3& out,
                                      pgmp::v3::InviteRejectReasonV3 reason) {
    return invites_.reject_incoming(make_invite_context(now_ms), out, reason);
}

InviteResult WorldLink::receive_invite_response(const pgmp::v3::InviteResponseV3& resp,
                                                uint64_t now_ms) {
    const InviteResult result =
        invites_.on_response_received(resp, make_invite_context(now_ms));
    if (result.ok && resp.accepted && invites_.state() == InviteState::Accepted) {
        invite_completed_ = true;
    }
    return result;
}

void WorldLink::tick(uint64_t now_ms) {
    invites_.tick(now_ms);
}

InputRouteDecision WorldLink::route_input(bool has_native_interact_focus,
                                          bool aim_hit_remote,
                                          bool key_e_down,
                                          bool key_enter_down) {
    return router_.route(has_native_interact_focus,
                         aim_hit_remote,
                         invites_.is_incoming(),
                         in_idle_lobby_,
                         key_e_down,
                         key_enter_down);
}

void WorldLink::reset_input_router() {
    router_.reset();
}

bool WorldLink::emit_presence(uint64_t now_ms,
                              const pgmp::v3::PresenceSampleV3& local_sample,
                              pgmp::v3::PresenceBatchV3& out) {
    if (has_emitted_) {
        if (now_ms < last_emit_ms_) {
            return false;
        }
        if (now_ms - last_emit_ms_ < config_.presence_interval_ms) {
            return false;
        }
    }
    out.samples.clear();
    out.samples.push_back(local_sample);
    last_emit_ms_ = now_ms;
    has_emitted_ = true;
    return true;
}

bool WorldLink::remote_avatar_allowed() const {
    if (config_.role == WorldRole::Client) {
        return travel_.state() == TravelState::Ready;
    }
    return true;
}

bool WorldLink::ingest_presence(const pgmp::v3::PresenceBatchV3& batch,
                                uint32_t generation,
                                const AvatarSpec& remote_spec) {
    if (generation != travel_.travel_generation()) {
        ++stale_presence_dropped_;
        return false;
    }
    if (!remote_avatar_allowed()) {
        return false;
    }

    const pgmp::v3::PresenceSampleV3* remote = nullptr;
    for (const pgmp::v3::PresenceSampleV3& sample : batch.samples) {
        if (sample.seat != config_.local_seat) {
            remote = &sample;
            break;
        }
    }
    if (remote == nullptr) {
        return false;
    }
    if (has_remote_sample_ && remote->timestamp_ms < last_remote_timestamp_ms_) {
        return false;
    }

    AvatarTransform transform;
    transform.x = remote->x;
    transform.y = remote->y;
    transform.z = remote->z;
    transform.yaw = remote->yaw;
    transform.anim_state = remote->anim_state;
    transform.timestamp_ms = remote->timestamp_ms;

    if (!avatar_.apply_sample(remote_spec, transform)) {
        return false;
    }
    has_remote_sample_ = true;
    last_remote_timestamp_ms_ = remote->timestamp_ms;
    return true;
}

bool WorldLink::allow_guest_action(GuestAction action) {
    return fence_.allow(action);
}

void WorldLink::on_world_unloading() {
    avatar_.on_map_unload();
    invites_.cancel_on_disconnect();
    travel_.on_world_unloaded();
    in_idle_lobby_ = false;
    local_lobby_ready_ = false;
    client_guest_connected_ = false;
    invite_completed_ = false;
    fence_.set_active(false);
    has_emitted_ = false;
    last_emit_ms_ = 0;
    has_remote_sample_ = false;
    last_remote_timestamp_ms_ = 0;
}

} // namespace pgmp::pvp
