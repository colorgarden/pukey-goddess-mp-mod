#pragma once

#include "../pgmpx/session.hpp"
#include "duel_rules.hpp"
#include "input_router.hpp"
#include "match_authority.hpp"
#include "match_mirror.hpp"
#include "native_stage_ue.hpp"
#include "room_model.hpp"
#include "room_presets.hpp"
#include "session_recovery.hpp"
#include "stage_api.hpp"
#include "stage_director.hpp"
#include "world_link.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace pgmp::pvp {

// Unified runtime bridge for the PGMP v3 PvP stack. The game thread owns
// authority/world mutation; the DX11/DX12 render thread only edits the room
// model through render_imgui_pvp_tab and reads frame snapshots via
// current_frame(). UI-emitted StageInputEvents cross threads through a
// mutex-protected queue drained by tick_game_thread().
class PvpRuntime {
public:
    PvpRuntime();
    ~PvpRuntime();
    PvpRuntime(const PvpRuntime&) = delete;
    PvpRuntime& operator=(const PvpRuntime&) = delete;

    static PvpRuntime& instance();

    bool initialize(uintptr_t module_base);
    void shutdown();

    void set_role(bool is_host);
    bool is_host() const;
    void configure_defaults(const std::string& player_name,
                            const std::string& host_ip,
                            uint16_t port);

    // PGMP v3 real loopback/LAN TCP session owned by this runtime.
    bool start_host_v3(uint16_t port, const std::string& player_name,
                       uint16_t* out_bound_port = nullptr);
    bool start_client_v3(const std::string& host_ip, uint16_t port,
                         const std::string& player_name);
    void stop_v3();
    bool is_v3_connected() const;
    bool is_v3_active() const;
    std::string v3_status_text() const;
    std::string v3_peer_name() const;
    bool request_resync();

    // Thread-safe deferred requests drained on the game thread.
    void request_start_host(uint16_t port, const std::string& player_name);
    void request_start_client(const std::string& host_ip, uint16_t port,
                              const std::string& player_name);
    void request_stop();

    bool send_lobby_invite(uint64_t now_ms);
    bool accept_lobby_invite(uint64_t now_ms);
    void set_sandbox_restore_callback(std::function<void()> cb);
    void set_log_callback(std::function<void(const std::string&)> cb);
    bool should_block_native_interact() const;

    RoomModel& room_model();
    const RoomModel& room_model() const;
    RoomPresetStore& preset_store() { return preset_store_; }
    const RoomPresetStore& preset_store() const { return preset_store_; }
    void set_preset_file_path(const std::string& path);

    bool start_local_pvp_preview_or_match(uint32_t match_id, uint64_t seed);
    void tick_game_thread(uint64_t now_ms);
    bool on_key_event(uint32_t vk_code, bool down);

    StageFrame current_frame() const;
    bool render_imgui_pvp_tab(bool is_host);
    bool render_imgui_duel_hud_overlay();

    pgmp::v3::RejectReasonV3 can_accept_client_in_lobby(bool has_connected_client = false);

    bool has_active_match() const;
    bool has_pending_incoming_invite() const;
    WorldLink* world_link();
    const WorldLink* world_link() const;
    MatchAuthority* authority();
    const MatchAuthority* authority() const;
    MatchMirror* mirror();
    const MatchMirror* mirror() const;
    HostRecoveryCoordinator* host_recovery();
    const HostRecoveryCoordinator* host_recovery() const;
    ClientRecoveryCoordinator* client_recovery();
    const ClientRecoveryCoordinator* client_recovery() const;
    NativeStageUe& native_stage_ue();
    const NativeStageUe& native_stage_ue() const;
    void drain_outbound(std::vector<OutboundMsgV3>& out);

private:
    SeatId seat_for_role() const;
    bool initialize_locked(uintptr_t module_base);
    void reset_state_locked();
    void apply_role_locked(bool is_host);
    bool prepare_stage_locked(StageMode mode, SeatId viewer);
    bool start_local_locked(uint32_t match_id, uint64_t seed);
    void rebuild_world_link_locked(bool enter_idle_lobby);
    void ensure_recovery_coordinators_locked(const ResumeToken& saved_client_token);
    void sync_world_link_settings_locked();
    void collect_outbound_locked();
    void update_frame_cache_locked(const StageFrame& frame);
    bool compute_aim_hit_remote_locked();

