// allow: SIZE_OK — cohesive host/client recovery state machine over authority, mirror, world and room
#include "session_recovery.hpp"

#include <string>

namespace pgmp::pvp {

namespace {

uint64_t splitmix64(uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

bool travel_in_progress(const WorldLink& world_link) {
    const TravelState state = world_link.travel().state();
    return state == TravelState::TravelRequested || state == TravelState::LoadingMap ||
           state == TravelState::AwaitingWorldReady;
}

pgmp::v3::GameModeV3 to_game_mode(PvpMode mode) {
    return mode == PvpMode::ModeB_ClientFam ? pgmp::v3::GameModeV3::ModeB
                                            : pgmp::v3::GameModeV3::ModeA;
}

} // namespace

ResumeToken generate_resume_token(uint32_t match_id,
                                  uint32_t epoch,
                                  SeatId slot,
                                  uint64_t salt) {
    uint64_t state = (static_cast<uint64_t>(match_id) << 32) | static_cast<uint64_t>(epoch);
    state ^= (static_cast<uint64_t>(slot) + 1u) * 0xD6E8FEB86659FD93ull;
    state ^= salt + 0xA0761D6478BD642Full;
    const uint64_t first = splitmix64(state);
    const uint64_t second = splitmix64(first ^ (salt << 1) ^ 0xE7037ED1A0B428DBull);
    ResumeToken token{};
    for (size_t i = 0; i < 8; ++i) {
        token[i] = static_cast<uint8_t>((first >> (i * 8u)) & 0xFFu);
        token[8u + i] = static_cast<uint8_t>((second >> (i * 8u)) & 0xFFu);
    }
    if (is_zero_resume_token(token)) token[0] = 1u;
    return token;
}

bool is_zero_resume_token(const ResumeToken& token) noexcept {
    uint8_t acc = 0;
    for (uint8_t byte : token) acc = static_cast<uint8_t>(acc | byte);
    return acc == 0;
}

HostRecoveryCoordinator::HostRecoveryCoordinator(MatchAuthority& authority,
                                                 WorldLink& world_link,
                                                 RoomModel& room_model,
                                                 uint64_t heartbeat_timeout_ms)
    : authority_(authority),
      world_link_(world_link),
      room_model_(room_model),
      heartbeat_timeout_ms_(heartbeat_timeout_ms) {}

pgmp::v3::Envelope HostRecoveryCoordinator::make_env() {
    pgmp::v3::Envelope env;
    env.match_id = match_id_;
    env.epoch = epoch_;
    env.revision = static_cast<uint32_t>(authority_.state().revision);
    env.request_id = next_request_id_++;
    env.flags = 0;
    return env;
}

void HostRecoveryCoordinator::enqueue(pgmp::v3::MsgTypeV3 type,
                                      const std::vector<uint8_t>& payload) {
    if (!payload.empty()) {
        outbound_.push_back(OutboundMsgV3{type, payload});
    }
}

void HostRecoveryCoordinator::emit_return_to_lobby(const std::string& lobby_map_path) {
    pgmp::v3::ReturnToLobbyV3 msg;
    msg.env = make_env();
    msg.lobby_map_path = lobby_map_path;
    enqueue(pgmp::v3::MsgTypeV3::ReturnToLobby, pgmp::v3::encode_payload(msg));
}

void HostRecoveryCoordinator::on_match_started(uint32_t match_id,
                                               uint32_t epoch,
                                               uint64_t now_ms,
                                               uint64_t salt) {
    match_id_ = match_id;
    epoch_ = epoch;
    client_resume_token_ = generate_resume_token(match_id, epoch, SeatId::Client, salt);
    phase_ = RecoveryPhase::MatchActive;
    room_model_.lock_for_match();
    world_link_.leave_idle_lobby();
    last_peer_heartbeat_ms_ = now_ms;
    connection_id_ = 0;
    active_connection_id_ = 0;
    next_request_id_ = 1;
    next_abort_key_ = 1;
    outbound_.clear();
    stale_input_buffer_.clear();
    has_last_pause_reason_ = false;
    has_last_abort_reason_ = false;
    client_fresh_process_hint_ = false;
}

void HostRecoveryCoordinator::maybe_timeout(uint64_t now_ms) {
    if (phase_ != RecoveryPhase::MatchActive) return;
    if (now_ms <= last_peer_heartbeat_ms_) return;
    if (now_ms - last_peer_heartbeat_ms_ > heartbeat_timeout_ms_) {
        on_peer_disconnected(PauseReason::HeartbeatTimeout);
    }
}

void HostRecoveryCoordinator::on_peer_heartbeat(uint64_t now_ms) {
    if (phase_ != RecoveryPhase::MatchActive) return;
    if (now_ms > last_peer_heartbeat_ms_ &&
        now_ms - last_peer_heartbeat_ms_ > heartbeat_timeout_ms_) {
        on_peer_disconnected(PauseReason::HeartbeatTimeout);
        return;
    }
    if (now_ms > last_peer_heartbeat_ms_) last_peer_heartbeat_ms_ = now_ms;
}

void HostRecoveryCoordinator::tick(uint64_t now_ms) {
    maybe_timeout(now_ms);
}

void HostRecoveryCoordinator::on_peer_disconnected(PauseReason reason) {
    phase_ = RecoveryPhase::PausedForReconnect;
    last_pause_reason_ = reason;
    has_last_pause_reason_ = true;
    authority_.set_paused(true, static_cast<uint32_t>(reason));
    world_link_.remote_avatar().on_peer_disconnect();
    world_link_.invites().cancel_on_disconnect();
    if (reason == PauseReason::TravelInterrupted) {
        world_link_.on_world_unloading();
    }
    ++connection_id_;
    active_connection_id_ = 0;
    stale_input_buffer_.clear();
    client_fresh_process_hint_ = false;
}

bool HostRecoveryCoordinator::authenticate_reconnect(const pgmp::v3::HelloV3& hello,
                                                     uint32_t current_connection_id,
                                                     pgmp::v3::RejectReasonV3* out_reject) {
    return authenticate_reconnect(hello, current_connection_id, out_reject,
                                  client_fresh_process_hint_);
}

bool HostRecoveryCoordinator::authenticate_reconnect(const pgmp::v3::HelloV3& hello,
                                                     uint32_t current_connection_id,
                                                     pgmp::v3::RejectReasonV3* out_reject,
                                                     bool client_fresh_process) {
    if (out_reject != nullptr) *out_reject = pgmp::v3::RejectReasonV3::None;
    if (phase_ != RecoveryPhase::PausedForReconnect) {
        if (out_reject != nullptr) *out_reject = pgmp::v3::RejectReasonV3::RoomFull;
        return false;
    }
    if (is_zero_resume_token(hello.resume_token) ||
        is_zero_resume_token(client_resume_token_) ||
        hello.resume_token != client_resume_token_) {
        if (out_reject != nullptr) *out_reject = pgmp::v3::RejectReasonV3::InvalidResumeToken;
        return false;
    }
    phase_ = RecoveryPhase::AwaitingReconnectAck;
    active_connection_id_ = current_connection_id;
    if (client_fresh_process) {
        pgmp::v3::MatchPrepareV3 prepare;
        prepare.match_id = match_id_;
        prepare.mode = to_game_mode(authority_.state().mode);
        prepare.assigned_seat = static_cast<uint8_t>(SeatId::Client);
        prepare.duel_map_path = duel_map_path_;
        prepare.profile_hash = room_model_.profile_hash();
        prepare.session_seed_hint = 0;
        enqueue(pgmp::v3::MsgTypeV3::MatchPrepare, pgmp::v3::encode_payload(prepare));
    }
    pgmp::v3::ResyncRequestV3 request;
    request.env.match_id = match_id_;
    request.env.epoch = epoch_;
    request.env.revision = static_cast<uint32_t>(authority_.state().revision);
    request.env.request_id = next_request_id_++;
    request.env.flags = 0;
    authority_.handle_resync_request(request);
    client_fresh_process_hint_ = false;
    return true;
}

bool HostRecoveryCoordinator::on_client_input_while_paused(uint64_t input_id) {
    ++stale_inputs_discarded_;
    stale_input_buffer_.push_back(input_id);
    return false;
}

bool HostRecoveryCoordinator::on_state_ack(const pgmp::v3::StateAckV3& ack,
                                           uint32_t connection_id) {
    if (phase_ != RecoveryPhase::AwaitingReconnectAck) return false;
    if (connection_id != active_connection_id_) return false;
    if (static_cast<uint64_t>(ack.acked_revision) != authority_.state().revision) return false;
    if (ack.acked_decision_id != authority_.state().pending_decision.decision_id) return false;
    if (ack.state_hash !=
        static_cast<uint32_t>(authority_.client_view_hash() & 0xFFFFFFFFu)) {
        return false;
    }
    phase_ = RecoveryPhase::MatchActive;
    authority_.set_paused(false, 0);
    stale_input_buffer_.clear();
    return true;
}

void HostRecoveryCoordinator::bind_session_config(pgmp::v3::SessionConfigV3& cfg) const {
    cfg.host_issued_resume_token = client_resume_token_;
    cfg.expected_resume_token = client_resume_token_;
}

void HostRecoveryCoordinator::abort_match(AbortReason reason,
                                          const std::string& lobby_map_path) {
    last_abort_reason_ = reason;
    has_last_abort_reason_ = true;
    if (authority_.initialized() && authority_.state().outcome == MatchOutcome::Ongoing) {
        if (authority_.paused()) authority_.set_paused(false, 0);
        DuelIntent intent;
        intent.seat = SeatId::Host;
        intent.expected_revision = authority_.state().revision;
        intent.idempotency_key = ++next_abort_key_;
        intent.decision_id = 0;
        intent.kind = DuelIntentKind::AbortMatch;
        intent.arg0 = static_cast<int32_t>(reason);
        authority_.handle_intent(intent);
    }
    pgmp::v3::MatchAbortV3 abort;
    abort.env = make_env();
    abort.reason = static_cast<uint32_t>(reason);
    enqueue(pgmp::v3::MsgTypeV3::MatchAbort, pgmp::v3::encode_payload(abort));
    emit_return_to_lobby(lobby_map_path);
    room_model_.unlock_to_lobby();
    world_link_.invites().cancel_on_disconnect();
    world_link_.set_remote_lobby_ready(true);
    world_link_.enter_idle_lobby();
    phase_ = RecoveryPhase::ReturningToLobby;
    client_resume_token_.fill(0);
    active_connection_id_ = 0;
    stale_input_buffer_.clear();
    client_fresh_process_hint_ = false;
}

void HostRecoveryCoordinator::on_match_completed(const std::string& lobby_map_path) {
    emit_return_to_lobby(lobby_map_path);
    room_model_.unlock_to_lobby();
    world_link_.invites().cancel_on_disconnect();
    world_link_.set_remote_lobby_ready(false);
    world_link_.enter_idle_lobby();
    phase_ = RecoveryPhase::ReturningToLobby;
    client_resume_token_.fill(0);
    active_connection_id_ = 0;
    stale_input_buffer_.clear();
    client_fresh_process_hint_ = false;
}

void HostRecoveryCoordinator::on_peer_lobby_ready() {
    world_link_.set_remote_lobby_ready(true);
    if (phase_ == RecoveryPhase::ReturningToLobby) {
        phase_ = RecoveryPhase::LobbyIdle;
    }
}

void HostRecoveryCoordinator::on_lobby_ready(const pgmp::v3::LobbyReadyV3& msg) {
    (void)msg;
    on_peer_lobby_ready();
}

void HostRecoveryCoordinator::drain_outbound(std::vector<OutboundMsgV3>& out) {
    out.insert(out.end(), outbound_.begin(), outbound_.end());
    outbound_.clear();
}

ClientRecoveryCoordinator::ClientRecoveryCoordinator(MatchMirror& mirror,
                                                     WorldLink& world_link,
                                                     RoomModel& room_model)
    : mirror_(mirror), world_link_(world_link), room_model_(room_model) {}

void ClientRecoveryCoordinator::reset_mirror() {
    const SeatId seat = mirror_.local_seat();
    mirror_ = MatchMirror(seat);
}

void ClientRecoveryCoordinator::clear_match_metadata() {
    match_id_ = 0;
    profile_hash_ = 0;
    session_seed_hint_ = 0;
    duel_map_path_.clear();
    assigned_seat_ = static_cast<uint8_t>(SeatId::Client);
}

void ClientRecoveryCoordinator::on_hello_ack(const pgmp::v3::HelloAckV3& ack) {
    if (!ack.accepted) return;
    if (!is_zero_resume_token(ack.resume_token)) resume_token_ = ack.resume_token;
    if (ack.assigned_slot <= 1u) {
        assigned_seat_ = ack.assigned_slot;
        mirror_.set_local_seat(static_cast<SeatId>(ack.assigned_slot));
    }
}

void ClientRecoveryCoordinator::on_match_prepare(const pgmp::v3::MatchPrepareV3& msg) {
    match_id_ = msg.match_id;
    if (msg.assigned_seat <= 1u) {
        assigned_seat_ = msg.assigned_seat;
        mirror_.set_local_seat(static_cast<SeatId>(msg.assigned_seat));
    }
    duel_map_path_ = msg.duel_map_path;
    profile_hash_ = msg.profile_hash;
    session_seed_hint_ = msg.session_seed_hint;
    if (phase_ == RecoveryPhase::LobbyIdle) phase_ = RecoveryPhase::MatchActive;
}

void ClientRecoveryCoordinator::on_match_prepare(const pgmp::v3::MatchPrepareV3& msg,
                                                 const ResumeToken& resume_token) {
    if (!is_zero_resume_token(resume_token)) resume_token_ = resume_token;
    on_match_prepare(msg);
}

bool ClientRecoveryCoordinator::on_pause(const pgmp::v3::PauseV3& msg) {
    mirror_.ingest_pause(msg);
    if (mirror_.paused()) {
        if (phase_ == RecoveryPhase::MatchActive) phase_ = RecoveryPhase::PausedForReconnect;
        if (msg.reason >= static_cast<uint32_t>(PauseReason::PeerTransportLost) &&
            msg.reason <= static_cast<uint32_t>(PauseReason::TravelInterrupted)) {
            last_pause_reason_ = static_cast<PauseReason>(msg.reason);
            has_last_pause_reason_ = true;
        }
    }
    return mirror_.paused();
}

bool ClientRecoveryCoordinator::on_resume(const pgmp::v3::ResumeV3& msg) {
    mirror_.ingest_resume(msg);
    if (mirror_.has_state() && !mirror_.paused() &&
        phase_ != RecoveryPhase::ClientReturnedToMenu &&
        phase_ != RecoveryPhase::ReturningToLobby) {
        phase_ = RecoveryPhase::MatchActive;
    }
    return !mirror_.paused();
}

void ClientRecoveryCoordinator::on_transport_lost() {
    const bool interrupted = travel_in_progress(world_link_);
    if (interrupted) world_link_.on_world_unloading();
    pgmp::v3::PauseV3 pause;
    pause.env.match_id = 0;
    pause.env.epoch = 0;
    pause.env.revision = static_cast<uint32_t>(mirror_.revision());
    pause.reason = static_cast<uint32_t>(interrupted ? PauseReason::TravelInterrupted
                                                     : PauseReason::PeerTransportLost);
    uint32_t pending_id = mirror_.pending_decision_id();
    if (pending_id == 0 && mirror_.state().pending_decision.active) {
        pending_id = mirror_.state().pending_decision.decision_id;
    }
    pause.pending_decision_id = pending_id;
    mirror_.ingest_pause(pause);
    phase_ = RecoveryPhase::PausedForReconnect;
    last_pause_reason_ =
        interrupted ? PauseReason::TravelInterrupted : PauseReason::PeerTransportLost;
    has_last_pause_reason_ = true;
}

pgmp::v3::HelloV3 ClientRecoveryCoordinator::build_reconnect_hello(
    const std::string& player_name,
    uint64_t nonce) {
    pgmp::v3::HelloV3 hello;
    hello.min_ver = pgmp::v3::kProtocolVersion;
    hello.max_ver = pgmp::v3::kProtocolVersion;
    hello.role = pgmp::v3::RoleV3::Client;
    hello.game_build = pgmp::v3::kGameBuildSig;
    hello.capabilities = pgmp::v3::kCapRequiredAll;
    hello.player_name = player_name;
    hello.client_nonce = nonce;
    hello.resume_token = resume_token_;
    if (phase_ != RecoveryPhase::ClientReturnedToMenu) {
        phase_ = RecoveryPhase::AwaitingReconnectAck;
    }
    return hello;
}

void ClientRecoveryCoordinator::on_host_dropped_or_aborted(const std::string& reason) {
    reset_mirror();
    world_link_.on_world_unloading();
    room_model_.unlock_to_lobby();
    resume_token_.fill(0);
    clear_match_metadata();
    last_host_abort_reason_ = reason;
    has_last_pause_reason_ = false;
    phase_ = RecoveryPhase::ClientReturnedToMenu;
    if (restore_pre_session_sandbox_cb) restore_pre_session_sandbox_cb();
}

void ClientRecoveryCoordinator::on_match_abort(const pgmp::v3::MatchAbortV3& msg) {
    std::string reason = "MatchAbortV3:";
    reason += std::to_string(msg.reason);
    on_host_dropped_or_aborted(reason);
}

void ClientRecoveryCoordinator::on_return_to_lobby(const pgmp::v3::ReturnToLobbyV3& msg,
                                                   uint64_t now_ms) {
    reset_mirror();
    resume_token_.fill(0);
    clear_match_metadata();
    room_model_.unlock_to_lobby();
    world_link_.remote_avatar().on_peer_disconnect();
    world_link_.invites().cancel_on_disconnect();
    world_link_.enter_idle_lobby();
    world_link_.leave_idle_lobby();
    if (travel_in_progress(world_link_)) world_link_.on_world_unloading();
    world_link_.set_remote_lobby_ready(true);
    if (!msg.lobby_map_path.empty() &&
        world_link_.begin_client_travel(msg.lobby_map_path, now_ms)) {
        phase_ = RecoveryPhase::ReturningToLobby;
    } else {
        world_link_.enter_idle_lobby();
        phase_ = RecoveryPhase::LobbyIdle;
    }
}

bool ClientRecoveryCoordinator::poll_lobby_ready(pgmp::v3::LobbyReadyV3& out) {
    if (!world_link_.poll_lobby_ready(out)) return false;
    phase_ = RecoveryPhase::LobbyIdle;
    return true;
}

} // namespace pgmp::pvp
