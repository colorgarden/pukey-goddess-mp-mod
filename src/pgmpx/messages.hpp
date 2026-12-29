// allow: SIZE_OK — exhaustive PGMP v3 message type table and payload structs
#pragma once

#include "wire.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace pgmp::v3 {

// ============================================================================
// Capabilities
// ============================================================================

enum CapFlags : uint32_t {
    kCapModeA = 1u << 0,
    kCapModeB = 1u << 1,
    kCapFairPvP = 1u << 2,
    kCapLobbySync = 1u << 3,
    kCapReconnect = 1u << 4,
    kCapAvatarPaper2D = 1u << 5,
    kCapPaidFamRule = 1u << 6,
    kCapRequiredAll = 0x7Fu,
};

// ============================================================================
// Message types
// ============================================================================

enum class MsgTypeV3 : uint16_t {
    // Session
    Hello = 0x0101,
    HelloAck = 0x0102,
    Ping = 0x0103,
    Pong = 0x0104,
    Disconnect = 0x0105,

    // Room / Lobby
    RoomSettings = 0x0110,
    RoomSettingsAck = 0x0111,
    LobbyEnter = 0x0112,
    LobbyReady = 0x0113,
    PresenceBatch = 0x0114,
    AvatarState = 0x0115,
    InviteOffer = 0x0116,
    InviteResponse = 0x0117,
    InviteCancel = 0x0118,
    StageReady = 0x0119,

    // Match
    MatchPrepare = 0x0120,
    DecisionRequest = 0x0121,
    DecisionResponse = 0x0122,
    DuelEvents = 0x0123,
    DuelDelta = 0x0124,
    SnapshotBegin = 0x0125,
    SnapshotChunk = 0x0126,
    SnapshotEnd = 0x0127,
    StateAck = 0x0128,
    ResyncRequest = 0x0129,
    Pause = 0x012A,
    Resume = 0x012B,
    MatchAbort = 0x012C,
    MatchResult = 0x012D,
    ReturnToLobby = 0x012E,
    CastPaidFamRule = 0x012F,
};

bool is_valid_msg_type(uint16_t raw) noexcept;

// ============================================================================
// Payload enums
// ============================================================================

enum class RoleV3 : uint8_t {
    Host = 0,
    Client = 1,
};

enum class GameModeV3 : uint8_t {
    ModeA = 0,
    ModeB = 1,
};

enum class WinnerSeatV3 : uint8_t {
    Host = 0,
    Client = 1,
    Draw = 2,
};

enum class RejectReasonV3 : uint8_t {
    None = 0,
    VersionMismatch = 1,
    BuildMismatch = 2,
    MissingCapability = 3,
    HostNotInLobby = 4,
    RoomFull = 5,
    InvalidResumeToken = 6,
};

using HelloRejectReasonV3 = RejectReasonV3;

enum class InviteRejectReasonV3 : uint8_t {
    None = 0,
    Declined = 1,
    Timeout = 2,
    RoomFull = 3,
    NotReady = 4,
};

// ============================================================================
// Session payloads
// ============================================================================

struct HelloV3 {
    uint16_t min_ver = kProtocolVersion;
    uint16_t max_ver = kProtocolVersion;
    RoleV3 role = RoleV3::Client;
    uint32_t game_build = kGameBuildSig;
    uint32_t capabilities = 0;
    std::string player_name;
    uint64_t client_nonce = 0;
    std::array<uint8_t, 16> resume_token{};
};

struct HelloAckV3 {
    bool accepted = false;
    RejectReasonV3 reject_reason = RejectReasonV3::None;
    uint8_t assigned_slot = 0;
    uint32_t negotiated_caps = 0;
    uint32_t session_id = 0;
    uint32_t host_epoch = 0;
    std::string peer_name;
    std::array<uint8_t, 16> resume_token{};
};

struct PingPongV3 {
    uint64_t timestamp_ms = 0;
};

struct DisconnectV3 {
    uint32_t reason = 0;
};

// ============================================================================
// Room / Lobby payloads
// ============================================================================

