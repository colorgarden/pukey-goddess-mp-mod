// allow: SIZE_OK — single runtime bridge uniting the PGMP v3 PvP stack
#include "pvp_runtime.hpp"

#include "../config.hpp"
#include "duel_hud.hpp"
#include "room_ui.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #include <winsock2.h>
  #include <ws2tcpip.h>
#else
  #include <arpa/inet.h>
  #include <netinet/in.h>
  #include <sys/socket.h>
#endif

#if defined(_WIN32) || defined(PGMP_ENABLE_IMGUI_PVP_RUNTIME) || \
    defined(PGMP_ENABLE_IMGUI_ROOM_UI) || defined(PGMP_ENABLE_IMGUI_DUEL_HUD)
#define PGMP_PVP_RUNTIME_HAS_IMGUI 1
#include "imgui.h"
#else
#define PGMP_PVP_RUNTIME_HAS_IMGUI 0
#endif

namespace pgmp::pvp {

namespace {

constexpr uint32_t kVkE = 0x45u;
constexpr uint32_t kVkEnter = 0x0Du;
constexpr uint32_t kPreviewMatchId = 1u;
constexpr uint64_t kPreviewSeed = 0xC0FFEEULL;
constexpr uint32_t kPlannedMatchId = 1u;
constexpr uint64_t kPlannedMatchSeed = 1ull;
constexpr uint64_t kResumeSalt = 0x5A17C0DE12345678ull;
constexpr const char* kDefaultLobbyMapPath =
    "/Game/Bacchus/Maps/Sandbox/MainGame/LV_Sandbox_MainGame";
constexpr const char* kDefaultDuelMapPath =
    "/Game/Bacchus/Maps/Sandbox/MainGame/LV_Sandbox_MainGame";
constexpr uint64_t kHeartbeatIntervalMs = 250;

uint16_t bound_port_of(NativeSocket sock) {
#ifdef _WIN32
    SOCKET os = static_cast<SOCKET>(sock);
    int len = static_cast<int>(sizeof(sockaddr_in));
#else
    int os = static_cast<int>(sock);
    socklen_t len = static_cast<socklen_t>(sizeof(sockaddr_in));
#endif
    sockaddr_in addr{};
    if (::getsockname(os, reinterpret_cast<sockaddr*>(&addr), &len) != 0) {
        return 0;
    }
    return ntohs(addr.sin_port);
}

uint32_t option_id_for_intent(const DuelIntent& intent) {
    switch (intent.kind) {
        case DuelIntentKind::AcceptDish:
            return 0u;
        case DuelIntentKind::RerollDish:
            return 1u;
        case DuelIntentKind::PlayCard:
            return static_cast<uint32_t>(intent.arg0);
        case DuelIntentKind::PassCardPhase:
            return 0u;
        case DuelIntentKind::CommitGlassPick:
            return static_cast<uint32_t>(intent.arg0);
        case DuelIntentKind::AcceptRuleProposal:
            return 0u;
        case DuelIntentKind::RerollRuleProposal:
            return 1u;
        case DuelIntentKind::CastPaidFamRule:
            return static_cast<uint32_t>(intent.arg0);
        case DuelIntentKind::AbortMatch:
            return 0u;
    }
    return 0u;
}

std::vector<DuelEvent> decode_duel_events(const pgmp::v3::DuelEventsV3& msg) {
    std::vector<DuelEvent> events;
    events.reserve(msg.events.size());
    for (const pgmp::v3::DuelEventEntryV3& entry : msg.events) {
        DuelEvent ev;
        ev.event_id = entry.event_id;
        ev.revision = msg.env.revision;
        ev.kind = entry.kind;
        ev.actor_seat = static_cast<SeatId>(entry.actor_seat);
        ev.target_seat = static_cast<SeatId>(entry.target_seat);
        ev.arg0 = entry.arg0;
        ev.arg1 = entry.arg1;
        ev.arg2 = entry.arg2;
        events.push_back(ev);
    }
    return events;
}

const char* recovery_phase_label(RecoveryPhase phase) {
    switch (phase) {
        case RecoveryPhase::LobbyIdle:
            return "LobbyIdle";
        case RecoveryPhase::MatchActive:
            return "MatchActive";
        case RecoveryPhase::PausedForReconnect:
            return "PausedForReconnect";
        case RecoveryPhase::AwaitingReconnectAck:
            return "AwaitingReconnectAck";
        case RecoveryPhase::ReturningToLobby:
            return "ReturningToLobby";
        case RecoveryPhase::ClientReturnedToMenu:
            return "ClientReturnedToMenu";
    }
    return "Unknown";
}

uint32_t parse_match_id_number(const std::string& raw) {
    if (raw.empty()) {
        return 0;
    }
    char* end = nullptr;
    const unsigned long value = std::strtoul(raw.c_str(), &end, 10);
    if (end != nullptr && *end == '\0' && end != raw.c_str()) {
        return static_cast<uint32_t>(value);
    }
    return 0;
}

const char* travel_state_label(TravelState state) {
    switch (state) {
        case TravelState::Idle:
            return "Idle";
        case TravelState::TravelRequested:
            return "TravelRequested";
        case TravelState::LoadingMap:
            return "LoadingMap";
        case TravelState::AwaitingWorldReady:
            return "AwaitingWorldReady";
        case TravelState::Ready:
            return "Ready";
        case TravelState::Failed:
            return "Failed";
    }
    return "Unknown";
}

const char* reject_reason_label(pgmp::v3::RejectReasonV3 reason) {
    switch (reason) {
        case pgmp::v3::RejectReasonV3::None:
            return "None";
        case pgmp::v3::RejectReasonV3::VersionMismatch:
            return "VersionMismatch";
        case pgmp::v3::RejectReasonV3::BuildMismatch:
            return "BuildMismatch";
        case pgmp::v3::RejectReasonV3::MissingCapability:
            return "MissingCapability";
        case pgmp::v3::RejectReasonV3::HostNotInLobby:
            return "HostNotInLobby";
        case pgmp::v3::RejectReasonV3::RoomFull:
            return "RoomFull";
        case pgmp::v3::RejectReasonV3::InvalidResumeToken:
            return "InvalidResumeToken";
    }
    return "Unknown";
}

} // namespace

PvpRuntime& PvpRuntime::instance() {
    static PvpRuntime runtime;
    return runtime;
}

PvpRuntime::PvpRuntime()
    : stage_director_(&native_stage_ue_, SeatId::Host) {
    input_router_.attach_fence(&stage_director_.fence());
    std::snprintf(ui_host_ip_, sizeof(ui_host_ip_), "%s", "127.0.0.1");
    std::snprintf(ui_player_name_, sizeof(ui_player_name_), "%s", "Player");
    ui_port_ = 27420;
    lobby_map_path_ = kDefaultLobbyMapPath;
    planned_resume_token_ =
        generate_resume_token(kPlannedMatchId, 1u, SeatId::Client, kResumeSalt);
}

PvpRuntime::~PvpRuntime() {
    stop_v3();
}

SeatId PvpRuntime::seat_for_role() const {
    return is_host_ ? SeatId::Host : SeatId::Client;
}

void PvpRuntime::reset_state_locked() {
    session_.reset();
    transport_.reset();
    if (listen_socket_ != kInvalidSocket) {
        close_native_socket(listen_socket_);
        listen_socket_ = kInvalidSocket;
    }
    if (client_socket_ != kInvalidSocket) {
        close_native_socket(client_socket_);
        client_socket_ = kInvalidSocket;
    }
    v3_host_mode_ = false;
    v3_client_mode_ = false;
    v3_running_ = false;
    peer_connected_ = false;
    handshake_completed_ = false;
    v3_resuming_connection_ = false;
    match_session_active_ = false;
    bound_port_ = 0;
    host_port_ = 0;
    host_ip_.clear();
    player_name_.clear();
    client_duel_map_path_.clear();
    client_match_id_ = 0;
    client_epoch_ = 1;
    client_assigned_seat_ = static_cast<uint8_t>(SeatId::Client);
    current_connection_id_ = 0;
    last_recv_ms_ = 0;
    last_heartbeat_sent_ms_ = 0;
    last_hello_resume_token_.fill(0);
    remote_avatar_spec_ = AvatarSpec{};
    last_logged_travel_state_ = TravelState::Idle;
    last_logged_travel_error_.clear();
    presence_error_logged_ = false;
    pending_open_level_logged_ = false;
    pending_v3_start_host_ = false;
    pending_v3_start_client_ = false;
    pending_v3_stop_ = false;

    stage_director_.teardown();
    host_recovery_.reset();
    client_recovery_.reset();
    world_link_.reset();
    authority_.reset();
    mirror_.reset();
    outbound_queue_.clear();
    {
        std::lock_guard<std::mutex> lock(input_mtx_);
        ui_inputs_.clear();
    }
    {
        std::lock_guard<std::mutex> lock(frame_mtx_);
        frame_cache_ = StageFrame{};
    }
    room_model_ = RoomModel();
    initialized_ = false;
    module_base_ = 0;
    world_link_settings_revision_ = 0;
    world_link_profile_hash_ = 0;
    last_sent_settings_revision_ = 0;
    last_sent_profile_hash_ = 0;
    key_e_down_ = false;
    key_enter_down_ = false;
    last_now_ms_ = 0;
    pending_preview_start_ = false;
    pending_preview_match_id_ = kPreviewMatchId;
    pending_preview_seed_ = kPreviewSeed;
    input_router_.reset();
    stage_director_.set_viewer_seat(SeatId::Host);
}

bool PvpRuntime::initialize_locked(uintptr_t module_base) {
    const bool keep_host = is_host_;
    reset_state_locked();
    is_host_ = keep_host;
    module_base_ = module_base;
    native_stage_ue_.set_module_base(module_base);
    const SeatId viewer = seat_for_role();
    stage_director_.set_viewer_seat(viewer);
    input_router_.attach_fence(&stage_director_.fence());
    authority_ = std::make_unique<MatchAuthority>();
    mirror_ = std::make_unique<MatchMirror>(viewer);
    initialized_ = true;
    lobby_map_path_ = kDefaultLobbyMapPath;
    planned_resume_token_ =
        generate_resume_token(kPlannedMatchId, 1u, SeatId::Client, kResumeSalt);
    rebuild_world_link_locked(false);
    return true;
}

bool PvpRuntime::initialize(uintptr_t module_base) {
    std::lock_guard<std::mutex> lock(state_mtx_);
    return initialize_locked(module_base);
}

void PvpRuntime::shutdown() {
    std::lock_guard<std::mutex> lock(state_mtx_);
    reset_state_locked();
    is_host_ = true;
}

void PvpRuntime::apply_role_locked(bool is_host) {
    if (is_host_ == is_host) {
        const SeatId viewer = seat_for_role();
        stage_director_.set_viewer_seat(viewer);
        if (mirror_) {
            mirror_->set_local_seat(viewer);
        }
        return;
    }
    is_host_ = is_host;
    const SeatId viewer = seat_for_role();
    stage_director_.set_viewer_seat(viewer);
    if (mirror_) {
        mirror_->set_local_seat(viewer);
    }
    input_router_.reset();
    if (initialized_ && authority_ && mirror_) {
        const bool was_idle = world_link_ && world_link_->in_idle_lobby();
        rebuild_world_link_locked(was_idle);
    }
}

void PvpRuntime::set_role(bool is_host) {
    std::lock_guard<std::mutex> lock(state_mtx_);
    if (is_host_ == is_host) {
        return;
    }
    is_host_ = is_host;
    const SeatId viewer = seat_for_role();
    stage_director_.set_viewer_seat(viewer);
    if (mirror_) {
        mirror_->set_local_seat(viewer);
    }
    input_router_.reset();
    if (!initialized_) {
        return;
    }
    const bool was_idle = world_link_ && world_link_->in_idle_lobby();
    rebuild_world_link_locked(was_idle);
    if (authority_ && authority_->initialized()) {
        const StageMode mode = to_stage_mode(authority_->state().mode);
        if (prepare_stage_locked(mode, viewer) &&
            stage_director_.sync_state(authority_->state(), &executor_)) {
            update_frame_cache_locked(stage_director_.last_frame());
        } else {
            update_frame_cache_locked(
                project_stage_frame(authority_->state(), viewer, &executor_));
        }
    }
}

bool PvpRuntime::is_host() const {
    std::lock_guard<std::mutex> lock(state_mtx_);
    return is_host_;
}

void PvpRuntime::configure_defaults(const std::string& player_name,
                                    const std::string& host_ip,
                                    uint16_t port) {
    std::lock_guard<std::mutex> lock(state_mtx_);
    if (!player_name.empty()) {
        std::snprintf(ui_player_name_, sizeof(ui_player_name_), "%s", player_name.c_str());
    }
    if (!host_ip.empty() && host_ip != "0.0.0.0") {
        std::snprintf(ui_host_ip_, sizeof(ui_host_ip_), "%s", host_ip.c_str());
    }
    if (port != 0u) {
        ui_port_ = static_cast<int>(port);
    }
}

RoomModel& PvpRuntime::room_model() {
    return room_model_;
}

const RoomModel& PvpRuntime::room_model() const {
    return room_model_;
}

void PvpRuntime::set_preset_file_path(const std::string& path) {
    std::lock_guard<std::mutex> lock(state_mtx_);
    preset_store_.set_file_path(path);
    if (!path.empty()) {
        (void)preset_store_.load(nullptr);
    }
}

bool PvpRuntime::prepare_stage_locked(StageMode mode, SeatId viewer) {
    stage_director_.set_viewer_seat(viewer);
    stage_director_.teardown();
    if (!stage_director_.prepare(mode)) {
        return false;
    }
    if (!stage_director_.bind()) {
        stage_director_.teardown();
        return false;
    }
    return true;
}

bool PvpRuntime::start_local_locked(uint32_t match_id, uint64_t seed) {
    if (!initialized_) {
        return false;
    }
    const PvpMode mode = room_model_.mode();
    const FairProfile profile = room_model_.profile();
    const SeatId viewer = seat_for_role();
    auto fresh = std::make_unique<MatchAuthority>();
    if (!fresh->start_match(match_id, seed, mode, profile)) {
        return false;
    }
    if (!prepare_stage_locked(to_stage_mode(mode), viewer)) {
        authority_.reset();
        update_frame_cache_locked(StageFrame{});
        return false;
    }
    authority_ = std::move(fresh);
    room_model_.lock_for_match();
    input_router_.reset();
    if (stage_director_.sync_state(authority_->state(), &executor_)) {
        update_frame_cache_locked(stage_director_.last_frame());
    } else {
        update_frame_cache_locked(
            project_stage_frame(authority_->state(), viewer, &executor_));
    }
    collect_outbound_locked();
    return true;
}

bool PvpRuntime::start_local_pvp_preview_or_match(uint32_t match_id, uint64_t seed) {
    std::lock_guard<std::mutex> lock(state_mtx_);
    return start_local_locked(match_id, seed);
}

void PvpRuntime::ensure_recovery_coordinators_locked(const ResumeToken& saved_client_token) {
    if (!authority_ || !mirror_ || !world_link_) {
        host_recovery_.reset();
        client_recovery_.reset();
        return;
    }
    host_recovery_ =
        std::make_unique<HostRecoveryCoordinator>(*authority_, *world_link_, room_model_);
    client_recovery_ =
        std::make_unique<ClientRecoveryCoordinator>(*mirror_, *world_link_, room_model_);
    if (!is_zero_resume_token(saved_client_token)) {
        client_recovery_->set_resume_token(saved_client_token);
    }
    client_recovery_->set_restore_pre_session_sandbox_cb([this]() {
        std::function<void()> cb = sandbox_restore_callback_;
        if (cb) {
            cb();
        }
    });
}

void PvpRuntime::rebuild_world_link_locked(bool enter_idle_lobby) {
    ResumeToken saved_client_token{};
    if (client_recovery_) {
        saved_client_token = client_recovery_->resume_token();
    }
    WorldLinkConfig config;
    config.role = is_host_ ? WorldRole::Host : WorldRole::Client;
    config.local_seat = is_host_ ? 0u : 1u;
    config.settings_revision = room_model_.settings_revision();
    config.profile_hash = room_model_.profile_hash();
    config.invite_timeout_ms = room_model_.config().invite_timeout_ms;
    world_link_ = std::make_unique<WorldLink>(config, native_stage_ue_, native_stage_ue_);
    world_link_settings_revision_ = config.settings_revision;
    world_link_profile_hash_ = config.profile_hash;
    if (enter_idle_lobby) {
        world_link_->enter_idle_lobby();
    }
    ensure_recovery_coordinators_locked(saved_client_token);
}

void PvpRuntime::sync_world_link_settings_locked() {
    if (!world_link_) {
        rebuild_world_link_locked(false);
        return;
    }
    if (room_model_.lock_state() == RoomLockState::LockedByMatch) {
        return;
    }
    const uint32_t revision = room_model_.settings_revision();
    const uint32_t profile_hash = room_model_.profile_hash();
    if (revision == world_link_settings_revision_ &&
        profile_hash == world_link_profile_hash_) {
        return;
    }
    const bool was_idle = world_link_->in_idle_lobby();
    if (world_link_->invites().is_pending()) {
        (void)world_link_->invites().cancel_on_settings_change();
    }
    rebuild_world_link_locked(was_idle);
}

void PvpRuntime::collect_outbound_locked() {
    if (!authority_) {
        return;
    }
    authority_->drain_outbound(outbound_queue_);
}

void PvpRuntime::update_frame_cache_locked(const StageFrame& frame) {
    std::lock_guard<std::mutex> lock(frame_mtx_);
    frame_cache_ = frame;
}

void PvpRuntime::queue_runtime_message_locked(pgmp::v3::MsgTypeV3 type,
                                              const std::vector<uint8_t>& payload) {
    if (payload.empty()) {
        return;
    }
    outbound_queue_.push_back(OutboundMsgV3{type, payload});
}

void PvpRuntime::discard_v3_outbound_locked() {
    std::vector<OutboundMsgV3> dump;
    if (authority_) {
        authority_->drain_outbound(dump);
    }
    if (host_recovery_) {
        host_recovery_->drain_outbound(dump);
    }
    std::vector<MirrorOutboundMsgV3> mirror_dump;
    if (mirror_) {
        mirror_->drain_outbound(mirror_dump);
    }
    outbound_queue_.clear();
}

void PvpRuntime::close_v3_peer_socket_locked() {
    session_.reset();
    transport_.reset();
    if (client_socket_ != kInvalidSocket) {
        close_native_socket(client_socket_);
        client_socket_ = kInvalidSocket;
    }
    peer_connected_ = false;
    handshake_completed_ = false;
    v3_resuming_connection_ = false;
}

void PvpRuntime::stop_v3_locked() {
    session_.reset();
    transport_.reset();
    if (listen_socket_ != kInvalidSocket) {
        close_native_socket(listen_socket_);
        listen_socket_ = kInvalidSocket;
    }
    if (client_socket_ != kInvalidSocket) {
        close_native_socket(client_socket_);
        client_socket_ = kInvalidSocket;
    }
    discard_v3_outbound_locked();
    v3_host_mode_ = false;
    v3_client_mode_ = false;
    v3_running_ = false;
    peer_connected_ = false;
    handshake_completed_ = false;
    v3_resuming_connection_ = false;
    match_session_active_ = false;
    bound_port_ = 0;
    current_connection_id_ = 0;
    last_recv_ms_ = 0;
    last_heartbeat_sent_ms_ = 0;
    last_sent_settings_revision_ = 0;
    last_sent_profile_hash_ = 0;
    last_hello_resume_token_.fill(0);
    last_logged_travel_state_ = TravelState::Idle;
    last_logged_travel_error_.clear();
    presence_error_logged_ = false;
    pending_open_level_logged_ = false;

    stage_director_.teardown();
    input_router_.reset();
    update_frame_cache_locked(StageFrame{});
    room_model_.unlock_to_lobby();
    if (world_link_) {
        world_link_->on_world_unloading();
    }
    if (initialized_ && mirror_) {
        authority_ = std::make_unique<MatchAuthority>();
        mirror_ = std::make_unique<MatchMirror>(seat_for_role());
        rebuild_world_link_locked(false);
    }
}

void PvpRuntime::stop_v3() {
    std::lock_guard<std::mutex> lock(state_mtx_);
    stop_v3_locked();
}

bool PvpRuntime::start_host_v3_locked(uint16_t port, const std::string& player_name,
                                      uint16_t* out_bound_port) {
    if (!initialized_) {
        (void)initialize_locked(0);
    }
    apply_role_locked(true);
    stop_v3_locked();
    player_name_ = player_name;
    lobby_map_path_ = kDefaultLobbyMapPath;
    planned_resume_token_ =
        generate_resume_token(kPlannedMatchId, 1u, SeatId::Client, kResumeSalt);
    remote_avatar_spec_ = AvatarSpec{};
    native_stage_ue_.set_world_state_for_recording(lobby_map_path_, true, false);
    if (world_link_) {
        world_link_->enter_idle_lobby();
        world_link_->set_remote_lobby_ready(false);
    }
    NativeSocket listen_sock = kInvalidSocket;
    std::string error;
    if (!bind_and_listen_tcp(port, listen_sock, &error)) {
        log_locked("[PVP] v3 host listen failed on 0.0.0.0:" + std::to_string(port) +
                   (error.empty() ? std::string() : " (" + error + ")"));
        return false;
    }
    listen_socket_ = listen_sock;
    const uint16_t bound = bound_port_of(listen_socket_);
    if (bound == 0) {
        close_native_socket(listen_socket_);
        listen_socket_ = kInvalidSocket;
        log_locked("[PVP] v3 host listen failed: cannot query bound port");
        return false;
    }
    bound_port_ = bound;
    log_locked("[PVP] v3 host listening on 0.0.0.0:" + std::to_string(bound));
    v3_host_mode_ = true;
    v3_client_mode_ = false;
    v3_running_ = true;
    peer_connected_ = false;
    handshake_completed_ = false;
    v3_resuming_connection_ = false;
    match_session_active_ = false;
    last_sent_settings_revision_ = 0;
    last_sent_profile_hash_ = 0;
    if (out_bound_port != nullptr) {
        *out_bound_port = bound;
    }
    return true;
}

bool PvpRuntime::start_host_v3(uint16_t port, const std::string& player_name,
                               uint16_t* out_bound_port) {
    std::lock_guard<std::mutex> lock(state_mtx_);
    return start_host_v3_locked(port, player_name, out_bound_port);
}

bool PvpRuntime::start_client_v3_locked(const std::string& host_ip, uint16_t port,
                                        const std::string& player_name) {
    if (!initialized_) {
        (void)initialize_locked(0);
    }
    std::string target_host = trim_str(host_ip);
    uint16_t target_port = port;
    (void)parse_host_port(target_host, target_port);
    const bool resuming =
        client_recovery_ && client_recovery_->has_resume_token() && match_session_active_ &&
        (client_recovery_->phase() == RecoveryPhase::MatchActive ||
         client_recovery_->phase() == RecoveryPhase::PausedForReconnect ||
         client_recovery_->phase() == RecoveryPhase::AwaitingReconnectAck);
    if (is_host_) {
        apply_role_locked(false);
    }
    if (!resuming) {
        stop_v3_locked();
        remote_avatar_spec_ = AvatarSpec{};
    } else {
        close_v3_peer_socket_locked();
        discard_v3_outbound_locked();
    }

    const uint64_t nonce = next_client_nonce_++;
    pgmp::v3::SessionConfigV3 cfg;
    cfg.role = pgmp::v3::RoleV3::Client;
    cfg.player_name = player_name;
    cfg.capabilities = pgmp::v3::kCapRequiredAll;
    cfg.required_capabilities = pgmp::v3::kCapRequiredAll;
    cfg.min_version = pgmp::v3::kProtocolVersion;
    cfg.max_version = pgmp::v3::kProtocolVersion;
    cfg.game_build = pgmp::v3::kGameBuildSig;
    cfg.client_nonce = nonce;
    if (resuming && client_recovery_) {
        const pgmp::v3::HelloV3 hello =
            client_recovery_->build_reconnect_hello(player_name, nonce);
        cfg.resume_token = hello.resume_token;
    }

    std::atomic<bool> running{true};
    std::string error;
    NativeSocket sock = connect_tcp(target_host, target_port, 2000, running, &error);
    if (sock == kInvalidSocket) {
        log_locked("[PVP] v3 client connect failed " + target_host + ":" +
                   std::to_string(target_port) +
                   (error.empty() ? std::string() : " (" + error + ")"));
        return false;
    }
    log_locked("[PVP] v3 client TCP connected to " + target_host + ":" +
               std::to_string(target_port) + ", handshaking...");
    client_socket_ = sock;
    transport_ = std::make_unique<pgmp::v3::SocketByteTransport>(sock);
    session_ = std::make_unique<pgmp::v3::SessionV3>(std::move(cfg), transport_.get());
    session_->set_message_callback([this](pgmp::v3::MsgTypeV3 type,
                                          const pgmp::v3::DecodedFrameV3& frame) {
        on_v3_message_locked(type, frame);
    });
    if (!session_->begin()) {
        close_v3_peer_socket_locked();
        return false;
    }
    v3_host_mode_ = false;
    v3_client_mode_ = true;
    v3_running_ = true;
    peer_connected_ = true;
    handshake_completed_ = false;
    v3_resuming_connection_ = resuming;
    host_ip_ = target_host;
    host_port_ = target_port;
    player_name_ = player_name;
    last_recv_ms_ = last_now_ms_;
    last_heartbeat_sent_ms_ = last_now_ms_;
    return true;
}

bool PvpRuntime::start_client_v3(const std::string& host_ip, uint16_t port,
                                 const std::string& player_name) {
    std::lock_guard<std::mutex> lock(state_mtx_);
    return start_client_v3_locked(host_ip, port, player_name);
}

bool PvpRuntime::is_v3_connected() const {
    std::lock_guard<std::mutex> lock(state_mtx_);
    return session_ && session_->state() == pgmp::v3::SessionStateV3::Active &&
           handshake_completed_;
}

bool PvpRuntime::is_v3_active() const {
    std::lock_guard<std::mutex> lock(state_mtx_);
    return v3_host_mode_ || v3_client_mode_;
}

std::string PvpRuntime::v3_peer_name() const {
    std::lock_guard<std::mutex> lock(state_mtx_);
    return session_ ? session_->peer_name() : std::string();
}

void PvpRuntime::request_start_host(uint16_t port, const std::string& player_name) {
    std::lock_guard<std::mutex> lock(state_mtx_);
    std::snprintf(ui_player_name_, sizeof(ui_player_name_), "%s", player_name.c_str());
    ui_port_ = static_cast<int>(port);
    pending_v3_start_host_ = true;
    pending_v3_start_client_ = false;
}

void PvpRuntime::request_start_client(const std::string& host_ip, uint16_t port,
                                      const std::string& player_name) {
    std::lock_guard<std::mutex> lock(state_mtx_);
    if (!host_ip.empty()) {
        std::snprintf(ui_host_ip_, sizeof(ui_host_ip_), "%s", host_ip.c_str());
    }
    std::snprintf(ui_player_name_, sizeof(ui_player_name_), "%s", player_name.c_str());
    ui_port_ = static_cast<int>(port);
    pending_v3_start_client_ = true;
    pending_v3_start_host_ = false;
}

void PvpRuntime::request_stop() {
    std::lock_guard<std::mutex> lock(state_mtx_);
    pending_v3_stop_ = true;
    pending_v3_start_host_ = false;
    pending_v3_start_client_ = false;
}

bool PvpRuntime::request_resync() {
    std::lock_guard<std::mutex> lock(state_mtx_);
    if (!session_ || session_->state() != pgmp::v3::SessionStateV3::Active ||
        !handshake_completed_) {
        return false;
    }
    if (is_host_) {
        if (!authority_ || !authority_->initialized()) {
            return false;
        }
        pgmp::v3::ResyncRequestV3 req;
        req.env.match_id = authority_->match_id();
        req.env.epoch = authority_->epoch();
        req.env.revision = static_cast<uint32_t>(authority_->state().revision);
        req.last_good_revision = static_cast<uint32_t>(authority_->state().revision);
        req.reason = 2;
        authority_->handle_resync_request(req);
        collect_outbound_locked();
        return true;
    }
    if (!mirror_ || !mirror_->has_state()) {
        return false;
    }
    mirror_->request_resync(2);
    return true;
}

std::string PvpRuntime::build_v3_status_text_locked() const {
    if (!v3_host_mode_ && !v3_client_mode_) {
        return "PGMP v3: 未启动";
    }
    const bool connected = session_ &&
                           session_->state() == pgmp::v3::SessionStateV3::Active &&
                           handshake_completed_;
    std::string text;
    if (v3_host_mode_) {
        text = "PGMP v3 房主: ";
        text += connected ? "已连接" : "监听中";
    } else {
        text = "PGMP v3 客机: ";
        text += connected ? "已连接" : "未连接";
    }
    if (session_) {
        switch (session_->state()) {
            case pgmp::v3::SessionStateV3::Idle:
                text += " [Idle]";
                break;
            case pgmp::v3::SessionStateV3::Handshaking:
                text += " [手握手]";
                break;
            case pgmp::v3::SessionStateV3::Active:
                text += " [Active]";
                if (!session_->peer_name().empty()) {
                    text += " 对端=" + session_->peer_name();
                }
                break;
            case pgmp::v3::SessionStateV3::Closed:
                text += " [已断开]";
                break;
            case pgmp::v3::SessionStateV3::Rejected:
                text += " [已拒绝]";
                break;
        }
    }
    if (v3_host_mode_) {
        text += " 端口=" + std::to_string(bound_port_);
        if (host_recovery_) {
            text += " 阶段=";
            text += recovery_phase_label(host_recovery_->phase());
        }
    } else {
        text += " " + host_ip_ + ":" + std::to_string(host_port_);
        if (client_recovery_) {
            text += " 阶段=";
            text += recovery_phase_label(client_recovery_->phase());
        }
        if (world_link_) {
            const TravelState travel_state = world_link_->travel().state();
            text += " 传送=";
            text += travel_state_label(travel_state);
            if (travel_state == TravelState::Failed &&
                !world_link_->travel().last_error().empty()) {
                text += "(" + world_link_->travel().last_error() + ")";
            }
        }
    }
    if (mirror_ && mirror_->has_state()) {
        text += " rev=" + std::to_string(mirror_->revision());
    } else if (authority_ && authority_->initialized()) {
        text += " rev=" + std::to_string(authority_->state().revision);
    }
    return text;
}

std::string PvpRuntime::v3_status_text() const {
    std::lock_guard<std::mutex> lock(state_mtx_);
    return build_v3_status_text_locked();
}

pgmp::v3::SessionConfigV3 PvpRuntime::build_host_session_config_locked() {
    pgmp::v3::SessionConfigV3 cfg;
    cfg.role = pgmp::v3::RoleV3::Host;
    cfg.player_name = player_name_;
    cfg.capabilities = pgmp::v3::kCapRequiredAll;
    cfg.required_capabilities = pgmp::v3::kCapRequiredAll;
    cfg.min_version = pgmp::v3::kProtocolVersion;
    cfg.max_version = pgmp::v3::kProtocolVersion;
    cfg.game_build = pgmp::v3::kGameBuildSig;
    cfg.host_epoch = 1;
    if (host_recovery_) {
        host_recovery_->bind_session_config(cfg);
        if (is_zero_resume_token(cfg.host_issued_resume_token)) {
            cfg.host_issued_resume_token = planned_resume_token_;
        }
    } else {
        cfg.host_issued_resume_token = planned_resume_token_;
    }
    cfg.can_accept_client = [this](const pgmp::v3::HelloV3& hello) {
        return can_accept_v3_hello_locked(hello);
    };
    return cfg;
}

bool PvpRuntime::can_accept_v3_hello_locked(const pgmp::v3::HelloV3& hello) {
    if (!is_zero_resume_token(hello.resume_token)) {
        if (!host_recovery_ ||
            host_recovery_->phase() != RecoveryPhase::PausedForReconnect) {
            return false;
        }
        pgmp::v3::RejectReasonV3 reject = pgmp::v3::RejectReasonV3::None;
        if (!host_recovery_->authenticate_reconnect(hello, current_connection_id_, &reject)) {
            return false;
        }
        v3_resuming_connection_ = true;
        return true;
    }
    if (host_recovery_ &&
        (host_recovery_->phase() == RecoveryPhase::PausedForReconnect ||
         host_recovery_->phase() == RecoveryPhase::AwaitingReconnectAck)) {
        return false;
    }
    if (!world_link_) {
        return false;
    }
    return world_link_->can_accept_client(false) == pgmp::v3::RejectReasonV3::None;
}

void PvpRuntime::send_lobby_enter_locked(uint64_t now_ms) {
    (void)now_ms;
    pgmp::v3::LobbyEnterV3 enter;
    enter.map_path = lobby_map_path_.empty() ? std::string(kDefaultLobbyMapPath)
                                             : lobby_map_path_;
    enter.guest_variant = 0;
    Vec3 location;
    Rotator rotation;
    if (native_stage_ue_.sample_player_view(location, rotation)) {
        enter.host_x = static_cast<float>(location.x);
        enter.host_y = static_cast<float>(location.y);
        enter.host_z = static_cast<float>(location.z);
        enter.host_yaw = static_cast<float>(rotation.yaw);
    }
    enter.settings = to_room_settings_v3(room_model_.config());
    queue_runtime_message_locked(pgmp::v3::MsgTypeV3::LobbyEnter,
                                 pgmp::v3::encode_payload(enter));
}

void PvpRuntime::send_avatar_state_locked() {
    pgmp::v3::AvatarStateV3 msg;
    msg.seat = is_host_ ? 0u : 1u;
    msg.flipbook_id = 0;
    msg.tint_rgba = is_host_ ? kHostTintRgba : kClientTintRgba;
    msg.display_name = player_name_;
    queue_runtime_message_locked(pgmp::v3::MsgTypeV3::AvatarState,
                                 pgmp::v3::encode_payload(msg));
}

void PvpRuntime::broadcast_room_settings_if_changed_locked() {
    if (!is_host_ || !v3_host_mode_ || !session_ ||
        session_->state() != pgmp::v3::SessionStateV3::Active || !handshake_completed_) {
        return;
    }
    const uint32_t revision = room_model_.settings_revision();
    const uint32_t profile_hash = room_model_.profile_hash();
    if (revision == last_sent_settings_revision_ &&
        profile_hash == last_sent_profile_hash_) {
        return;
    }
    const pgmp::v3::RoomSettingsV3 msg = to_room_settings_v3(room_model_.config());
    queue_runtime_message_locked(pgmp::v3::MsgTypeV3::RoomSettings,
                                 pgmp::v3::encode_payload(msg));
    last_sent_settings_revision_ = revision;
    last_sent_profile_hash_ = profile_hash;
}

void PvpRuntime::on_v3_handshake_active_locked(uint64_t now_ms) {
    handshake_completed_ = true;
    last_recv_ms_ = now_ms;
    last_heartbeat_sent_ms_ = now_ms;
    const std::string peer_name = session_ ? session_->peer_name() : std::string();
    log_locked(std::string("[PVP] v3 handshake active (") +
               (v3_host_mode_ ? "host" : "client") + "), peer=" +
               (peer_name.empty() ? std::string("?") : peer_name));
    if (v3_host_mode_) {
        if (v3_resuming_connection_) {
            v3_resuming_connection_ = false;
            send_avatar_state_locked();
            sync_host_stage_from_authority_locked();
        } else {
            if (world_link_) {
                world_link_->enter_idle_lobby();
                world_link_->set_remote_lobby_ready(false);
            }
            send_lobby_enter_locked(now_ms);
            log_locked("[PVP] host sent LobbyEnter map=" +
                       (lobby_map_path_.empty() ? std::string(kDefaultLobbyMapPath)
                                                : lobby_map_path_));
            send_avatar_state_locked();
        }
    } else {
        if (client_recovery_) {
            pgmp::v3::HelloAckV3 ack;
            ack.accepted = true;
            ack.reject_reason = pgmp::v3::RejectReasonV3::None;
            ack.assigned_slot = session_ ? session_->assigned_slot() : 1u;
            ack.negotiated_caps = session_ ? session_->negotiated_caps()
                                           : pgmp::v3::kCapRequiredAll;
            ack.session_id = session_ ? session_->session_id() : 0u;
            ack.host_epoch = session_ ? session_->host_epoch() : 1u;
            ack.peer_name = session_ ? session_->peer_name() : std::string();
            ack.resume_token = session_ ? session_->resume_token() : ResumeToken{};
            client_recovery_->on_hello_ack(ack);
            if (!is_zero_resume_token(ack.resume_token)) {
                last_hello_resume_token_ = ack.resume_token;
            }
        }
        log_locked("[PVP] v3 client handshake complete, waiting for host LobbyEnter");
        send_avatar_state_locked();
    }
}

void PvpRuntime::handle_v3_handshake_rejected_locked() {
    const pgmp::v3::RejectReasonV3 reason =
        session_ ? session_->reject_reason() : pgmp::v3::RejectReasonV3::None;
    log_locked(std::string("[PVP] v3 handshake rejected: ") + reject_reason_label(reason));
    close_v3_peer_socket_locked();
    if (is_host_) {
        if (host_recovery_ && host_recovery_->phase() == RecoveryPhase::AwaitingReconnectAck) {
            host_recovery_->on_peer_disconnected(PauseReason::PeerTransportLost);
            sync_host_stage_from_authority_locked();
        }
    } else {
        if (match_session_active_ && client_recovery_ &&
            client_recovery_->phase() == RecoveryPhase::AwaitingReconnectAck) {
            client_recovery_->on_transport_lost();
            sync_client_stage_from_mirror_locked();
        }
    }
    discard_v3_outbound_locked();
}

void PvpRuntime::handle_v3_session_closed_locked(uint64_t now_ms) {
    (void)now_ms;
    const bool was_connected = handshake_completed_ || peer_connected_;
    const int close_reason = session_ ? static_cast<int>(session_->close_reason()) : 0;
    const std::string peer_name = session_ ? session_->peer_name() : std::string();
    close_v3_peer_socket_locked();
    if (!was_connected) {
        discard_v3_outbound_locked();
        return;
    }
    log_locked("[PVP] v3 session closed, peer=" +
               (peer_name.empty() ? std::string("?") : peer_name) +
               ", reason=" + std::to_string(close_reason));
    if (is_host_) {
        if (host_recovery_ &&
            (host_recovery_->phase() == RecoveryPhase::MatchActive ||
             host_recovery_->phase() == RecoveryPhase::AwaitingReconnectAck ||
             host_recovery_->phase() == RecoveryPhase::PausedForReconnect)) {
            host_recovery_->on_peer_disconnected(PauseReason::PeerTransportLost);
            sync_host_stage_from_authority_locked();
        } else if (world_link_) {
            world_link_->invites().cancel_on_disconnect();
            world_link_->remote_avatar().on_peer_disconnect();
            world_link_->set_remote_lobby_ready(false);
        }
    } else {
        if (match_session_active_ && client_recovery_ &&
            client_recovery_->phase() != RecoveryPhase::ClientReturnedToMenu &&
            client_recovery_->phase() != RecoveryPhase::ReturningToLobby) {
            client_recovery_->on_transport_lost();
            sync_client_stage_from_mirror_locked();
        } else if (world_link_) {
            world_link_->invites().cancel_on_disconnect();
            world_link_->remote_avatar().on_peer_disconnect();
        }
    }
    discard_v3_outbound_locked();
}

void PvpRuntime::pump_v3_transport_locked(uint64_t now_ms) {
    if (v3_host_mode_ && listen_socket_ != kInvalidSocket && !session_) {
        NativeSocket accepted = accept_tcp(listen_socket_);
        if (accepted != kInvalidSocket) {
            client_socket_ = accepted;
            transport_ = std::make_unique<pgmp::v3::SocketByteTransport>(accepted);
            current_connection_id_ = next_connection_id_++;
            if (current_connection_id_ == 0) {
                current_connection_id_ = next_connection_id_++;
            }
            v3_resuming_connection_ = false;
            pgmp::v3::SessionConfigV3 cfg = build_host_session_config_locked();
            session_ =
                std::make_unique<pgmp::v3::SessionV3>(std::move(cfg), transport_.get());
            session_->set_message_callback([this](pgmp::v3::MsgTypeV3 type,
                                                  const pgmp::v3::DecodedFrameV3& frame) {
                on_v3_message_locked(type, frame);
            });
            if (!session_->begin()) {
                close_v3_peer_socket_locked();
            } else {
                peer_connected_ = true;
                handshake_completed_ = false;
                last_recv_ms_ = now_ms;
                last_heartbeat_sent_ms_ = now_ms;
            }
        }
    }
    if (!session_) {
        return;
    }
    session_->pump();
    if (!session_) {
        return;
    }
    if (session_->state() == pgmp::v3::SessionStateV3::Active && !handshake_completed_) {
        on_v3_handshake_active_locked(now_ms);
    } else if (session_->state() == pgmp::v3::SessionStateV3::Rejected) {
        handle_v3_handshake_rejected_locked();
    } else if (session_->state() == pgmp::v3::SessionStateV3::Closed) {
        handle_v3_session_closed_locked(now_ms);
    }
}

void PvpRuntime::start_host_match_locked(uint64_t now_ms) {
    if (!authority_ || !host_recovery_ || !world_link_) {
        return;
    }
    const PvpMode mode = room_model_.mode();
    const FairProfile profile = room_model_.profile();
    (void)now_ms;
    ++match_seed_counter_;
    const uint64_t seed = kPlannedMatchSeed + match_seed_counter_;
    if (!authority_->start_match(kPlannedMatchId, seed, mode, profile)) {
        return;
    }
    host_recovery_->set_duel_map_path(kDefaultDuelMapPath);
    host_recovery_->on_match_started(kPlannedMatchId, authority_->epoch(), now_ms, kResumeSalt);
    match_session_active_ = true;
    world_link_->remote_avatar().on_map_unload();
    (void)prepare_stage_locked(to_stage_mode(mode), seat_for_role());
    input_router_.reset();
    pgmp::v3::MatchPrepareV3 prepare;
    prepare.match_id = kPlannedMatchId;
    prepare.mode = (mode == PvpMode::ModeB_ClientFam) ? pgmp::v3::GameModeV3::ModeB
                                                      : pgmp::v3::GameModeV3::ModeA;
    prepare.assigned_seat = static_cast<uint8_t>(SeatId::Client);
    prepare.duel_map_path = kDefaultDuelMapPath;
    prepare.profile_hash = room_model_.profile_hash();
    prepare.session_seed_hint = static_cast<uint32_t>(seed ^ (seed >> 32));
    queue_runtime_message_locked(pgmp::v3::MsgTypeV3::MatchPrepare,
                                 pgmp::v3::encode_payload(prepare));
    sync_host_stage_from_authority_locked();
    collect_outbound_locked();
}

void PvpRuntime::apply_client_match_prepare_locked(const pgmp::v3::MatchPrepareV3& msg) {
    if (!client_recovery_) {
        return;
    }
    client_recovery_->on_match_prepare(msg);
    if (!client_recovery_->has_resume_token() &&
        !is_zero_resume_token(last_hello_resume_token_)) {
        client_recovery_->set_resume_token(last_hello_resume_token_);
    }
    client_match_id_ = msg.match_id;
    client_epoch_ = 1;
    client_assigned_seat_ = msg.assigned_seat <= 1u ? msg.assigned_seat : 1u;
    client_duel_map_path_ = msg.duel_map_path;
    match_session_active_ = true;
    room_model_.lock_for_match();
    if (world_link_) {
        world_link_->remote_avatar().on_map_unload();
    }
    const StageMode stage_mode = msg.mode == pgmp::v3::GameModeV3::ModeB
                                     ? StageMode::ModeB_ClientFam
                                     : StageMode::ModeA_Symmetric;
    (void)prepare_stage_locked(stage_mode, SeatId::Client);
    input_router_.reset();
    if (mirror_) {
        mirror_->set_local_seat(static_cast<SeatId>(client_assigned_seat_));
    }
}

void PvpRuntime::finish_client_match_return_locked() {
    match_session_active_ = false;
    stage_director_.teardown();
    input_router_.reset();
    update_frame_cache_locked(StageFrame{});
}

void PvpRuntime::on_v3_message_locked(pgmp::v3::MsgTypeV3 type,
                                      const pgmp::v3::DecodedFrameV3& frame) {
    last_recv_ms_ = last_now_ms_;
    if (is_host_ && host_recovery_ &&
        host_recovery_->phase() == RecoveryPhase::MatchActive) {
        host_recovery_->on_peer_heartbeat(last_now_ms_);
    }
    const uint8_t* data = frame.payload.data();
    const size_t len = frame.payload.size();
    switch (type) {
        case pgmp::v3::MsgTypeV3::Ping: {
            pgmp::v3::PingPongV3 ping;
            if (pgmp::v3::decode_payload(data, len, ping)) {
                ping.timestamp_ms = last_now_ms_;
                queue_runtime_message_locked(pgmp::v3::MsgTypeV3::Pong,
                                             pgmp::v3::encode_payload(ping));
            }
            return;
        }
        case pgmp::v3::MsgTypeV3::Pong:
            return;
        case pgmp::v3::MsgTypeV3::Disconnect:
            return;
        case pgmp::v3::MsgTypeV3::RoomSettings: {
            pgmp::v3::RoomSettingsV3 msg;
            if (!pgmp::v3::decode_payload(data, len, msg)) {
                return;
            }
            if (!is_host_) {
                std::string err;
                const bool applied = room_model_.apply_remote_settings(msg, &err);
                if (applied) {
                    sync_world_link_settings_locked();
                }
                pgmp::v3::RoomSettingsAckV3 ack;
                ack.settings_revision = room_model_.settings_revision();
                ack.profile_hash = room_model_.profile_hash();
                ack.accepted = applied;
                queue_runtime_message_locked(pgmp::v3::MsgTypeV3::RoomSettingsAck,
                                             pgmp::v3::encode_payload(ack));
            }
            return;
        }
        case pgmp::v3::MsgTypeV3::RoomSettingsAck:
            return;
        case pgmp::v3::MsgTypeV3::LobbyEnter: {
            pgmp::v3::LobbyEnterV3 msg;
            if (is_host_ || !pgmp::v3::decode_payload(data, len, msg)) {
                return;
            }
            std::string err;
            (void)room_model_.apply_remote_settings(msg.settings, &err);
            sync_world_link_settings_locked();
            if (world_link_) {
                const std::string map_path =
                    msg.map_path.empty() ? std::string(kDefaultLobbyMapPath) : msg.map_path;
                const bool begun = world_link_->begin_client_travel(map_path, last_now_ms_);
                world_link_->set_client_guest_lobby(true);
                input_router_.reset();
                log_locked("[PVP] client received LobbyEnter map=" + map_path +
                           (begun ? std::string(" (travel begun)")
                                  : std::string(" (travel begin failed: ") +
                                        world_link_->travel().last_error() + ")"));
            }
            return;
        }
        case pgmp::v3::MsgTypeV3::LobbyReady: {
            pgmp::v3::LobbyReadyV3 msg;
            if (!is_host_ || !pgmp::v3::decode_payload(data, len, msg)) {
                return;
            }
            if (host_recovery_) {
                host_recovery_->on_lobby_ready(msg);
            }
            if (world_link_) {
                world_link_->set_remote_lobby_ready(true);
            }
            log_locked("[PVP] host received LobbyReady from client map=" + msg.map_path +
                       ", invites enabled");
            return;
        }
        case pgmp::v3::MsgTypeV3::PresenceBatch: {
            pgmp::v3::PresenceBatchV3 msg;
            if (!pgmp::v3::decode_payload(data, len, msg) || !world_link_) {
                return;
            }
            if (remote_avatar_spec_.display_name.empty() && session_) {
                remote_avatar_spec_.display_name = session_->peer_name();
                remote_avatar_spec_.seat = is_host_ ? 1u : 0u;
                remote_avatar_spec_.tint_rgba =
                    is_host_ ? kClientTintRgba : kHostTintRgba;
            }
            const bool ingested = world_link_->ingest_presence(
                msg, world_link_->travel_generation(), remote_avatar_spec_);
            const bool avatar_allowed =
                is_host_ || world_link_->travel().state() == TravelState::Ready;
            if (!ingested && avatar_allowed && !presence_error_logged_) {
                const std::string& avatar_err = native_stage_ue_.last_error();
                if (!avatar_err.empty()) {
                    log_locked("[PVP] remote avatar spawn/update failed: " + avatar_err);
                    presence_error_logged_ = true;
                }
            }
            return;
        }
        case pgmp::v3::MsgTypeV3::AvatarState: {
            pgmp::v3::AvatarStateV3 msg;
            if (!pgmp::v3::decode_payload(data, len, msg)) {
                return;
            }
            remote_avatar_spec_.seat = msg.seat;
            remote_avatar_spec_.flipbook_id = msg.flipbook_id;
            remote_avatar_spec_.tint_rgba = msg.tint_rgba;
            remote_avatar_spec_.display_name = msg.display_name;
            return;
        }
        case pgmp::v3::MsgTypeV3::InviteOffer: {
            pgmp::v3::InviteOfferV3 msg;
            if (is_host_ || !pgmp::v3::decode_payload(data, len, msg) || !world_link_) {
                return;
            }
            (void)world_link_->receive_invite(msg, last_now_ms_);
            return;
        }
        case pgmp::v3::MsgTypeV3::InviteResponse: {
            pgmp::v3::InviteResponseV3 msg;
            if (!is_host_ || !pgmp::v3::decode_payload(data, len, msg) || !world_link_) {
                return;
            }
            const InviteResult result =
                world_link_->receive_invite_response(msg, last_now_ms_);
            if (result.ok && msg.accepted &&
                world_link_->invites().state() == InviteState::Accepted) {
                start_host_match_locked(last_now_ms_);
            }
            return;
        }
        case pgmp::v3::MsgTypeV3::InviteCancel: {
            pgmp::v3::InviteCancelV3 msg;
            if (!pgmp::v3::decode_payload(data, len, msg) || !world_link_) {
                return;
            }
            if (world_link_->invites().is_pending() &&
                (msg.invite_id == 0 ||
                 world_link_->invites().active_invite_id() == msg.invite_id)) {
                (void)world_link_->invites().cancel_on_settings_change();
            }
            return;
        }
        case pgmp::v3::MsgTypeV3::MatchPrepare: {
            pgmp::v3::MatchPrepareV3 msg;
            if (is_host_ || !pgmp::v3::decode_payload(data, len, msg)) {
                return;
            }
            apply_client_match_prepare_locked(msg);
            return;
        }
        case pgmp::v3::MsgTypeV3::DecisionResponse: {
            pgmp::v3::DecisionResponseV3 msg;
            if (!is_host_ || !pgmp::v3::decode_payload(data, len, msg)) {
                return;
            }
            if (authority_ && authority_->initialized() && authority_->paused()) {
                if (host_recovery_) {
                    (void)host_recovery_->on_client_input_while_paused(msg.idempotency_key);
                }
                return;
            }
            if (authority_ && authority_->initialized()) {
                const TransitionResult result =
                    authority_->handle_decision_response(SeatId::Client, msg);
                if (result.accepted) {
                    handle_host_transition_locked(result);
                }
                collect_outbound_locked();
            }
            return;
        }
        case pgmp::v3::MsgTypeV3::CastPaidFamRule: {
            pgmp::v3::CastPaidFamRuleV3 msg;
            if (!is_host_ || !pgmp::v3::decode_payload(data, len, msg)) {
                return;
            }
            if (authority_ && authority_->initialized() && authority_->paused()) {
                if (host_recovery_) {
                    (void)host_recovery_->on_client_input_while_paused(
                        static_cast<uint64_t>(msg.idempotency_key));
                }
                return;
            }
            if (authority_ && authority_->initialized()) {
                const TransitionResult result =
                    authority_->handle_cast_paid_fam_rule(SeatId::Client, msg);
                if (result.accepted) {
                    handle_host_transition_locked(result);
                }
                collect_outbound_locked();
            }
            return;
        }
        case pgmp::v3::MsgTypeV3::DuelEvents: {
            pgmp::v3::DuelEventsV3 msg;
            if (is_host_ || !pgmp::v3::decode_payload(data, len, msg) || !mirror_) {
                return;
            }
            if (mirror_->ingest_events(msg)) {
                const std::vector<DuelEvent> events = decode_duel_events(msg);
                if (!events.empty() && stage_director_.has_frame() &&
                    native_stage_ue_.state() == StageLifecycleState::Active) {
                    (void)stage_director_.dispatch_events(events);
                }
            }
            sync_client_stage_from_mirror_locked();
            return;
        }
        case pgmp::v3::MsgTypeV3::DuelDelta: {
            pgmp::v3::DuelDeltaV3 msg;
            if (is_host_ || !pgmp::v3::decode_payload(data, len, msg) || !mirror_) {
                return;
            }
            (void)mirror_->ingest_delta(msg);
            sync_client_stage_from_mirror_locked();
            return;
        }
        case pgmp::v3::MsgTypeV3::SnapshotBegin: {
            pgmp::v3::SnapshotBeginV3 msg;
            if (is_host_ || !pgmp::v3::decode_payload(data, len, msg) || !mirror_) {
                return;
            }
            (void)mirror_->ingest_snapshot_begin(msg);
            return;
        }
        case pgmp::v3::MsgTypeV3::SnapshotChunk: {
            pgmp::v3::SnapshotChunkV3 msg;
            if (is_host_ || !pgmp::v3::decode_payload(data, len, msg) || !mirror_) {
                return;
            }
            (void)mirror_->ingest_snapshot_chunk(msg);
            return;
        }
        case pgmp::v3::MsgTypeV3::SnapshotEnd: {
            pgmp::v3::SnapshotEndV3 msg;
            if (is_host_ || !pgmp::v3::decode_payload(data, len, msg) || !mirror_) {
                return;
            }
            (void)mirror_->ingest_snapshot_end(msg);
            sync_client_stage_from_mirror_locked();
            return;
        }
        case pgmp::v3::MsgTypeV3::DecisionRequest: {
            pgmp::v3::DecisionRequestV3 msg;
            if (is_host_ || !pgmp::v3::decode_payload(data, len, msg) || !mirror_) {
                return;
            }
            mirror_->ingest_decision_request(msg);
            sync_client_stage_from_mirror_locked();
            return;
        }
        case pgmp::v3::MsgTypeV3::Pause: {
            pgmp::v3::PauseV3 msg;
            if (is_host_ || !pgmp::v3::decode_payload(data, len, msg) || !client_recovery_) {
                return;
            }
            (void)client_recovery_->on_pause(msg);
            sync_client_stage_from_mirror_locked();
            return;
        }
        case pgmp::v3::MsgTypeV3::Resume: {
            pgmp::v3::ResumeV3 msg;
            if (is_host_ || !pgmp::v3::decode_payload(data, len, msg) || !client_recovery_) {
                return;
            }
            (void)client_recovery_->on_resume(msg);
            sync_client_stage_from_mirror_locked();
            return;
        }
        case pgmp::v3::MsgTypeV3::MatchResult: {
            pgmp::v3::MatchResultV3 msg;
            if (is_host_ || !pgmp::v3::decode_payload(data, len, msg) || !mirror_) {
                return;
            }
            mirror_->ingest_match_result(msg);
            sync_client_stage_from_mirror_locked();
            return;
        }
        case pgmp::v3::MsgTypeV3::StateAck: {
            pgmp::v3::StateAckV3 msg;
            if (!is_host_ || !pgmp::v3::decode_payload(data, len, msg) || !host_recovery_) {
                return;
            }
            if (host_recovery_->on_state_ack(msg, current_connection_id_)) {
                sync_host_stage_from_authority_locked();
                collect_outbound_locked();
            }
            return;
        }
        case pgmp::v3::MsgTypeV3::ResyncRequest: {
            pgmp::v3::ResyncRequestV3 msg;
            if (!is_host_ || !pgmp::v3::decode_payload(data, len, msg) ||
                !authority_ || !authority_->initialized()) {
                return;
            }
            authority_->handle_resync_request(msg);
            collect_outbound_locked();
            return;
        }
        case pgmp::v3::MsgTypeV3::MatchAbort: {
            pgmp::v3::MatchAbortV3 msg;
            if (is_host_ || !pgmp::v3::decode_payload(data, len, msg) || !client_recovery_) {
                return;
            }
            client_recovery_->on_match_abort(msg);
            finish_client_match_return_locked();
            return;
        }
        case pgmp::v3::MsgTypeV3::ReturnToLobby: {
            pgmp::v3::ReturnToLobbyV3 msg;
            if (is_host_ || !pgmp::v3::decode_payload(data, len, msg) || !client_recovery_) {
                return;
            }
            client_recovery_->on_return_to_lobby(msg, last_now_ms_);
            finish_client_match_return_locked();
            return;
        }
        case pgmp::v3::MsgTypeV3::Hello:
        case pgmp::v3::MsgTypeV3::HelloAck:
        case pgmp::v3::MsgTypeV3::StageReady:
            return;
    }
}

void PvpRuntime::tick_v3_client_travel_locked(uint64_t now_ms) {
    if (!v3_client_mode_ || !world_link_) {
        return;
    }
    const bool had_pending_open = native_stage_ue_.has_pending_open_level();
    native_stage_ue_.retry_pending_open_level();
    if (had_pending_open && !native_stage_ue_.has_pending_open_level()) {
        log_locked("[PVP] client pending OpenLevel resolved (world/world-map available)");
    }
    if (native_stage_ue_.has_pending_open_level()) {
        if (!pending_open_level_logged_) {
            log_locked("[PVP] client OpenLevel deferred: " +
                       native_stage_ue_.last_error() +
                       " (请先在客机进入游戏内 3D 探索大厅)");
            pending_open_level_logged_ = true;
        }
    } else {
        pending_open_level_logged_ = false;
    }
    const TravelState state = world_link_->travel().state();
    if (state == TravelState::TravelRequested || state == TravelState::LoadingMap ||
        state == TravelState::AwaitingWorldReady) {
        (void)world_link_->tick_travel(now_ms);
    }
    pgmp::v3::LobbyReadyV3 ready;
    bool produced = false;
    if (client_recovery_ && client_recovery_->phase() == RecoveryPhase::ReturningToLobby) {
        produced = client_recovery_->poll_lobby_ready(ready);
    } else {
        produced = world_link_->poll_lobby_ready(ready);
    }
    if (produced && session_ &&
        session_->state() == pgmp::v3::SessionStateV3::Active && handshake_completed_) {
        queue_runtime_message_locked(pgmp::v3::MsgTypeV3::LobbyReady,
                                     pgmp::v3::encode_payload(ready));
        log_locked("[PVP] client travel ready, sent LobbyReady map=" + ready.map_path);
    }
    const TravelState after_state = world_link_->travel().state();
    const std::string& err = world_link_->travel().last_error();
    if (after_state != last_logged_travel_state_ || err != last_logged_travel_error_) {
        log_locked(std::string("[PVP] client travel state=") +
                   travel_state_label(after_state) + " map=" +
                   world_link_->travel().advertised_map_path() +
                   (err.empty() ? std::string() : " err=" + err));
        last_logged_travel_state_ = after_state;
        last_logged_travel_error_ = err;
    }
}

void PvpRuntime::tick_v3_heartbeats_locked(uint64_t now_ms) {
    if (is_host_ && host_recovery_) {
        const RecoveryPhase before = host_recovery_->phase();
        host_recovery_->tick(now_ms);
        if (before == RecoveryPhase::MatchActive &&
            host_recovery_->phase() == RecoveryPhase::PausedForReconnect) {
            close_v3_peer_socket_locked();
            discard_v3_outbound_locked();
            sync_host_stage_from_authority_locked();
            return;
        }
    }
    if (!session_ || session_->state() != pgmp::v3::SessionStateV3::Active ||
        !handshake_completed_) {
        return;
    }
    if (now_ms > last_recv_ms_ + kDefaultHeartbeatTimeoutMs) {
        if (v3_client_mode_ && match_session_active_ && client_recovery_ &&
            client_recovery_->phase() == RecoveryPhase::MatchActive) {
            client_recovery_->on_transport_lost();
            sync_client_stage_from_mirror_locked();
        } else if (!match_session_active_) {
            log_locked("[PVP] v3 heartbeat timeout, closing idle-lobby session");
            handle_v3_session_closed_locked(now_ms);
            return;
        }
    }
    if (now_ms >= last_heartbeat_sent_ms_ + kHeartbeatIntervalMs) {
        pgmp::v3::PingPongV3 ping;
        ping.timestamp_ms = now_ms;
        queue_runtime_message_locked(pgmp::v3::MsgTypeV3::Ping,
                                     pgmp::v3::encode_payload(ping));
        last_heartbeat_sent_ms_ = now_ms;
    }
}

void PvpRuntime::handle_host_transition_locked(const TransitionResult& result) {
    (void)stage_director_.dispatch_events(result.events);
    sync_host_stage_from_authority_locked();
}

void PvpRuntime::sync_host_stage_from_authority_locked(const std::string& pause_reason) {
    if (!authority_ || !authority_->initialized()) {
        update_frame_cache_locked(StageFrame{});
        return;
    }
    const DuelState& state = authority_->state();
    const SeatId viewer = seat_for_role();
    const std::string reason =
        state.paused && pause_reason.empty() ? std::string("对局已暂停，等待重连")
                                             : pause_reason;
    const bool paused = state.paused || !reason.empty();
    if (stage_director_.has_frame() &&
        stage_director_.last_frame().revision == state.revision &&
        stage_director_.last_frame().viewer_seat == to_stage_seat(viewer) &&
        stage_director_.last_frame().paused == paused) {
        update_frame_cache_locked(stage_director_.last_frame());
        return;
    }
    if (stage_director_.sync_state(state, &executor_, reason)) {
        update_frame_cache_locked(stage_director_.last_frame());
    } else {
        update_frame_cache_locked(
            project_stage_frame(state, viewer, &executor_, reason));
    }
}

void PvpRuntime::sync_client_stage_from_mirror_locked() {
    if (!mirror_ || !mirror_->has_state()) {
        update_frame_cache_locked(StageFrame{});
        return;
    }
    const DuelState& state = mirror_->state();
    const SeatId viewer = mirror_->local_seat();
    const std::string reason =
        state.paused ? std::string("对局已暂停，等待重连") : std::string();
    const bool paused = state.paused || !reason.empty();
    if (stage_director_.has_frame() &&
        stage_director_.last_frame().revision == state.revision &&
        stage_director_.last_frame().viewer_seat == to_stage_seat(viewer) &&
        stage_director_.last_frame().paused == paused) {
        update_frame_cache_locked(stage_director_.last_frame());
        return;
    }
    if (stage_director_.sync_state(state, &executor_, reason)) {
        update_frame_cache_locked(stage_director_.last_frame());
    } else {
        update_frame_cache_locked(
            project_stage_frame(state, viewer, &executor_, reason));
    }
}

void PvpRuntime::handle_host_stage_input_locked(const StageInputEvent& input,
                                                const DuelIntent&)
{
    if (!authority_ || !authority_->initialized()) {
        return;
    }
    const DuelState& state = authority_->state();
    if (input.kind == StageInputKind::LeaveMatch) {
        const std::string lobby_map =
            lobby_map_path_.empty() ? std::string(kDefaultLobbyMapPath) : lobby_map_path_;
        if (state.phase == DuelPhase::MatchEnd ||
            state.outcome != MatchOutcome::Ongoing) {
            if (host_recovery_) {
                host_recovery_->on_match_completed(lobby_map);
                std::vector<OutboundMsgV3> recovery_out;
                host_recovery_->drain_outbound(recovery_out);
                for (OutboundMsgV3& msg : recovery_out) {
                    outbound_queue_.push_back(std::move(msg));
                }
            }
            match_session_active_ = false;
            stage_director_.teardown();
            input_router_.reset();
            update_frame_cache_locked(StageFrame{});
            if (initialized_ && mirror_) {
                authority_ = std::make_unique<MatchAuthority>();
                host_recovery_ = std::make_unique<HostRecoveryCoordinator>(
                    *authority_, *world_link_, room_model_);
            }
        } else if (host_recovery_) {
            host_recovery_->abort_match(AbortReason::HostLeft, lobby_map);
            std::vector<OutboundMsgV3> recovery_out;
            host_recovery_->drain_outbound(recovery_out);
            for (OutboundMsgV3& msg : recovery_out) {
                outbound_queue_.push_back(std::move(msg));
            }
            match_session_active_ = false;
            stage_director_.teardown();
            input_router_.reset();
            update_frame_cache_locked(StageFrame{});
            if (initialized_ && mirror_) {
                authority_ = std::make_unique<MatchAuthority>();
                host_recovery_ = std::make_unique<HostRecoveryCoordinator>(
                    *authority_, *world_link_, room_model_);
            }
        }
        return;
    }
    if (state.paused) {
        return;
    }
    DuelIntent intent;
    if (!translate_stage_input(input, state, seat_for_role(), intent)) {
        return;
    }
    const TransitionResult result = authority_->handle_intent(intent);
    if (!result.accepted) {
        return;
    }
    handle_host_transition_locked(result);
    collect_outbound_locked();
}

void PvpRuntime::handle_client_stage_input_locked(const StageInputEvent& input) {
    if (!mirror_ || !mirror_->has_state() || !session_ ||
        session_->state() != pgmp::v3::SessionStateV3::Active || !handshake_completed_) {
        return;
    }
    if (input.kind == StageInputKind::LeaveMatch) {
        return;
    }
    const DuelState& state = mirror_->state();
    const SeatId viewer = mirror_->local_seat();
    DuelIntent intent;
    if (!translate_stage_input(input, state, viewer, intent)) {
        return;
    }
    uint32_t match_id = client_match_id_;
    if (match_id == 0) {
        match_id = parse_match_id_number(state.match_id);
    }
    if (match_id == 0) {
        match_id = kPlannedMatchId;
    }
    const uint32_t epoch = state.epoch != 0 ? state.epoch : client_epoch_;
    if (intent.kind == DuelIntentKind::CastPaidFamRule) {
        if (intent.arg0 <= 0) {
            return;
        }
        const uint64_t key = next_client_cast_key_++;
        pgmp::v3::CastPaidFamRuleV3 msg;
        msg.env.match_id = match_id;
        msg.env.epoch = epoch;
        msg.env.revision = static_cast<uint32_t>(state.revision);
        msg.env.request_id = static_cast<uint32_t>(key);
        msg.env.flags = 0;
        msg.rule_id = static_cast<uint32_t>(intent.arg0);
        msg.idempotency_key = key;
        (void)session_->send(pgmp::v3::MsgTypeV3::CastPaidFamRule, msg);
        return;
    }
    const uint32_t decision_id =
        state.pending_decision.active ? state.pending_decision.decision_id
                                      : mirror_->pending_decision_id();
    if (decision_id == 0) {
        return;
    }
    const uint32_t key = ++next_client_idempotency_;
    pgmp::v3::DecisionResponseV3 resp;
    resp.env.match_id = match_id;
    resp.env.epoch = epoch;
    resp.env.revision = static_cast<uint32_t>(state.revision);
    resp.env.request_id = key;
    resp.env.flags = 0;
    resp.decision_id = decision_id;
    resp.selected_option_id = option_id_for_intent(intent);
    resp.idempotency_key = key;
    resp.param0 = 0;
    resp.param1 = intent.arg1;
    resp.param2 = intent.arg2;
    (void)session_->send(pgmp::v3::MsgTypeV3::DecisionResponse, resp);
}

void PvpRuntime::process_native_inputs_locked(uint64_t now_ms) {
    (void)now_ms;
    if (!stage_director_.has_frame()) {
        return;
    }
    StageInputEvent input;
    while (native_stage_ue_.poll_input(input)) {
        if (authority_ && authority_->initialized()) {
            const DuelState& state = authority_->state();
            if (input.expected_revision != state.revision) {
                continue;
            }
            StageFrame frame = stage_director_.last_frame();
            if (frame.revision != state.revision) {
                sync_host_stage_from_authority_locked();
                frame = stage_director_.last_frame();
                if (frame.revision != state.revision) {
                    continue;
                }
            }
            if (state.paused || frame.paused) {
                continue;
            }
            if (!stage_director_.fence().accept_input(
                    input, frame, native_stage_ue_.state())) {
                continue;
            }
            if (!validate_local_stage_input(input, state, seat_for_role())) {
                continue;
            }
            handle_host_stage_input_locked(input, DuelIntent{});
        } else if (mirror_ && mirror_->has_state()) {
            const DuelState& state = mirror_->state();
            if (input.expected_revision != state.revision) {
                continue;
            }
            StageFrame frame = stage_director_.last_frame();
            if (frame.revision != state.revision) {
                sync_client_stage_from_mirror_locked();
                frame = stage_director_.last_frame();
                if (frame.revision != state.revision) {
                    continue;
                }
            }
            if (state.paused || frame.paused) {
                continue;
            }
            if (input.kind != StageInputKind::CastPaidFamRule &&
                !mirror_->input_enabled()) {
                continue;
            }
            if (!stage_director_.fence().accept_input(
                    input, frame, native_stage_ue_.state())) {
                continue;
            }
            if (!validate_local_stage_input(input, state, mirror_->local_seat())) {
                continue;
            }
            handle_client_stage_input_locked(input);
        }
    }
}

void PvpRuntime::flush_v3_outbound_locked() {
    if (!session_ || session_->state() != pgmp::v3::SessionStateV3::Active ||
        !handshake_completed_) {
        return;
    }
    for (const OutboundMsgV3& msg : outbound_queue_) {
        (void)session_->send_raw(msg.type, msg.payload);
    }
    outbound_queue_.clear();
    std::vector<OutboundMsgV3> tmp;
    if (host_recovery_) {
        host_recovery_->drain_outbound(tmp);
        for (const OutboundMsgV3& msg : tmp) {
            (void)session_->send_raw(msg.type, msg.payload);
        }
        tmp.clear();
    }
    std::vector<MirrorOutboundMsgV3> mirror_out;
    if (mirror_) {
        mirror_->drain_outbound(mirror_out);
        for (const MirrorOutboundMsgV3& msg : mirror_out) {
            (void)session_->send_raw(msg.type, msg.payload);
        }
    }
    if (authority_) {
        authority_->drain_outbound(tmp);
        for (const OutboundMsgV3& msg : tmp) {
            (void)session_->send_raw(msg.type, msg.payload);
        }
        tmp.clear();
    }
    session_->pump();
}

bool PvpRuntime::send_lobby_invite_locked(uint64_t now_ms) {
    if (!world_link_ || !session_ ||
        session_->state() != pgmp::v3::SessionStateV3::Active || !handshake_completed_) {
        return false;
    }
    if (!world_link_->in_idle_lobby()) {
        return false;
    }
    pgmp::v3::InviteOfferV3 offer;
    const InviteResult result = world_link_->send_invite(now_ms, offer);
    if (!result.ok) {
        return false;
    }
    queue_runtime_message_locked(pgmp::v3::MsgTypeV3::InviteOffer,
                                 pgmp::v3::encode_payload(offer));
    return true;
}

bool PvpRuntime::send_lobby_invite(uint64_t now_ms) {
    std::lock_guard<std::mutex> lock(state_mtx_);
    return send_lobby_invite_locked(now_ms);
}

bool PvpRuntime::accept_lobby_invite_locked(uint64_t now_ms) {
    if (!world_link_ || !session_ ||
        session_->state() != pgmp::v3::SessionStateV3::Active || !handshake_completed_) {
        return false;
    }
    pgmp::v3::InviteResponseV3 response;
    const InviteResult result = world_link_->accept_invite(now_ms, response);
    if (!result.ok || !response.accepted) {
        return false;
    }
    queue_runtime_message_locked(pgmp::v3::MsgTypeV3::InviteResponse,
                                 pgmp::v3::encode_payload(response));
    return true;
}

bool PvpRuntime::accept_lobby_invite(uint64_t now_ms) {
    std::lock_guard<std::mutex> lock(state_mtx_);
    return accept_lobby_invite_locked(now_ms);
}

void PvpRuntime::set_sandbox_restore_callback(std::function<void()> cb) {
    std::lock_guard<std::mutex> lock(state_mtx_);
    sandbox_restore_callback_ = std::move(cb);
    if (client_recovery_) {
        client_recovery_->set_restore_pre_session_sandbox_cb([this]() {
            std::function<void()> cb_copy = sandbox_restore_callback_;
            if (cb_copy) {
                cb_copy();
            }
        });
    }
}

void PvpRuntime::set_log_callback(std::function<void(const std::string&)> cb) {
    std::lock_guard<std::mutex> lock(state_mtx_);
    log_callback_ = std::move(cb);
}

void PvpRuntime::log_locked(const std::string& line) const {
    if (log_callback_) {
        log_callback_(line);
    }
}

bool PvpRuntime::should_block_native_interact() const {
    std::lock_guard<std::mutex> lock(state_mtx_);
    if (world_link_ && !world_link_->allow_guest_action(GuestAction::InteractObject)) {
        return true;
    }
    if (stage_director_.fence().fencing_active()) {
        return true;
    }
    return input_router_.pvp_fenced();
}

void PvpRuntime::handle_pending_ui_actions_locked() {
    if (pending_v3_stop_) {
        pending_v3_stop_ = false;
        stop_v3_locked();
    }
    if (pending_v3_start_host_) {
        pending_v3_start_host_ = false;
        const std::string name =
            ui_player_name_[0] != '\0' ? std::string(ui_player_name_) : std::string("Host");
        const uint16_t port = (ui_port_ >= 0 && ui_port_ <= 65535)
                                  ? static_cast<uint16_t>(ui_port_)
                                  : static_cast<uint16_t>(0);
        (void)start_host_v3_locked(port, name, nullptr);
    }
    if (pending_v3_start_client_) {
        pending_v3_start_client_ = false;
        const std::string name =
            ui_player_name_[0] != '\0' ? std::string(ui_player_name_) : std::string("Client");
        const std::string ip =
            ui_host_ip_[0] != '\0' ? std::string(ui_host_ip_) : std::string("127.0.0.1");
        if (ui_port_ > 0 && ui_port_ <= 65535) {
            (void)start_client_v3_locked(ip, static_cast<uint16_t>(ui_port_), name);
        }
    }
}

void PvpRuntime::tick_game_thread(uint64_t now_ms) {
    std::lock_guard<std::mutex> lock(state_mtx_);
    if (!initialized_) {
        return;
    }
    last_now_ms_ = now_ms;
    if (pending_preview_start_) {
        pending_preview_start_ = false;
        (void)start_local_locked(pending_preview_match_id_, pending_preview_seed_);
    }
    handle_pending_ui_actions_locked();
    sync_world_link_settings_locked();

    pump_v3_transport_locked(now_ms);
    tick_v3_client_travel_locked(now_ms);

    if (world_link_) {
        const bool travel_in_progress =
            world_link_->travel().state() == TravelState::TravelRequested ||
            world_link_->travel().state() == TravelState::LoadingMap ||
            world_link_->travel().state() == TravelState::AwaitingWorldReady;
        if (!match_session_active_ && !(authority_ && authority_->initialized()) &&
            !travel_in_progress) {
            if (native_stage_ue_.is_in_search_mode()) {
                if (!world_link_->in_idle_lobby()) {
                    world_link_->enter_idle_lobby();
                    input_router_.reset();
                }
            } else if (world_link_->in_idle_lobby()) {
                world_link_->leave_idle_lobby();
                input_router_.reset();
            }
        }
        world_link_->tick(now_ms);
        if (native_stage_ue_.is_in_search_mode() || world_link_->in_idle_lobby()) {
            Vec3 camera_location;
            Rotator camera_rotation;
            pgmp::v3::PresenceSampleV3 sample;
            sample.seat = is_host_ ? 0u : 1u;
            sample.timestamp_ms = now_ms;
            if (native_stage_ue_.sample_player_view(camera_location, camera_rotation)) {
                sample.x = static_cast<float>(camera_location.x);
                sample.y = static_cast<float>(camera_location.y);
                sample.z = static_cast<float>(camera_location.z);
                sample.yaw = static_cast<float>(camera_rotation.yaw);
                world_link_->remote_avatar().set_local_camera(camera_location);
            }
            pgmp::v3::PresenceBatchV3 batch;
            if (world_link_->emit_presence(now_ms, sample, batch) && session_ &&
                session_->state() == pgmp::v3::SessionStateV3::Active &&
                handshake_completed_) {
                queue_runtime_message_locked(pgmp::v3::MsgTypeV3::PresenceBatch,
                                             pgmp::v3::encode_payload(batch));
            }
            (void)world_link_->remote_avatar().tick(now_ms);
        }
    }

    std::vector<StageInputEvent> pending;
    {
        std::lock_guard<std::mutex> queue_lock(input_mtx_);
        pending.swap(ui_inputs_);
    }
    for (const StageInputEvent& event : pending) {
        (void)native_stage_ue_.inject_input(event);
    }
    process_native_inputs_locked(now_ms);

    tick_v3_heartbeats_locked(now_ms);

    if (is_host_) {
        broadcast_room_settings_if_changed_locked();
    }
    if (authority_ && authority_->initialized()) {
        sync_host_stage_from_authority_locked();
    } else if (!is_host_ && mirror_ && mirror_->has_state()) {
        sync_client_stage_from_mirror_locked();
    }
    flush_v3_outbound_locked();
}

bool PvpRuntime::compute_aim_hit_remote_locked() {
    if (!world_link_) {
        return false;
    }
    const RemoteAvatarController& avatar = world_link_->remote_avatar();
    if (!avatar.has_proxy()) {
        return false;
    }
    Vec3 camera_location;
    Rotator camera_rotation;
    if (!native_stage_ue_.sample_player_view(camera_location, camera_rotation)) {
        return false;
    }
    const AvatarTransform transform = avatar.current_transform();
    AvatarBounds bounds;
    bounds.center = Vec3{static_cast<double>(transform.x),
                         static_cast<double>(transform.y),
                         static_cast<double>(transform.z) + 80.0};
    bounds.radius = 40.0;
    bounds.half_height = 80.0;
    const double range = static_cast<double>(room_model_.config().aim_range_cm);
    const AimTargetResult result = evaluate_aim_on_avatar(
        camera_location, camera_rotation, bounds,
        range > 0.0 ? range : kDefaultAimRangeCm);
    return result.hit;
}

bool PvpRuntime::on_key_event(uint32_t vk_code, bool down) {
    if (vk_code != kVkE && vk_code != kVkEnter) {
        return false;
    }
    std::lock_guard<std::mutex> lock(state_mtx_);
    if (vk_code == kVkE) {
        key_e_down_ = down;
    } else {
        key_enter_down_ = down;
    }
    if (!initialized_) {
        return false;
    }
    if (authority_ && authority_->initialized() && input_router_.pvp_fenced()) {
        StageFrame frame;
        {
            std::lock_guard<std::mutex> frame_lock(frame_mtx_);
            frame = frame_cache_;
        }
        LobbyInputSnapshot lobby;
        lobby.key_e_down = key_e_down_;
        lobby.key_enter_down = key_enter_down_;
        DuelInputSnapshot duel;
        duel.native_key_e = (vk_code == kVkE) && down;
        duel.native_key_enter = (vk_code == kVkEnter) && down;
        const UnifiedRouteResult routed =
            input_router_.dispatch(lobby, duel, true, frame);
        if (routed.native_blocked) {
            return true;
        }
        return true; // Fenced E/Enter remains swallowed for the whole press cycle.
    }
    if (world_link_ && world_link_->in_idle_lobby()) {
        const bool pending = world_link_->invites().is_incoming();
        const bool aim_hit_remote = compute_aim_hit_remote_locked();
        const InputRouteDecision decision = input_router_.route_lobby(
            false, aim_hit_remote, pending, true, key_e_down_, key_enter_down_);
        if (decision == InputRouteDecision::InviteAccept) {
            (void)accept_lobby_invite_locked(last_now_ms_);
            return true;
        }
        if (decision == InputRouteDecision::InviteSend) {
            (void)send_lobby_invite_locked(last_now_ms_);
            return true;
        }
        if (decision == InputRouteDecision::NativeInteract) {
            return false;
        }
    }
    return false;
}

StageFrame PvpRuntime::current_frame() const {
    std::lock_guard<std::mutex> lock(frame_mtx_);
    return frame_cache_;
}

bool PvpRuntime::render_imgui_pvp_tab(bool is_host) {
    bool start_requested = false;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(state_mtx_);
        std::string err;
        bool invalidated_invite = false;
#if PGMP_PVP_RUNTIME_HAS_IMGUI
        ImGui::TextUnformatted(u8"PGMP v3 实时联机 (TCP)");
        ImGui::TextDisabled(u8"连接入口：「联机大厅」页签选择 房主/客机 后点「启动 / 连接」");
        const std::string v3_status = build_v3_status_text_locked();
        ImGui::TextWrapped("%s", v3_status.c_str());
        const AvatarSpec& remote_spec =
            (world_link_ && world_link_->remote_avatar().has_proxy())
                ? world_link_->remote_avatar().spec()
                : remote_avatar_spec_;
        if (!remote_spec.display_name.empty()) {
            ImGui::Text(u8"远端立绘名牌: %s (tint=0x%08X)",
                        remote_spec.display_name.c_str(), remote_spec.tint_rgba);
        }
        ImGui::Separator();
#endif
        changed = render_room_settings_ui(room_model_, is_host, &err, &invalidated_invite,
                                          &preset_store_);
        if (invalidated_invite && world_link_) {
            (void)world_link_->invites().cancel_on_settings_change();
        }
        if (changed && initialized_) {
            const bool was_idle = world_link_ && world_link_->in_idle_lobby();
            rebuild_world_link_locked(was_idle);
        }
#if PGMP_PVP_RUNTIME_HAS_IMGUI
        ImGui::Separator();
        ImGui::TextUnformatted(u8"PvP 本地预览 / 对局");
        if (is_host) {
            if (ImGui::Button(u8"开始本地 PvP 预览")) {
                start_requested = true;
            }
        } else {
            ImGui::TextDisabled(u8"客机视角: 仅查看房主下发的房间设置");
        }
        if (!err.empty()) {
            ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.55f, 1.0f), "%s", err.c_str());
        }
        if (!initialized_) {
            ImGui::TextDisabled(u8"PvP 运行时尚未初始化");
        }
