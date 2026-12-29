// allow: SIZE_OK — exhaustive PGMP v3 payload codec table for all message types
#include "messages.hpp"

#include <utility>

namespace pgmp::v3 {

namespace {

constexpr uint8_t kRoleCount = 2;
constexpr uint8_t kGameModeCount = 2;
constexpr uint8_t kWinnerSeatCount = 3;
constexpr uint8_t kRejectReasonCount = 7;
constexpr uint8_t kInviteRejectReasonCount = 5;

void write_enum_u8(Writer& w, uint8_t raw, uint8_t count) {
    if (raw >= count) {
        w.invalidate();
        return;
    }
    w.write_u8(raw);
}

template <typename E>
void write_enum(Writer& w, E value, uint8_t count) {
    write_enum_u8(w, static_cast<uint8_t>(value), count);
}

template <typename E>
bool read_enum(Reader& r, E& out, uint8_t count) {
    uint8_t raw = 0;
    if (!r.read_u8(raw) || raw >= count) return false;
    out = static_cast<E>(raw);
    return true;
}

void write_token(Writer& w, const std::array<uint8_t, 16>& token) {
    w.write_bytes(token.data(), token.size());
}

bool read_token(Reader& r, std::array<uint8_t, 16>& token) {
    return r.read_bytes(token.data(), token.size());
}

void write_blob(Writer& w, const std::vector<uint8_t>& bytes, uint32_t max_bytes) {
    if (bytes.size() > max_bytes) {
        w.invalidate();
        return;
    }
    w.write_u32(static_cast<uint32_t>(bytes.size()));
    w.write_bytes(bytes.data(), bytes.size());
}

bool read_blob(Reader& r, std::vector<uint8_t>& out, uint32_t max_bytes) {
    uint32_t len = 0;
    if (!r.read_u32(len)) return false;
    if (len > max_bytes || len > r.remaining()) return false;
    std::vector<uint8_t> tmp(len);
    if (len > 0 && !r.read_bytes(tmp.data(), len)) return false;
    out = std::move(tmp);
    return true;
}

void write_i32_list(Writer& w, const std::vector<int32_t>& items) {
    if (items.size() > kMaxVectorItems) {
        w.invalidate();
        return;
    }
    w.write_u32(static_cast<uint32_t>(items.size()));
    for (int32_t item : items) w.write_i32(item);
}

bool read_i32_list(Reader& r, std::vector<int32_t>& out) {
    uint32_t count = 0;
    if (!r.read_vector_size(count)) return false;
    if (count > r.remaining() / 4u) return false;
    std::vector<int32_t> tmp;
    tmp.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        int32_t item = 0;
        if (!r.read_i32(item)) return false;
        tmp.push_back(item);
    }
    out = std::move(tmp);
    return true;
}

void write_room_settings(Writer& w, const RoomSettingsV3& s) {
    w.write_u32(s.settings_revision);
    write_enum(w, s.mode, kGameModeCount);
    w.write_bool(s.fair_pvp);
    w.write_i64(s.starting_coins);
    w.write_i64(s.fam_starting_coins);
    w.write_i32(s.player_level);
    w.write_i32(s.alcohol_max);
    w.write_i32(s.base_hand_limit);
    w.write_i32(s.initial_hand_count);
    write_i32_list(w, s.unlocked_drink_ids);
    write_i32_list(w, s.unlocked_card_ids);
    write_i32_list(w, s.card_ranks);
    w.write_u32(s.profile_hash);
}

bool read_room_settings(Reader& r, RoomSettingsV3& s) {
    RoomSettingsV3 tmp{};
    if (!r.read_u32(tmp.settings_revision)) return false;
    if (!read_enum(r, tmp.mode, kGameModeCount)) return false;
    if (!r.read_bool(tmp.fair_pvp)) return false;
    if (!r.read_i64(tmp.starting_coins)) return false;
    if (!r.read_i64(tmp.fam_starting_coins)) return false;
    if (!r.read_i32(tmp.player_level)) return false;
    if (!r.read_i32(tmp.alcohol_max)) return false;
    if (!r.read_i32(tmp.base_hand_limit)) return false;
    if (!r.read_i32(tmp.initial_hand_count)) return false;
    if (!read_i32_list(r, tmp.unlocked_drink_ids)) return false;
    if (!read_i32_list(r, tmp.unlocked_card_ids)) return false;
    if (!read_i32_list(r, tmp.card_ranks)) return false;
    if (!r.read_u32(tmp.profile_hash)) return false;
    s = std::move(tmp);
    return true;
}

void write_presence_sample(Writer& w, const PresenceSampleV3& s) {
    w.write_u8(s.seat);
    w.write_f32(s.x);
    w.write_f32(s.y);
    w.write_f32(s.z);
    w.write_f32(s.yaw);
    w.write_u32(s.anim_state);
    w.write_u64(s.timestamp_ms);
}

bool read_presence_sample(Reader& r, PresenceSampleV3& s) {
    PresenceSampleV3 tmp{};
    if (!r.read_u8(tmp.seat)) return false;
    if (!r.read_f32(tmp.x)) return false;
    if (!r.read_f32(tmp.y)) return false;
    if (!r.read_f32(tmp.z)) return false;
    if (!r.read_f32(tmp.yaw)) return false;
    if (!r.read_u32(tmp.anim_state)) return false;
    if (!r.read_u64(tmp.timestamp_ms)) return false;
    s = tmp;
    return true;
}

void write_decision_option(Writer& w, const DecisionOptionV3& o) {
    w.write_u32(o.option_id);
    w.write_i32(o.param0);
    w.write_i32(o.param1);
    w.write_string(o.label);
}

bool read_decision_option(Reader& r, DecisionOptionV3& o) {
    DecisionOptionV3 tmp{};
    if (!r.read_u32(tmp.option_id)) return false;
    if (!r.read_i32(tmp.param0)) return false;
    if (!r.read_i32(tmp.param1)) return false;
    if (!r.read_string(tmp.label)) return false;
    o = std::move(tmp);
    return true;
}

void write_duel_event(Writer& w, const DuelEventEntryV3& e) {
    w.write_u32(e.event_id);
    w.write_u32(e.kind);
    w.write_u8(e.actor_seat);
    w.write_u8(e.target_seat);
    w.write_i32(e.arg0);
    w.write_i32(e.arg1);
    w.write_i32(e.arg2);
}

bool read_duel_event(Reader& r, DuelEventEntryV3& e) {
    DuelEventEntryV3 tmp{};
    if (!r.read_u32(tmp.event_id)) return false;
    if (!r.read_u32(tmp.kind)) return false;
    if (!r.read_u8(tmp.actor_seat)) return false;
    if (!r.read_u8(tmp.target_seat)) return false;
    if (!r.read_i32(tmp.arg0)) return false;
    if (!r.read_i32(tmp.arg1)) return false;
    if (!r.read_i32(tmp.arg2)) return false;
    e = tmp;
    return true;
}

} // namespace