struct RoomSettingsV3 {
    uint32_t settings_revision = 0;
    GameModeV3 mode = GameModeV3::ModeA;
    bool fair_pvp = false;
    int64_t starting_coins = 0;
    int64_t fam_starting_coins = 0;
    int32_t player_level = 0;
    int32_t alcohol_max = 0;
    int32_t base_hand_limit = 0;
    int32_t initial_hand_count = 0;
    std::vector<int32_t> unlocked_drink_ids;
    std::vector<int32_t> unlocked_card_ids;
    std::vector<int32_t> card_ranks;
    uint32_t profile_hash = 0;
};

struct RoomSettingsAckV3 {
    uint32_t settings_revision = 0;
    uint32_t profile_hash = 0;
    bool accepted = false;
};

struct LobbyEnterV3 {
    std::string map_path;
    uint32_t guest_variant = 0;
    float host_x = 0.0f;
    float host_y = 0.0f;
    float host_z = 0.0f;
    float host_yaw = 0.0f;
    RoomSettingsV3 settings;
};

struct LobbyReadyV3 {
    std::string map_path;
    uint32_t travel_generation = 0;
};

struct PresenceSampleV3 {
    uint8_t seat = 0;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float yaw = 0.0f;
    uint32_t anim_state = 0;
    uint64_t timestamp_ms = 0;
};

struct PresenceBatchV3 {
    std::vector<PresenceSampleV3> samples;
};

struct AvatarStateV3 {
    uint8_t seat = 0;
    uint32_t flipbook_id = 0;
    uint32_t tint_rgba = 0;
    std::string display_name;
};

struct InviteOfferV3 {
    uint32_t invite_id = 0;
    uint32_t settings_revision = 0;
    uint32_t profile_hash = 0;
    uint32_t timeout_ms = 0;
};

struct InviteResponseV3 {
    uint32_t invite_id = 0;
    bool accepted = false;
    InviteRejectReasonV3 reject_reason = InviteRejectReasonV3::None;
};

struct InviteCancelV3 {
    uint32_t invite_id = 0;
    uint32_t reason = 0;
};

struct StageReadyV3 {
    uint32_t match_id = 0;
    uint8_t seat = 0;
    bool stage_ok = false;
};

// ============================================================================
// Match payloads
// ============================================================================

struct MatchPrepareV3 {
    uint32_t match_id = 0;
    GameModeV3 mode = GameModeV3::ModeA;
    uint8_t assigned_seat = 0;
    std::string duel_map_path;
    uint32_t profile_hash = 0;
    uint32_t session_seed_hint = 0;
};

struct DecisionOptionV3 {
    uint32_t option_id = 0;
    int32_t param0 = 0;
    int32_t param1 = 0;
    std::string label;
};

struct DecisionRequestV3 {
    Envelope env;
    uint32_t decision_id = 0;
    uint8_t seat = 0;
    uint32_t kind = 0;
    uint32_t context_hash = 0;
    std::vector<DecisionOptionV3> options;
};

struct DecisionResponseV3 {
    Envelope env;
    uint32_t decision_id = 0;
    uint32_t selected_option_id = 0;
    uint32_t idempotency_key = 0;
    int32_t param0 = 0;
    int32_t param1 = -1;
    int32_t param2 = 0;
};

struct CastPaidFamRuleV3 {
    Envelope env;
    uint32_t rule_id = 0;
    uint64_t idempotency_key = 0;
};

struct DuelEventEntryV3 {
    uint32_t event_id = 0;
    uint32_t kind = 0;
    uint8_t actor_seat = 0;
    uint8_t target_seat = 0;
    int32_t arg0 = 0;
    int32_t arg1 = 0;
    int32_t arg2 = 0;
};

struct DuelEventsV3 {
    Envelope env;
    std::vector<DuelEventEntryV3> events;
};

struct DuelDeltaV3 {
    Envelope env;
    uint32_t base_revision = 0;
    uint32_t new_hash = 0;
    std::vector<uint8_t> payload_bytes;
};