#else
        (void)is_host;
        (void)err;
        (void)start_requested;
#endif
    }
    if (start_requested) {
        std::lock_guard<std::mutex> lock(state_mtx_);
        pending_preview_start_ = true;
        pending_preview_match_id_ = kPreviewMatchId;
        pending_preview_seed_ = kPreviewSeed;
    }
    return changed;
}

bool PvpRuntime::render_imgui_duel_hud_overlay() {
    bool draw_hud = false;
    bool draw_prompt = false;
    bool pending_invite = false;
    bool in_idle_lobby = false;
    StageFrame frame;
    DuelState state_copy;
    SeatId viewer = SeatId::Host;
    {
        std::lock_guard<std::mutex> lock(state_mtx_);
        if (!initialized_) {
            return false;
        }
        const bool authority_match = authority_ && authority_->initialized();
        const bool mirror_match = !is_host_ && mirror_ && mirror_->has_state();
        const bool active_match = authority_match || mirror_match;
        pending_invite = world_link_ && world_link_->invites().is_incoming();
        in_idle_lobby = world_link_ && world_link_->in_idle_lobby();
        if (!active_match && !pending_invite && !in_idle_lobby) {
            return false;
        }
        viewer = authority_match ? seat_for_role() : (mirror_ ? mirror_->local_seat() : seat_for_role());
        if (active_match) {
            state_copy = authority_match ? authority_->state() : mirror_->state();
            {
                std::lock_guard<std::mutex> frame_lock(frame_mtx_);
                frame = frame_cache_;
            }
            if (frame.revision != state_copy.revision ||
                frame.viewer_seat != to_stage_seat(viewer)) {
                frame = project_stage_frame(state_copy, viewer, &executor_);
            }
            draw_hud = true;
        } else {
            draw_prompt = true;
        }
    }

    std::vector<StageInputEvent> emitted;
    bool rendered = false;
    if (draw_hud) {
        rendered = render_duel_hud_imgui(frame, &state_copy, viewer, emitted);
    }
    if (draw_prompt) {
#if PGMP_PVP_RUNTIME_HAS_IMGUI
        if (ImGui::Begin(u8"PvP 对战邀请", nullptr,
                         ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse)) {
            const std::vector<std::string> lines =
                build_invite_prompt_lines(pending_invite, in_idle_lobby);
            for (const std::string& line : lines) {
                ImGui::TextUnformatted(line.c_str());
            }
            rendered = true;
        }
        ImGui::End();
#else
        (void)pending_invite;
        (void)in_idle_lobby;
#endif
    }
    if (!emitted.empty()) {
        std::lock_guard<std::mutex> queue_lock(input_mtx_);
        ui_inputs_.insert(ui_inputs_.end(), emitted.begin(), emitted.end());
    }
    return rendered;
}