bool is_valid_msg_type(uint16_t raw) noexcept {
    switch (static_cast<MsgTypeV3>(raw)) {
        case MsgTypeV3::Hello:
        case MsgTypeV3::HelloAck:
        case MsgTypeV3::Ping:
        case MsgTypeV3::Pong:
        case MsgTypeV3::Disconnect:
        case MsgTypeV3::RoomSettings:
        case MsgTypeV3::RoomSettingsAck:
        case MsgTypeV3::LobbyEnter:
        case MsgTypeV3::LobbyReady:
        case MsgTypeV3::PresenceBatch:
        case MsgTypeV3::AvatarState:
        case MsgTypeV3::InviteOffer:
        case MsgTypeV3::InviteResponse:
        case MsgTypeV3::InviteCancel:
        case MsgTypeV3::StageReady:
        case MsgTypeV3::MatchPrepare:
        case MsgTypeV3::DecisionRequest:
        case MsgTypeV3::DecisionResponse:
        case MsgTypeV3::DuelEvents:
        case MsgTypeV3::DuelDelta:
        case MsgTypeV3::SnapshotBegin:
        case MsgTypeV3::SnapshotChunk:
        case MsgTypeV3::SnapshotEnd:
        case MsgTypeV3::StateAck:
        case MsgTypeV3::ResyncRequest:
        case MsgTypeV3::Pause:
        case MsgTypeV3::Resume:
        case MsgTypeV3::MatchAbort:
        case MsgTypeV3::MatchResult:
        case MsgTypeV3::ReturnToLobby:
        case MsgTypeV3::CastPaidFamRule:
            return true;
    }
    return false;
}