struct SnapshotBeginV3 {
    Envelope env;
    uint32_t snapshot_id = 0;
    uint32_t total_bytes = 0;
    uint32_t chunk_count = 0;
    uint32_t state_hash = 0;
};

struct SnapshotChunkV3 {
    Envelope env;
    uint32_t snapshot_id = 0;
    uint32_t chunk_index = 0;
    std::vector<uint8_t> data;
};

struct SnapshotEndV3 {
    Envelope env;
    uint32_t snapshot_id = 0;
    uint32_t state_hash = 0;
};

struct StateAckV3 {
    Envelope env;
    uint32_t acked_revision = 0;
    uint32_t acked_event_id = 0;
    uint32_t acked_decision_id = 0;
    uint32_t state_hash = 0;
};

struct ResyncRequestV3 {
    Envelope env;
    uint32_t last_good_revision = 0;
    uint32_t reason = 0;
};

struct PauseV3 {
    Envelope env;
    uint32_t reason = 0;
    uint32_t pending_decision_id = 0;
};

struct ResumeV3 {
    Envelope env;
    uint32_t resumed_revision = 0;
    uint32_t pending_decision_id = 0;
};

struct MatchAbortV3 {
    Envelope env;
    uint32_t reason = 0;
};

struct MatchResultV3 {
    Envelope env;
    WinnerSeatV3 winner_seat = WinnerSeatV3::Draw;
    int32_t host_alcohol = 0;
    int32_t client_alcohol = 0;
    bool host_busted = false;
    bool client_busted = false;
    bool overkill = false;
};

struct ReturnToLobbyV3 {
    Envelope env;
    std::string lobby_map_path;
};

// ============================================================================
// Payload codecs (implemented in messages.cpp)
// ============================================================================

std::vector<uint8_t> encode_payload(const HelloV3& msg);
bool decode_payload(const uint8_t* data, size_t len, HelloV3& out);
std::vector<uint8_t> encode_payload(const HelloAckV3& msg);
bool decode_payload(const uint8_t* data, size_t len, HelloAckV3& out);
std::vector<uint8_t> encode_payload(const PingPongV3& msg);
bool decode_payload(const uint8_t* data, size_t len, PingPongV3& out);
std::vector<uint8_t> encode_payload(const DisconnectV3& msg);
bool decode_payload(const uint8_t* data, size_t len, DisconnectV3& out);

std::vector<uint8_t> encode_payload(const RoomSettingsV3& msg);
bool decode_payload(const uint8_t* data, size_t len, RoomSettingsV3& out);
std::vector<uint8_t> encode_payload(const RoomSettingsAckV3& msg);
bool decode_payload(const uint8_t* data, size_t len, RoomSettingsAckV3& out);
std::vector<uint8_t> encode_payload(const LobbyEnterV3& msg);
bool decode_payload(const uint8_t* data, size_t len, LobbyEnterV3& out);
std::vector<uint8_t> encode_payload(const LobbyReadyV3& msg);
bool decode_payload(const uint8_t* data, size_t len, LobbyReadyV3& out);
std::vector<uint8_t> encode_payload(const PresenceSampleV3& msg);
bool decode_payload(const uint8_t* data, size_t len, PresenceSampleV3& out);
std::vector<uint8_t> encode_payload(const PresenceBatchV3& msg);
bool decode_payload(const uint8_t* data, size_t len, PresenceBatchV3& out);
std::vector<uint8_t> encode_payload(const AvatarStateV3& msg);
bool decode_payload(const uint8_t* data, size_t len, AvatarStateV3& out);
std::vector<uint8_t> encode_payload(const InviteOfferV3& msg);
bool decode_payload(const uint8_t* data, size_t len, InviteOfferV3& out);
std::vector<uint8_t> encode_payload(const InviteResponseV3& msg);
bool decode_payload(const uint8_t* data, size_t len, InviteResponseV3& out);
std::vector<uint8_t> encode_payload(const InviteCancelV3& msg);
bool decode_payload(const uint8_t* data, size_t len, InviteCancelV3& out);
std::vector<uint8_t> encode_payload(const StageReadyV3& msg);
bool decode_payload(const uint8_t* data, size_t len, StageReadyV3& out);