pgmp::v3::RejectReasonV3 PvpRuntime::can_accept_client_in_lobby(bool has_connected_client) {
    std::lock_guard<std::mutex> lock(state_mtx_);
    if (!world_link_) {
        return pgmp::v3::RejectReasonV3::HostNotInLobby;
    }
    return world_link_->can_accept_client(has_connected_client);
}

bool PvpRuntime::has_active_match() const {
    std::lock_guard<std::mutex> lock(state_mtx_);
    if (authority_ && authority_->initialized()) {
        return true;
    }
    return !is_host_ && mirror_ && mirror_->has_state();
}

bool PvpRuntime::has_pending_incoming_invite() const {
    std::lock_guard<std::mutex> lock(state_mtx_);
    return world_link_ && world_link_->invites().is_incoming();
}

WorldLink* PvpRuntime::world_link() {
    std::lock_guard<std::mutex> lock(state_mtx_);
    return world_link_.get();
}

const WorldLink* PvpRuntime::world_link() const {
    std::lock_guard<std::mutex> lock(state_mtx_);
    return world_link_.get();
}

MatchAuthority* PvpRuntime::authority() {
    std::lock_guard<std::mutex> lock(state_mtx_);
    return authority_.get();
}

const MatchAuthority* PvpRuntime::authority() const {
    std::lock_guard<std::mutex> lock(state_mtx_);
    return authority_.get();
}