// ============================================================================
// Session
// ============================================================================

std::vector<uint8_t> encode_payload(const HelloV3& msg) {
    Writer w;
    w.write_u16(msg.min_ver);
    w.write_u16(msg.max_ver);
    write_enum(w, msg.role, kRoleCount);
    w.write_u32(msg.game_build);
    w.write_u32(msg.capabilities);
    w.write_string(msg.player_name);
    w.write_u64(msg.client_nonce);
    write_token(w, msg.resume_token);
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, HelloV3& out) {
    Reader r(data, len);
    HelloV3 tmp{};
    if (!r.read_u16(tmp.min_ver)) return false;
    if (!r.read_u16(tmp.max_ver)) return false;
    if (!read_enum(r, tmp.role, kRoleCount)) return false;
    if (!r.read_u32(tmp.game_build)) return false;
    if (!r.read_u32(tmp.capabilities)) return false;
    if (!r.read_string(tmp.player_name)) return false;
    if (!r.read_u64(tmp.client_nonce)) return false;
    if (!read_token(r, tmp.resume_token)) return false;
    if (r.remaining() != 0) return false;
    out = std::move(tmp);
    return true;
}

std::vector<uint8_t> encode_payload(const HelloAckV3& msg) {
    Writer w;
    w.write_bool(msg.accepted);
    write_enum(w, msg.reject_reason, kRejectReasonCount);
    w.write_u8(msg.assigned_slot);
    w.write_u32(msg.negotiated_caps);
    w.write_u32(msg.session_id);
    w.write_u32(msg.host_epoch);
    w.write_string(msg.peer_name);
    write_token(w, msg.resume_token);
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, HelloAckV3& out) {
    Reader r(data, len);
    HelloAckV3 tmp{};
    if (!r.read_bool(tmp.accepted)) return false;
    if (!read_enum(r, tmp.reject_reason, kRejectReasonCount)) return false;
    if (!r.read_u8(tmp.assigned_slot)) return false;
    if (!r.read_u32(tmp.negotiated_caps)) return false;
    if (!r.read_u32(tmp.session_id)) return false;
    if (!r.read_u32(tmp.host_epoch)) return false;
    if (!r.read_string(tmp.peer_name)) return false;
    if (!read_token(r, tmp.resume_token)) return false;
    if (r.remaining() != 0) return false;
    out = std::move(tmp);
    return true;
}

