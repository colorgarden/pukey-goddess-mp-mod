#pragma once

#include "../pgmpx/messages.hpp"
#include "../pgmpx/session.hpp"
#include "duel_types.hpp"
#include "match_authority.hpp"
#include "match_mirror.hpp"
#include "room_model.hpp"
#include "world_link.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace pgmp::pvp {

inline constexpr uint64_t kDefaultHeartbeatTimeoutMs = 1500;

enum class RecoveryPhase : uint8_t {
    LobbyIdle = 0,
    MatchActive,
    PausedForReconnect,
    AwaitingReconnectAck,
    ReturningToLobby,
    ClientReturnedToMenu,
};

enum class PauseReason : uint8_t {
    PeerTransportLost = 1,
    HeartbeatTimeout = 2,
    TravelInterrupted = 3,
};

enum class AbortReason : uint8_t {
    HostLeft = 1,
    HostAbandonedPaused = 2,
    StageFailed = 3,
    TokenRejected = 4,
};

using ResumeToken = std::array<uint8_t, 16>;

// Deterministic per-match, slot-bound 128-bit resume token. Never returns an
// all-zero token.
ResumeToken generate_resume_token(uint32_t match_id,
                                  uint32_t epoch,
                                  SeatId slot,
                                  uint64_t salt);
bool is_zero_resume_token(const ResumeToken& token) noexcept;

// Host-side recovery coordinator. Wraps existing authority/world/room objects
// and never owns transport, UI, save, or platform state.
class HostRecoveryCoordinator {
public:
    HostRecoveryCoordinator(MatchAuthority& authority,
                            WorldLink& world_link,
                            RoomModel& room_model,
                            uint64_t heartbeat_timeout_ms = kDefaultHeartbeatTimeoutMs);

    void on_match_started(uint32_t match_id, uint32_t epoch, uint64_t now_ms, uint64_t salt);
    void on_peer_heartbeat(uint64_t now_ms);
    void tick(uint64_t now_ms);
    void on_peer_disconnected(PauseReason reason);

    bool authenticate_reconnect(const pgmp::v3::HelloV3& hello,
                                uint32_t current_connection_id,
                                pgmp::v3::RejectReasonV3* out_reject);
    bool authenticate_reconnect(const pgmp::v3::HelloV3& hello,
                                uint32_t current_connection_id,
                                pgmp::v3::RejectReasonV3* out_reject,
                                bool client_fresh_process);
    void set_client_fresh_process_hint(bool fresh) { client_fresh_process_hint_ = fresh; }

    bool on_client_input_while_paused(uint64_t input_id);
    bool on_state_ack(const pgmp::v3::StateAckV3& ack, uint32_t connection_id);
    void bind_session_config(pgmp::v3::SessionConfigV3& cfg) const;

    void abort_match(AbortReason reason, const std::string& lobby_map_path);
    void on_match_completed(const std::string& lobby_map_path);
    void on_peer_lobby_ready();
    void on_lobby_ready(const pgmp::v3::LobbyReadyV3& msg);
    void set_duel_map_path(const std::string& path) { duel_map_path_ = path; }
    void set_heartbeat_timeout_ms(uint64_t timeout_ms) { heartbeat_timeout_ms_ = timeout_ms; }

    void drain_outbound(std::vector<OutboundMsgV3>& out);

    RecoveryPhase phase() const { return phase_; }
    uint32_t match_id() const { return match_id_; }
    uint32_t epoch() const { return epoch_; }
    uint32_t connection_id() const { return connection_id_; }
    uint32_t active_connection_id() const { return active_connection_id_; }
    uint64_t last_peer_heartbeat_ms() const { return last_peer_heartbeat_ms_; }
    uint64_t heartbeat_timeout_ms() const { return heartbeat_timeout_ms_; }
    const ResumeToken& client_resume_token() const { return client_resume_token_; }
    uint64_t stale_inputs_discarded() const { return stale_inputs_discarded_; }
    size_t stale_input_buffer_size() const { return stale_input_buffer_.size(); }
    bool has_last_pause_reason() const { return has_last_pause_reason_; }
    PauseReason last_pause_reason() const { return last_pause_reason_; }
    bool has_last_abort_reason() const { return has_last_abort_reason_; }
    AbortReason last_abort_reason() const { return last_abort_reason_; }

private:
    pgmp::v3::Envelope make_env();
    void enqueue(pgmp::v3::MsgTypeV3 type, const std::vector<uint8_t>& payload);
    void maybe_timeout(uint64_t now_ms);
    void emit_return_to_lobby(const std::string& lobby_map_path);