MatchMirror* PvpRuntime::mirror() {
    std::lock_guard<std::mutex> lock(state_mtx_);
    return mirror_.get();
}

const MatchMirror* PvpRuntime::mirror() const {
    std::lock_guard<std::mutex> lock(state_mtx_);
    return mirror_.get();
}

HostRecoveryCoordinator* PvpRuntime::host_recovery() {
    std::lock_guard<std::mutex> lock(state_mtx_);
    return host_recovery_.get();
}

const HostRecoveryCoordinator* PvpRuntime::host_recovery() const {
    std::lock_guard<std::mutex> lock(state_mtx_);
    return host_recovery_.get();
}

ClientRecoveryCoordinator* PvpRuntime::client_recovery() {
    std::lock_guard<std::mutex> lock(state_mtx_);
    return client_recovery_.get();
}

const ClientRecoveryCoordinator* PvpRuntime::client_recovery() const {
    std::lock_guard<std::mutex> lock(state_mtx_);
    return client_recovery_.get();
}

NativeStageUe& PvpRuntime::native_stage_ue() {
    return native_stage_ue_;
}

const NativeStageUe& PvpRuntime::native_stage_ue() const {
    return native_stage_ue_;
}

void PvpRuntime::drain_outbound(std::vector<OutboundMsgV3>& out) {
    std::lock_guard<std::mutex> lock(state_mtx_);
    out.insert(out.end(), outbound_queue_.begin(), outbound_queue_.end());
    outbound_queue_.clear();
}

} // namespace pgmp::pvp