std::vector<uint8_t> encode_payload(const PingPongV3& msg) {
    Writer w;
    w.write_u64(msg.timestamp_ms);
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, PingPongV3& out) {
    Reader r(data, len);
    PingPongV3 tmp{};
    if (!r.read_u64(tmp.timestamp_ms)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const DisconnectV3& msg) {
    Writer w;
    w.write_u32(msg.reason);
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, DisconnectV3& out) {
    Reader r(data, len);
    DisconnectV3 tmp{};
    if (!r.read_u32(tmp.reason)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

// ============================================================================
// Room / Lobby
// ============================================================================

std::vector<uint8_t> encode_payload(const RoomSettingsV3& msg) {
    Writer w;
    write_room_settings(w, msg);
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, RoomSettingsV3& out) {
    Reader r(data, len);
    RoomSettingsV3 tmp{};
    if (!read_room_settings(r, tmp)) return false;
    if (r.remaining() != 0) return false;
    out = std::move(tmp);
    return true;
}

std::vector<uint8_t> encode_payload(const RoomSettingsAckV3& msg) {
    Writer w;
    w.write_u32(msg.settings_revision);
    w.write_u32(msg.profile_hash);
    w.write_bool(msg.accepted);
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, RoomSettingsAckV3& out) {
    Reader r(data, len);
    RoomSettingsAckV3 tmp{};
    if (!r.read_u32(tmp.settings_revision)) return false;
    if (!r.read_u32(tmp.profile_hash)) return false;
    if (!r.read_bool(tmp.accepted)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const LobbyEnterV3& msg) {
    Writer w;
    w.write_string(msg.map_path);
    w.write_u32(msg.guest_variant);
    w.write_f32(msg.host_x);
    w.write_f32(msg.host_y);
    w.write_f32(msg.host_z);
    w.write_f32(msg.host_yaw);
    write_room_settings(w, msg.settings);
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, LobbyEnterV3& out) {
    Reader r(data, len);
    LobbyEnterV3 tmp{};
    if (!r.read_string(tmp.map_path)) return false;
    if (!r.read_u32(tmp.guest_variant)) return false;
    if (!r.read_f32(tmp.host_x)) return false;
    if (!r.read_f32(tmp.host_y)) return false;
    if (!r.read_f32(tmp.host_z)) return false;
    if (!r.read_f32(tmp.host_yaw)) return false;
    if (!read_room_settings(r, tmp.settings)) return false;
    if (r.remaining() != 0) return false;
    out = std::move(tmp);
    return true;
}

std::vector<uint8_t> encode_payload(const LobbyReadyV3& msg) {
    Writer w;
    w.write_string(msg.map_path);
    w.write_u32(msg.travel_generation);
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, LobbyReadyV3& out) {
    Reader r(data, len);
    LobbyReadyV3 tmp{};
    if (!r.read_string(tmp.map_path)) return false;
    if (!r.read_u32(tmp.travel_generation)) return false;
    if (r.remaining() != 0) return false;
    out = std::move(tmp);
    return true;
}

std::vector<uint8_t> encode_payload(const PresenceSampleV3& msg) {
    Writer w;
    write_presence_sample(w, msg);
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, PresenceSampleV3& out) {
    Reader r(data, len);
    PresenceSampleV3 tmp{};
    if (!read_presence_sample(r, tmp)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const PresenceBatchV3& msg) {
    Writer w;
    w.write_vector_size(static_cast<uint32_t>(msg.samples.size()));
    for (const PresenceSampleV3& sample : msg.samples) {
        write_presence_sample(w, sample);
    }
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, PresenceBatchV3& out) {
    Reader r(data, len);
    PresenceBatchV3 tmp{};
    uint32_t count = 0;
    if (!r.read_vector_size(count)) return false;
    constexpr size_t kMinSampleBytes = 1u + 4u * 4u + 4u + 8u;
    if (count > r.remaining() / kMinSampleBytes) return false;
    tmp.samples.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        PresenceSampleV3 sample{};
        if (!read_presence_sample(r, sample)) return false;
        tmp.samples.push_back(sample);
    }
    if (r.remaining() != 0) return false;
    out = std::move(tmp);
    return true;
}

std::vector<uint8_t> encode_payload(const AvatarStateV3& msg) {
    Writer w;
    w.write_u8(msg.seat);
    w.write_u32(msg.flipbook_id);
    w.write_u32(msg.tint_rgba);
    w.write_string(msg.display_name);
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, AvatarStateV3& out) {
    Reader r(data, len);
    AvatarStateV3 tmp{};
    if (!r.read_u8(tmp.seat)) return false;
    if (!r.read_u32(tmp.flipbook_id)) return false;
    if (!r.read_u32(tmp.tint_rgba)) return false;
    if (!r.read_string(tmp.display_name)) return false;
    if (r.remaining() != 0) return false;
    out = std::move(tmp);
    return true;
}

std::vector<uint8_t> encode_payload(const InviteOfferV3& msg) {
    Writer w;
    w.write_u32(msg.invite_id);
    w.write_u32(msg.settings_revision);
    w.write_u32(msg.profile_hash);
    w.write_u32(msg.timeout_ms);
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, InviteOfferV3& out) {
    Reader r(data, len);
    InviteOfferV3 tmp{};
    if (!r.read_u32(tmp.invite_id)) return false;
    if (!r.read_u32(tmp.settings_revision)) return false;
    if (!r.read_u32(tmp.profile_hash)) return false;
    if (!r.read_u32(tmp.timeout_ms)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const InviteResponseV3& msg) {
    Writer w;
    w.write_u32(msg.invite_id);
    w.write_bool(msg.accepted);
    write_enum(w, msg.reject_reason, kInviteRejectReasonCount);
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, InviteResponseV3& out) {
    Reader r(data, len);
    InviteResponseV3 tmp{};
    if (!r.read_u32(tmp.invite_id)) return false;
    if (!r.read_bool(tmp.accepted)) return false;
    if (!read_enum(r, tmp.reject_reason, kInviteRejectReasonCount)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const InviteCancelV3& msg) {
    Writer w;
    w.write_u32(msg.invite_id);
    w.write_u32(msg.reason);
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, InviteCancelV3& out) {
    Reader r(data, len);
    InviteCancelV3 tmp{};
    if (!r.read_u32(tmp.invite_id)) return false;
    if (!r.read_u32(tmp.reason)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const StageReadyV3& msg) {
    Writer w;
    w.write_u32(msg.match_id);
    w.write_u8(msg.seat);
    w.write_bool(msg.stage_ok);
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, StageReadyV3& out) {
    Reader r(data, len);
    StageReadyV3 tmp{};
    if (!r.read_u32(tmp.match_id)) return false;
    if (!r.read_u8(tmp.seat)) return false;
    if (!r.read_bool(tmp.stage_ok)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

// ============================================================================
// Match
// ============================================================================

std::vector<uint8_t> encode_payload(const MatchPrepareV3& msg) {
    Writer w;
    w.write_u32(msg.match_id);
    write_enum(w, msg.mode, kGameModeCount);
    w.write_u8(msg.assigned_seat);
    w.write_string(msg.duel_map_path);
    w.write_u32(msg.profile_hash);
    w.write_u32(msg.session_seed_hint);
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, MatchPrepareV3& out) {
    Reader r(data, len);
    MatchPrepareV3 tmp{};
    if (!r.read_u32(tmp.match_id)) return false;
    if (!read_enum(r, tmp.mode, kGameModeCount)) return false;
    if (!r.read_u8(tmp.assigned_seat)) return false;
    if (!r.read_string(tmp.duel_map_path)) return false;
    if (!r.read_u32(tmp.profile_hash)) return false;
    if (!r.read_u32(tmp.session_seed_hint)) return false;
    if (r.remaining() != 0) return false;
    out = std::move(tmp);
    return true;
}

std::vector<uint8_t> encode_payload(const DecisionOptionV3& msg) {
    Writer w;
    write_decision_option(w, msg);
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, DecisionOptionV3& out) {
    Reader r(data, len);
    DecisionOptionV3 tmp{};
    if (!read_decision_option(r, tmp)) return false;
    if (r.remaining() != 0) return false;
    out = std::move(tmp);
    return true;
}

std::vector<uint8_t> encode_payload(const DecisionRequestV3& msg) {
    Writer w;
    write_envelope(w, msg.env);
    w.write_u32(msg.decision_id);
    w.write_u8(msg.seat);
    w.write_u32(msg.kind);
    w.write_u32(msg.context_hash);
    w.write_vector_size(static_cast<uint32_t>(msg.options.size()));
    for (const DecisionOptionV3& option : msg.options) {
        write_decision_option(w, option);
    }
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, DecisionRequestV3& out) {
    Reader r(data, len);
    DecisionRequestV3 tmp{};
    if (!read_envelope(r, tmp.env)) return false;
    if (!r.read_u32(tmp.decision_id)) return false;
    if (!r.read_u8(tmp.seat)) return false;
    if (!r.read_u32(tmp.kind)) return false;
    if (!r.read_u32(tmp.context_hash)) return false;
    uint32_t count = 0;
    if (!r.read_vector_size(count)) return false;
    constexpr size_t kMinOptionBytes = 4u + 4u + 4u + 4u;
    if (count > r.remaining() / kMinOptionBytes) return false;
    tmp.options.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        DecisionOptionV3 option{};
        if (!read_decision_option(r, option)) return false;
        tmp.options.push_back(std::move(option));
    }
    if (r.remaining() != 0) return false;
    out = std::move(tmp);
    return true;
}

std::vector<uint8_t> encode_payload(const DecisionResponseV3& msg) {
    Writer w;
    write_envelope(w, msg.env);
    w.write_u32(msg.decision_id);
    w.write_u32(msg.selected_option_id);
    w.write_u32(msg.idempotency_key);
    w.write_i32(msg.param0);
    w.write_i32(msg.param1);
    w.write_i32(msg.param2);
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, DecisionResponseV3& out) {
    Reader r(data, len);
    DecisionResponseV3 tmp{};
    if (!read_envelope(r, tmp.env)) return false;
    if (!r.read_u32(tmp.decision_id)) return false;
    if (!r.read_u32(tmp.selected_option_id)) return false;
    if (!r.read_u32(tmp.idempotency_key)) return false;
    if (!r.read_i32(tmp.param0)) return false;
    if (!r.read_i32(tmp.param1)) return false;
    if (!r.read_i32(tmp.param2)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const CastPaidFamRuleV3& msg) {
    if (msg.rule_id == 0u) return {};
    Writer w;
    write_envelope(w, msg.env);
    w.write_u32(msg.rule_id);
    w.write_u64(msg.idempotency_key);
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, CastPaidFamRuleV3& out) {
    Reader r(data, len);
    CastPaidFamRuleV3 tmp{};
    if (!read_envelope(r, tmp.env)) return false;
    if (!r.read_u32(tmp.rule_id)) return false;
    if (!r.read_u64(tmp.idempotency_key)) return false;
    if (tmp.rule_id == 0u) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const DuelEventEntryV3& msg) {
    Writer w;
    write_duel_event(w, msg);
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, DuelEventEntryV3& out) {
    Reader r(data, len);
    DuelEventEntryV3 tmp{};
    if (!read_duel_event(r, tmp)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const DuelEventsV3& msg) {
    Writer w;
    write_envelope(w, msg.env);
    w.write_vector_size(static_cast<uint32_t>(msg.events.size()));
    for (const DuelEventEntryV3& event : msg.events) {
        write_duel_event(w, event);
    }
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, DuelEventsV3& out) {
    Reader r(data, len);
    DuelEventsV3 tmp{};
    if (!read_envelope(r, tmp.env)) return false;
    uint32_t count = 0;
    if (!r.read_vector_size(count)) return false;
    constexpr size_t kMinEventBytes = 4u + 4u + 2u + 4u + 4u + 4u;
    if (count > r.remaining() / kMinEventBytes) return false;
    tmp.events.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        DuelEventEntryV3 event{};
        if (!read_duel_event(r, event)) return false;
        tmp.events.push_back(event);
    }
    if (r.remaining() != 0) return false;
    out = std::move(tmp);
    return true;
}

std::vector<uint8_t> encode_payload(const DuelDeltaV3& msg) {
    Writer w;
    write_envelope(w, msg.env);
    w.write_u32(msg.base_revision);
    w.write_u32(msg.new_hash);
    write_blob(w, msg.payload_bytes, kMaxPayloadBytes);
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, DuelDeltaV3& out) {
    Reader r(data, len);
    DuelDeltaV3 tmp{};
    if (!read_envelope(r, tmp.env)) return false;
    if (!r.read_u32(tmp.base_revision)) return false;
    if (!r.read_u32(tmp.new_hash)) return false;
    if (!read_blob(r, tmp.payload_bytes, kMaxPayloadBytes)) return false;
    if (r.remaining() != 0) return false;
    out = std::move(tmp);
    return true;
}

std::vector<uint8_t> encode_payload(const SnapshotBeginV3& msg) {
    Writer w;
    write_envelope(w, msg.env);
    w.write_u32(msg.snapshot_id);
    w.write_u32(msg.total_bytes);
    w.write_u32(msg.chunk_count);
    w.write_u32(msg.state_hash);
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, SnapshotBeginV3& out) {
    Reader r(data, len);
    SnapshotBeginV3 tmp{};
    if (!read_envelope(r, tmp.env)) return false;
    if (!r.read_u32(tmp.snapshot_id)) return false;
    if (!r.read_u32(tmp.total_bytes)) return false;
    if (!r.read_u32(tmp.chunk_count)) return false;
    if (!r.read_u32(tmp.state_hash)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const SnapshotChunkV3& msg) {
    Writer w;
    write_envelope(w, msg.env);
    w.write_u32(msg.snapshot_id);
    w.write_u32(msg.chunk_index);
    write_blob(w, msg.data, kMaxSnapshotChunkBytes);
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, SnapshotChunkV3& out) {
    Reader r(data, len);
    SnapshotChunkV3 tmp{};
    if (!read_envelope(r, tmp.env)) return false;
    if (!r.read_u32(tmp.snapshot_id)) return false;
    if (!r.read_u32(tmp.chunk_index)) return false;
    if (!read_blob(r, tmp.data, kMaxSnapshotChunkBytes)) return false;
    if (r.remaining() != 0) return false;
    out = std::move(tmp);
    return true;
}

std::vector<uint8_t> encode_payload(const SnapshotEndV3& msg) {
    Writer w;
    write_envelope(w, msg.env);
    w.write_u32(msg.snapshot_id);
    w.write_u32(msg.state_hash);
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, SnapshotEndV3& out) {
    Reader r(data, len);
    SnapshotEndV3 tmp{};
    if (!read_envelope(r, tmp.env)) return false;
    if (!r.read_u32(tmp.snapshot_id)) return false;
    if (!r.read_u32(tmp.state_hash)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const StateAckV3& msg) {
    Writer w;
    write_envelope(w, msg.env);
    w.write_u32(msg.acked_revision);
    w.write_u32(msg.acked_event_id);
    w.write_u32(msg.acked_decision_id);
    w.write_u32(msg.state_hash);
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, StateAckV3& out) {
    Reader r(data, len);
    StateAckV3 tmp{};
    if (!read_envelope(r, tmp.env)) return false;
    if (!r.read_u32(tmp.acked_revision)) return false;
    if (!r.read_u32(tmp.acked_event_id)) return false;
    if (!r.read_u32(tmp.acked_decision_id)) return false;
    if (!r.read_u32(tmp.state_hash)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const ResyncRequestV3& msg) {
    Writer w;
    write_envelope(w, msg.env);
    w.write_u32(msg.last_good_revision);
    w.write_u32(msg.reason);
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, ResyncRequestV3& out) {
    Reader r(data, len);
    ResyncRequestV3 tmp{};
    if (!read_envelope(r, tmp.env)) return false;
    if (!r.read_u32(tmp.last_good_revision)) return false;
    if (!r.read_u32(tmp.reason)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const PauseV3& msg) {
    Writer w;
    write_envelope(w, msg.env);
    w.write_u32(msg.reason);
    w.write_u32(msg.pending_decision_id);
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, PauseV3& out) {
    Reader r(data, len);
    PauseV3 tmp{};
    if (!read_envelope(r, tmp.env)) return false;
    if (!r.read_u32(tmp.reason)) return false;
    if (!r.read_u32(tmp.pending_decision_id)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const ResumeV3& msg) {
    Writer w;
    write_envelope(w, msg.env);
    w.write_u32(msg.resumed_revision);
    w.write_u32(msg.pending_decision_id);
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, ResumeV3& out) {
    Reader r(data, len);
    ResumeV3 tmp{};
    if (!read_envelope(r, tmp.env)) return false;
    if (!r.read_u32(tmp.resumed_revision)) return false;
    if (!r.read_u32(tmp.pending_decision_id)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const MatchAbortV3& msg) {
    Writer w;
    write_envelope(w, msg.env);
    w.write_u32(msg.reason);
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, MatchAbortV3& out) {
    Reader r(data, len);
    MatchAbortV3 tmp{};
    if (!read_envelope(r, tmp.env)) return false;
    if (!r.read_u32(tmp.reason)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const MatchResultV3& msg) {
    Writer w;
    write_envelope(w, msg.env);
    write_enum(w, msg.winner_seat, kWinnerSeatCount);
    w.write_i32(msg.host_alcohol);
    w.write_i32(msg.client_alcohol);
    w.write_bool(msg.host_busted);
    w.write_bool(msg.client_busted);
    w.write_bool(msg.overkill);
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, MatchResultV3& out) {
    Reader r(data, len);
    MatchResultV3 tmp{};
    if (!read_envelope(r, tmp.env)) return false;
    if (!read_enum(r, tmp.winner_seat, kWinnerSeatCount)) return false;
    if (!r.read_i32(tmp.host_alcohol)) return false;
    if (!r.read_i32(tmp.client_alcohol)) return false;
    if (!r.read_bool(tmp.host_busted)) return false;
    if (!r.read_bool(tmp.client_busted)) return false;
    if (!r.read_bool(tmp.overkill)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const ReturnToLobbyV3& msg) {
    Writer w;
    write_envelope(w, msg.env);
    w.write_string(msg.lobby_map_path);
    return w.ok() ? w.take() : std::vector<uint8_t>{};
}

bool decode_payload(const uint8_t* data, size_t len, ReturnToLobbyV3& out) {
    Reader r(data, len);
    ReturnToLobbyV3 tmp{};
    if (!read_envelope(r, tmp.env)) return false;
    if (!r.read_string(tmp.lobby_map_path)) return false;
    if (r.remaining() != 0) return false;
    out = std::move(tmp);
    return true;
}

} // namespace pgmp::v3