std::vector<uint8_t> encode_payload(const MatchPrepareV3& msg);
bool decode_payload(const uint8_t* data, size_t len, MatchPrepareV3& out);
std::vector<uint8_t> encode_payload(const DecisionOptionV3& msg);
bool decode_payload(const uint8_t* data, size_t len, DecisionOptionV3& out);
std::vector<uint8_t> encode_payload(const DecisionRequestV3& msg);
bool decode_payload(const uint8_t* data, size_t len, DecisionRequestV3& out);
std::vector<uint8_t> encode_payload(const DecisionResponseV3& msg);
bool decode_payload(const uint8_t* data, size_t len, DecisionResponseV3& out);
std::vector<uint8_t> encode_payload(const CastPaidFamRuleV3& msg);
bool decode_payload(const uint8_t* data, size_t len, CastPaidFamRuleV3& out);
std::vector<uint8_t> encode_payload(const DuelEventEntryV3& msg);
bool decode_payload(const uint8_t* data, size_t len, DuelEventEntryV3& out);
std::vector<uint8_t> encode_payload(const DuelEventsV3& msg);
bool decode_payload(const uint8_t* data, size_t len, DuelEventsV3& out);
std::vector<uint8_t> encode_payload(const DuelDeltaV3& msg);
bool decode_payload(const uint8_t* data, size_t len, DuelDeltaV3& out);
std::vector<uint8_t> encode_payload(const SnapshotBeginV3& msg);
bool decode_payload(const uint8_t* data, size_t len, SnapshotBeginV3& out);
std::vector<uint8_t> encode_payload(const SnapshotChunkV3& msg);
bool decode_payload(const uint8_t* data, size_t len, SnapshotChunkV3& out);
std::vector<uint8_t> encode_payload(const SnapshotEndV3& msg);
bool decode_payload(const uint8_t* data, size_t len, SnapshotEndV3& out);
std::vector<uint8_t> encode_payload(const StateAckV3& msg);
bool decode_payload(const uint8_t* data, size_t len, StateAckV3& out);
std::vector<uint8_t> encode_payload(const ResyncRequestV3& msg);
bool decode_payload(const uint8_t* data, size_t len, ResyncRequestV3& out);
std::vector<uint8_t> encode_payload(const PauseV3& msg);
bool decode_payload(const uint8_t* data, size_t len, PauseV3& out);
std::vector<uint8_t> encode_payload(const ResumeV3& msg);
bool decode_payload(const uint8_t* data, size_t len, ResumeV3& out);
std::vector<uint8_t> encode_payload(const MatchAbortV3& msg);
bool decode_payload(const uint8_t* data, size_t len, MatchAbortV3& out);
std::vector<uint8_t> encode_payload(const MatchResultV3& msg);
bool decode_payload(const uint8_t* data, size_t len, MatchResultV3& out);
std::vector<uint8_t> encode_payload(const ReturnToLobbyV3& msg);
bool decode_payload(const uint8_t* data, size_t len, ReturnToLobbyV3& out);

// Vector overloads.
template <typename T>
bool decode_payload(const std::vector<uint8_t>& bytes, T& out) {
    return decode_payload(bytes.data(), bytes.size(), out);
}

template <typename T>
bool encode_message(MsgTypeV3 type, uint32_t seq, const T& msg, std::vector<uint8_t>& out) {
    const std::vector<uint8_t> payload = encode_payload(msg);
    if (payload.empty()) return false;
    return encode_frame(static_cast<uint16_t>(type), seq, payload.data(),
                        static_cast<uint32_t>(payload.size()), out);
}

template <typename T>
bool decode_message(const DecodedFrameV3& frame, MsgTypeV3 expected, T& out) {
    if (frame.msg_type != static_cast<uint16_t>(expected)) return false;
    return decode_payload(frame.payload.data(), frame.payload.size(), out);
}

} // namespace pgmp::v3