    // v3 session / transport helpers.
    void stop_v3_locked();
    bool start_host_v3_locked(uint16_t port, const std::string& player_name,
                              uint16_t* out_bound_port);
    bool start_client_v3_locked(const std::string& host_ip, uint16_t port,
                                const std::string& player_name);
    bool send_lobby_invite_locked(uint64_t now_ms);
    bool accept_lobby_invite_locked(uint64_t now_ms);
    void pump_v3_transport_locked(uint64_t now_ms);
    void close_v3_peer_socket_locked();
    void handle_v3_handshake_rejected_locked();
    void handle_v3_session_closed_locked(uint64_t now_ms);
    void on_v3_handshake_active_locked(uint64_t now_ms);
    void on_v3_message_locked(pgmp::v3::MsgTypeV3 type,
                              const pgmp::v3::DecodedFrameV3& frame);
    pgmp::v3::SessionConfigV3 build_host_session_config_locked();
    bool can_accept_v3_hello_locked(const pgmp::v3::HelloV3& hello);
    void start_host_match_locked(uint64_t now_ms);
    void apply_client_match_prepare_locked(const pgmp::v3::MatchPrepareV3& msg);
    void finish_client_match_return_locked();
    void discard_v3_outbound_locked();
    void flush_v3_outbound_locked();
    void queue_runtime_message_locked(pgmp::v3::MsgTypeV3 type,
                                      const std::vector<uint8_t>& payload);
    void send_avatar_state_locked();
    void send_lobby_enter_locked(uint64_t now_ms);
    void broadcast_room_settings_if_changed_locked();
    void tick_v3_client_travel_locked(uint64_t now_ms);
    void tick_v3_heartbeats_locked(uint64_t now_ms);
    void process_native_inputs_locked(uint64_t now_ms);
    void handle_host_stage_input_locked(const StageInputEvent& input,
                                        const DuelIntent& intent);
    void handle_client_stage_input_locked(const StageInputEvent& input);
    void handle_host_transition_locked(const TransitionResult& result);
    void sync_host_stage_from_authority_locked(const std::string& pause_reason = std::string());
    void sync_client_stage_from_mirror_locked();
    std::string build_v3_status_text_locked() const;
    void handle_pending_ui_actions_locked();
    void log_locked(const std::string& line) const;

    mutable std::mutex state_mtx_;
    mutable std::mutex frame_mtx_;
    mutable std::mutex input_mtx_;

    bool initialized_ = false;
    bool is_host_ = true;
    uintptr_t module_base_ = 0;

    RoomModel room_model_;
    RoomPresetStore preset_store_;
    DefaultEffectExecutor executor_;
    NativeStageUe native_stage_ue_;
    StageDirector stage_director_;
    InputRouter input_router_;
    std::unique_ptr<MatchAuthority> authority_;
    std::unique_ptr<MatchMirror> mirror_;
    std::unique_ptr<WorldLink> world_link_;
    std::unique_ptr<HostRecoveryCoordinator> host_recovery_;
    std::unique_ptr<ClientRecoveryCoordinator> client_recovery_;
    uint32_t world_link_settings_revision_ = 0;
    uint32_t world_link_profile_hash_ = 0;
    uint32_t last_sent_settings_revision_ = 0;
    uint32_t last_sent_profile_hash_ = 0;
    std::function<void()> sandbox_restore_callback_;

    StageFrame frame_cache_;
    std::vector<StageInputEvent> ui_inputs_;
    std::vector<OutboundMsgV3> outbound_queue_;

    bool key_e_down_ = false;
    bool key_enter_down_ = false;
    uint64_t last_now_ms_ = 0;

    bool pending_preview_start_ = false;
    uint32_t pending_preview_match_id_ = 1;
    uint64_t pending_preview_seed_ = 0;

    // PGMP v3 session/transport state.
    std::unique_ptr<pgmp::v3::SessionV3> session_;
    std::unique_ptr<pgmp::v3::SocketByteTransport> transport_;
    NativeSocket listen_socket_ = kInvalidSocket;
    NativeSocket client_socket_ = kInvalidSocket;
    bool v3_host_mode_ = false;
    bool v3_client_mode_ = false;
    bool v3_running_ = false;
    bool peer_connected_ = false;
    bool handshake_completed_ = false;
    bool v3_resuming_connection_ = false;
    bool match_session_active_ = false;
    uint16_t bound_port_ = 0;
    uint16_t host_port_ = 0;
    std::string host_ip_;
    std::string player_name_;
    std::string lobby_map_path_;
    std::string client_duel_map_path_;
    uint32_t client_match_id_ = 0;
    uint32_t client_epoch_ = 1;
    uint8_t client_assigned_seat_ = 1;
    uint32_t current_connection_id_ = 0;
    uint32_t next_connection_id_ = 1;
    uint32_t next_client_idempotency_ = 1;
    uint64_t next_client_cast_key_ = 1;
    uint64_t next_client_nonce_ = 0x53534D5056504E43ull;
    uint64_t last_recv_ms_ = 0;
    uint64_t last_heartbeat_sent_ms_ = 0;
    uint64_t match_seed_counter_ = 0;
    ResumeToken planned_resume_token_{};
    ResumeToken last_hello_resume_token_{};
    AvatarSpec remote_avatar_spec_{};
    TravelState last_logged_travel_state_ = TravelState::Idle;
    std::string last_logged_travel_error_;
    bool presence_error_logged_ = false;
    bool pending_open_level_logged_ = false;
    std::function<void(const std::string&)> log_callback_;

    // Deferred UI actions (set while holding state_mtx_ in render_imgui_pvp_tab).
    bool pending_v3_start_host_ = false;
    bool pending_v3_start_client_ = false;
    bool pending_v3_stop_ = false;
    int ui_port_ = 0;
    char ui_host_ip_[64]{};
    char ui_player_name_[64]{};
};

} // namespace pgmp::pvp