    MatchAuthority& authority_;
    WorldLink& world_link_;
    RoomModel& room_model_;
    std::deque<OutboundMsgV3> outbound_;
    std::deque<uint64_t> stale_input_buffer_;
    ResumeToken client_resume_token_{};
    std::string duel_map_path_;
    RecoveryPhase phase_ = RecoveryPhase::LobbyIdle;
    uint32_t match_id_ = 0;
    uint32_t epoch_ = 0;
    uint32_t connection_id_ = 0;
    uint32_t active_connection_id_ = 0;
    uint32_t next_request_id_ = 1;
    uint32_t next_abort_key_ = 1;
    uint64_t last_peer_heartbeat_ms_ = 0;
    uint64_t heartbeat_timeout_ms_ = kDefaultHeartbeatTimeoutMs;
    uint64_t stale_inputs_discarded_ = 0;
    PauseReason last_pause_reason_ = PauseReason::PeerTransportLost;
    AbortReason last_abort_reason_ = AbortReason::HostLeft;
    bool has_last_pause_reason_ = false;
    bool has_last_abort_reason_ = false;
    bool client_fresh_process_hint_ = false;
};

// Client-side recovery coordinator. Mirrors never execute rules or roll RNG;
// this coordinator only freezes them, rebuilds reconnect hellos from the stored
// token, and guarantees terminal host-drop returns to the pre-MP menu state.
class ClientRecoveryCoordinator {
public:
    ClientRecoveryCoordinator(MatchMirror& mirror,
                              WorldLink& world_link,
                              RoomModel& room_model);

    void on_hello_ack(const pgmp::v3::HelloAckV3& ack);
    void on_match_prepare(const pgmp::v3::MatchPrepareV3& msg);
    void on_match_prepare(const pgmp::v3::MatchPrepareV3& msg, const ResumeToken& resume_token);
    void set_resume_token(const ResumeToken& token) { resume_token_ = token; }
    bool on_pause(const pgmp::v3::PauseV3& msg);
    bool on_resume(const pgmp::v3::ResumeV3& msg);

    void on_transport_lost();
    pgmp::v3::HelloV3 build_reconnect_hello(const std::string& player_name, uint64_t nonce);
    void on_host_dropped_or_aborted(const std::string& reason);
    void on_match_abort(const pgmp::v3::MatchAbortV3& msg);
    void on_return_to_lobby(const pgmp::v3::ReturnToLobbyV3& msg, uint64_t now_ms);
    bool poll_lobby_ready(pgmp::v3::LobbyReadyV3& out);

    void set_restore_pre_session_sandbox_cb(std::function<void()> cb) {
        restore_pre_session_sandbox_cb = std::move(cb);
    }
    std::function<void()> restore_pre_session_sandbox_cb;

    RecoveryPhase phase() const { return phase_; }
    const ResumeToken& resume_token() const { return resume_token_; }
    bool has_resume_token() const { return !is_zero_resume_token(resume_token_); }
    uint32_t match_id() const { return match_id_; }
    uint8_t assigned_seat() const { return assigned_seat_; }
    bool input_enabled() const { return mirror_.input_enabled(); }
    bool has_last_pause_reason() const { return has_last_pause_reason_; }
    PauseReason last_pause_reason() const { return last_pause_reason_; }
    const std::string& last_host_abort_reason() const { return last_host_abort_reason_; }
    MatchMirror& mirror() { return mirror_; }
    const MatchMirror& mirror() const { return mirror_; }

private:
    void reset_mirror();
    void clear_match_metadata();

    MatchMirror& mirror_;
    WorldLink& world_link_;
    RoomModel& room_model_;
    ResumeToken resume_token_{};
    std::string duel_map_path_;
    std::string last_host_abort_reason_;
    RecoveryPhase phase_ = RecoveryPhase::LobbyIdle;
    PauseReason last_pause_reason_ = PauseReason::PeerTransportLost;
    uint32_t match_id_ = 0;
    uint32_t profile_hash_ = 0;
    uint32_t session_seed_hint_ = 0;
    uint8_t assigned_seat_ = static_cast<uint8_t>(SeatId::Client);
    bool has_last_pause_reason_ = false;
};

} // namespace pgmp::pvp
