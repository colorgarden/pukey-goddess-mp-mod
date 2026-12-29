#include "../src/pgmpx/messages.hpp"
#include "../src/pgmpx/wire.hpp"
#include "test_support.hpp"

#include <atomic>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

using namespace pgmp::v3;

namespace {

Envelope make_env() {
    Envelope env;
    env.match_id = 0x11223344u;
    env.epoch = 7;
    env.revision = 42;
    env.request_id = 9001;
    env.flags = 0x5Au;
    return env;
}

std::array<uint8_t, 16> make_token(uint8_t seed) {
    std::array<uint8_t, 16> token{};
    for (size_t i = 0; i < token.size(); ++i) {
        token[i] = static_cast<uint8_t>((seed + i * 7u) & 0xFFu);
    }
    return token;
}

RoomSettingsV3 make_room_settings() {
    RoomSettingsV3 s;
    s.settings_revision = 12;
    s.mode = GameModeV3::ModeB;
    s.fair_pvp = true;
    s.starting_coins = 5000;
    s.fam_starting_coins = -250;
    s.player_level = 4;
    s.alcohol_max = 120;
    s.base_hand_limit = 3;
    s.initial_hand_count = 2;
    s.unlocked_drink_ids = {10, 20, 30};
    s.unlocked_card_ids = {101, 102};
    s.card_ranks = {1, 3, 5, 7};
    s.profile_hash = 0xABCDEF01u;
    return s;
}

PresenceSampleV3 make_sample(uint8_t seat, float base) {
    PresenceSampleV3 s;
    s.seat = seat;
    s.x = base;
    s.y = base + 1.25f;
    s.z = base - 2.5f;
    s.yaw = base * 0.5f;
    s.anim_state = 7;
    s.timestamp_ms = 0x1122334455667788ull;
    return s;
}

DecisionOptionV3 make_option(uint32_t id, const std::string& label) {
    DecisionOptionV3 o;
    o.option_id = id;
    o.param0 = -7;
    o.param1 = 99;
    o.label = label;
    return o;
}

DuelEventEntryV3 make_event(uint32_t id) {
    DuelEventEntryV3 e;
    e.event_id = id;
    e.kind = 3;
    e.actor_seat = 0;
    e.target_seat = 1;
    e.arg0 = -1;
    e.arg1 = 12;
    e.arg2 = 34;
    return e;
}

template <typename T>
void expect_roundtrip(const T& msg) {
    const std::vector<uint8_t> bytes = encode_payload(msg);
    PGMP_ASSERT(!bytes.empty());
    PGMP_ASSERT(bytes.size() <= kMaxPayloadBytes);

    T decoded{};
    PGMP_ASSERT(decode_payload(bytes.data(), bytes.size(), decoded));
    PGMP_ASSERT_EQ(encode_payload(decoded), bytes);

    T with_extra{};
    std::vector<uint8_t> extended = bytes;
    extended.push_back(0u);
    PGMP_ASSERT(!decode_payload(extended.data(), extended.size(), with_extra));

    T truncated{};
    PGMP_ASSERT(!decode_payload(bytes.data(), bytes.size() - 1u, truncated));
}

template <typename T>
void expect_message_roundtrip(MsgTypeV3 type, uint32_t seq, const T& msg) {
    expect_roundtrip(msg);

    std::vector<uint8_t> frame_bytes;
    PGMP_ASSERT(encode_message(type, seq, msg, frame_bytes));
    StreamDecoderV3 decoder;
    decoder.feed(frame_bytes.data(), frame_bytes.size());
    DecodedFrameV3 frame;
    PGMP_ASSERT(decoder.next(frame));
    PGMP_ASSERT_EQ(frame.msg_type, static_cast<uint16_t>(type));
    PGMP_ASSERT_EQ(frame.seq, seq);
    PGMP_ASSERT_EQ(frame.payload, encode_payload(msg));

    T decoded{};
    PGMP_ASSERT(decode_message(frame, type, decoded));
    PGMP_ASSERT_EQ(encode_payload(decoded), encode_payload(msg));

    const MsgTypeV3 wrong =
        type == MsgTypeV3::Disconnect ? MsgTypeV3::Ping : MsgTypeV3::Disconnect;
    PGMP_ASSERT(!decode_message(frame, wrong, decoded));
}

void test_constants_and_crc32() {
    PGMP_ASSERT_EQ(kMagic, 0x504D4750u);
    PGMP_ASSERT_EQ(kProtocolVersion, 3u);
    PGMP_ASSERT_EQ(kGameBuildSig, 0x58902052u);
    PGMP_ASSERT_EQ(kMaxPayloadBytes, 65536u);
    PGMP_ASSERT_EQ(kMaxStringBytes, 256u);
    PGMP_ASSERT_EQ(kMaxVectorItems, 256u);
    PGMP_ASSERT_EQ(kMaxSnapshotChunkBytes, 16384u);
    PGMP_ASSERT_EQ(kMaxSnapshotTotalBytes, 512u * 1024u);

    static const char kKnown[] = "123456789";
    PGMP_ASSERT_EQ(crc32(kKnown, 9), 0xCBF43926u);

    std::vector<uint8_t> data(2048);
    for (size_t i = 0; i < data.size(); ++i) {
        data[i] = static_cast<uint8_t>((i * 37u + 11u) & 0xFFu);
    }
    const uint32_t expected = crc32(data.data(), data.size());
    constexpr int kThreads = 4;
    std::atomic<int> failures{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&]() {
            for (int i = 0; i < 200; ++i) {
                if (crc32(kKnown, 9) != 0xCBF43926u) failures.fetch_add(1);
                if (crc32(data.data(), data.size()) != expected) failures.fetch_add(1);
            }
        });
    }
    for (std::thread& th : threads) th.join();
    PGMP_ASSERT_EQ(failures.load(), 0);
}

void test_writer_reader_bounds() {
    Writer w;
    PGMP_ASSERT(w.write_u8(0xABu));
    PGMP_ASSERT(w.write_u16(0x1234u));
    PGMP_ASSERT(w.write_u32(0xDEADBEEFu));
    PGMP_ASSERT(w.write_u64(0x0102030405060708ull));
    PGMP_ASSERT(w.write_i32(-42));
    PGMP_ASSERT(w.write_i64(-1234567890123ll));
    PGMP_ASSERT(w.write_f32(1.5f));
    PGMP_ASSERT(w.write_bool(true));
    PGMP_ASSERT(w.ok());
    const std::vector<uint8_t> bytes = w.bytes();
    PGMP_ASSERT_EQ(bytes[0], 0xABu);
    PGMP_ASSERT_EQ(bytes[1], 0x34u);
    PGMP_ASSERT_EQ(bytes[2], 0x12u);
    PGMP_ASSERT_EQ(bytes[3], 0xEFu);
    PGMP_ASSERT_EQ(bytes[4], 0xBEu);
    PGMP_ASSERT_EQ(bytes[5], 0xADu);
    PGMP_ASSERT_EQ(bytes[6], 0xDEu);
    PGMP_ASSERT_EQ(bytes[7], 0x08u);
    PGMP_ASSERT_EQ(bytes[8], 0x07u);

    Reader r(bytes);
    uint8_t u8 = 0;
    uint16_t u16 = 0;
    uint32_t u32 = 0;
    uint64_t u64 = 0;
    int32_t i32 = 0;
    int64_t i64 = 0;
    float f32 = 0.0f;
    bool b = false;
    PGMP_ASSERT(r.read_u8(u8) && u8 == 0xABu);
    PGMP_ASSERT(r.read_u16(u16) && u16 == 0x1234u);
    PGMP_ASSERT(r.read_u32(u32) && u32 == 0xDEADBEEFu);
    PGMP_ASSERT(r.read_u64(u64) && u64 == 0x0102030405060708ull);
    PGMP_ASSERT(r.read_i32(i32) && i32 == -42);
    PGMP_ASSERT(r.read_i64(i64) && i64 == -1234567890123ll);
    PGMP_ASSERT(r.read_f32(f32) && f32 == 1.5f);
    PGMP_ASSERT(r.read_bool(b) && b);
    PGMP_ASSERT_EQ(r.remaining(), 0u);

    uint8_t extra = 0;
    PGMP_ASSERT(!r.read_u8(extra));
    PGMP_ASSERT_EQ(r.offset(), bytes.size());

    // Truncated read leaves offset untouched.
    Reader short_reader(bytes.data(), 2);
    uint32_t too_big = 0;
    PGMP_ASSERT(!short_reader.read_u32(too_big));
    PGMP_ASSERT_EQ(short_reader.offset(), 0u);

    // Bounded bool / string / vector.
    const uint8_t bad_bool[1] = {2};
    Reader bool_reader(bad_bool, 1);
    bool bool_value = false;
    PGMP_ASSERT(!bool_reader.read_bool(bool_value));

    Writer tiny(4);
    PGMP_ASSERT(tiny.write_u32(1u));
    PGMP_ASSERT(!tiny.write_u8(2u));
    PGMP_ASSERT(!tiny.ok());

    Writer str_writer;
    std::string ok_string(kMaxStringBytes, 'a');
    PGMP_ASSERT(str_writer.write_string(ok_string));
    str_writer.take();
    Writer str_over;
    std::string long_string(kMaxStringBytes + 1u, 'a');
    PGMP_ASSERT(!str_over.write_string(long_string));
    PGMP_ASSERT(!str_over.ok());

    Writer vec_writer;
    PGMP_ASSERT(vec_writer.write_vector_size(kMaxVectorItems));
    PGMP_ASSERT(!vec_writer.write_vector_size(kMaxVectorItems + 1u));
    PGMP_ASSERT(!vec_writer.ok());

    // Raw oversized string length rejection.
    Writer raw_string;
    raw_string.write_u32(kMaxStringBytes + 1u);
    std::string dummy(kMaxStringBytes + 1u, 'x');
    raw_string.write_bytes(dummy.data(), dummy.size());
    Reader raw_string_reader(raw_string.bytes());
    std::string decoded_string;
    PGMP_ASSERT(!raw_string_reader.read_string(decoded_string));

    // String length exceeding remaining bytes.
    Writer short_string;
    short_string.write_u32(10u);
    short_string.write_bytes("abc", 3);
    Reader short_string_reader(short_string.bytes());
    PGMP_ASSERT(!short_string_reader.read_string(decoded_string));

    // Oversized vector count rejection.
    Writer raw_vec;
    raw_vec.write_u32(kMaxVectorItems + 1u);
    Reader raw_vec_reader(raw_vec.bytes());
    uint32_t count = 0;
    PGMP_ASSERT(!raw_vec_reader.read_vector_size(count));

    // Writer payload cap.
    Writer payload_cap(kMaxPayloadBytes);
    std::vector<uint8_t> big(kMaxPayloadBytes, 0x42u);
    PGMP_ASSERT(payload_cap.write_bytes(big.data(), big.size()));
    PGMP_ASSERT(!payload_cap.write_u8(1u));
    PGMP_ASSERT(!payload_cap.ok());

    // Null destination with non-zero length.
    Reader null_reader(bytes.data(), bytes.size());
    PGMP_ASSERT(!null_reader.read_bytes(nullptr, 4));
}

void test_envelope_and_frame_layout() {
    const Envelope env = make_env();
    Writer ew;
    write_envelope(ew, env);
    PGMP_ASSERT_EQ(ew.size(), kEnvelopeBytes);
    Reader er(ew.bytes());
    Envelope decoded;
    PGMP_ASSERT(read_envelope(er, decoded));
    PGMP_ASSERT_EQ(decoded.match_id, env.match_id);
    PGMP_ASSERT_EQ(decoded.epoch, env.epoch);
    PGMP_ASSERT_EQ(decoded.revision, env.revision);
    PGMP_ASSERT_EQ(decoded.request_id, env.request_id);
    PGMP_ASSERT_EQ(decoded.flags, env.flags);
    PGMP_ASSERT_EQ(er.remaining(), 0u);

    const std::vector<uint8_t> payload = {0x11, 0x22, 0x33};
    std::vector<uint8_t> frame;
    PGMP_ASSERT(encode_frame(0x0103u, 7u, payload.data(),
                             static_cast<uint32_t>(payload.size()), frame));
    PGMP_ASSERT_EQ(frame.size(), kFrameHeaderBytes + payload.size() + kFrameTrailerBytes);
    PGMP_ASSERT_EQ(frame[0], 0x50u);
    PGMP_ASSERT_EQ(frame[1], 0x47u);
    PGMP_ASSERT_EQ(frame[2], 0x4Du);
    PGMP_ASSERT_EQ(frame[3], 0x50u);
    PGMP_ASSERT_EQ(frame[4], 0x03u);
    PGMP_ASSERT_EQ(frame[5], 0x00u);
    PGMP_ASSERT_EQ(frame[6], 0x03u);
    PGMP_ASSERT_EQ(frame[7], 0x01u);
    PGMP_ASSERT_EQ(frame[8], 7u);
    PGMP_ASSERT_EQ(frame[12], 3u);
    PGMP_ASSERT_EQ(frame[16], 0x11u);
    PGMP_ASSERT_EQ(frame[17], 0x22u);
    PGMP_ASSERT_EQ(frame[18], 0x33u);
    const uint32_t wire_crc =
        static_cast<uint32_t>(frame[19]) |
        (static_cast<uint32_t>(frame[20]) << 8) |
        (static_cast<uint32_t>(frame[21]) << 16) |
        (static_cast<uint32_t>(frame[22]) << 24);
    PGMP_ASSERT_EQ(wire_crc, crc32(frame.data(), kFrameHeaderBytes + payload.size()));

    StreamDecoderV3 decoder;
    decoder.feed(frame.data(), frame.size());
    DecodedFrameV3 decoded_frame;
    PGMP_ASSERT(decoder.next(decoded_frame));
    PGMP_ASSERT_EQ(decoded_frame.msg_type, 0x0103u);
    PGMP_ASSERT_EQ(decoded_frame.seq, 7u);
    PGMP_ASSERT_EQ(decoded_frame.payload, payload);
    PGMP_ASSERT_EQ(decoder.last_error(), DecodeError::None);
    PGMP_ASSERT(!decoder.next(decoded_frame));
    PGMP_ASSERT_EQ(decoder.last_error(), DecodeError::NeedMoreData);

    // Frame encode rejects oversized payloads and null payload with length.
    std::vector<uint8_t> too_large(kMaxPayloadBytes + 1u, 0u);
    std::vector<uint8_t> rejected;
    PGMP_ASSERT(!encode_frame(0x0103u, 1u, too_large.data(),
                              static_cast<uint32_t>(too_large.size()), rejected));
    PGMP_ASSERT(!encode_frame(0x0103u, 1u, nullptr, 1u, rejected));

    // Maximum payload boundary decodes.
    std::vector<uint8_t> max_payload(kMaxPayloadBytes, 0x7Eu);
    std::vector<uint8_t> max_frame;
    PGMP_ASSERT(encode_frame(0x0103u, 99u, max_payload.data(),
                             static_cast<uint32_t>(max_payload.size()), max_frame));
    StreamDecoderV3 max_decoder;
    max_decoder.feed(max_frame.data(), max_frame.size());
    DecodedFrameV3 max_decoded;
    PGMP_ASSERT(max_decoder.next(max_decoded));
    PGMP_ASSERT_EQ(max_decoded.payload.size(), static_cast<size_t>(kMaxPayloadBytes));
    PGMP_ASSERT_EQ(max_decoder.buffered_bytes(), 0u);
}

void test_all_message_roundtrips() {
    HelloV3 hello;
    hello.min_ver = 1;
    hello.max_ver = 4;
    hello.role = RoleV3::Client;
    hello.game_build = kGameBuildSig;
    hello.capabilities = kCapRequiredAll;
    hello.player_name = "Drinker";
    hello.client_nonce = 0x1122334455667788ull;
    hello.resume_token = make_token(3);
    expect_message_roundtrip(MsgTypeV3::Hello, 1, hello);

    HelloAckV3 ack;
    ack.accepted = true;
    ack.reject_reason = RejectReasonV3::None;
    ack.assigned_slot = 1;
    ack.negotiated_caps = kCapRequiredAll & ~kCapPaidFamRule;
    ack.session_id = 0xDEADBEEFu;
    ack.host_epoch = 9;
    ack.peer_name = "Hostess";
    ack.resume_token = make_token(9);
    expect_message_roundtrip(MsgTypeV3::HelloAck, 2, ack);

    PingPongV3 ping;
    ping.timestamp_ms = 1234567890123ull;
    expect_message_roundtrip(MsgTypeV3::Ping, 3, ping);
    expect_message_roundtrip(MsgTypeV3::Pong, 4, ping);

    DisconnectV3 disconnect;
    disconnect.reason = 5;
    expect_message_roundtrip(MsgTypeV3::Disconnect, 5, disconnect);

    const RoomSettingsV3 settings = make_room_settings();
    expect_message_roundtrip(MsgTypeV3::RoomSettings, 6, settings);

    RoomSettingsAckV3 settings_ack;
    settings_ack.settings_revision = 12;
    settings_ack.profile_hash = 0xABCDEF01u;
    settings_ack.accepted = true;
    expect_message_roundtrip(MsgTypeV3::RoomSettingsAck, 7, settings_ack);

    LobbyEnterV3 lobby_enter;
    lobby_enter.map_path = "/Game/Maps/Lobby";
    lobby_enter.guest_variant = 2;
    lobby_enter.host_x = 10.5f;
    lobby_enter.host_y = -3.25f;
    lobby_enter.host_z = 99.0f;
    lobby_enter.host_yaw = 180.0f;
    lobby_enter.settings = settings;
    expect_message_roundtrip(MsgTypeV3::LobbyEnter, 8, lobby_enter);

    LobbyReadyV3 lobby_ready;
    lobby_ready.map_path = "/Game/Maps/Duel";
    lobby_ready.travel_generation = 4;
    expect_message_roundtrip(MsgTypeV3::LobbyReady, 9, lobby_ready);

    PresenceSampleV3 sample = make_sample(1, 5.0f);
    expect_roundtrip(sample);
    PresenceBatchV3 batch;
    batch.samples = {make_sample(0, 1.0f), make_sample(1, 2.0f)};
    expect_message_roundtrip(MsgTypeV3::PresenceBatch, 10, batch);

    AvatarStateV3 avatar;
    avatar.seat = 0;
    avatar.flipbook_id = 42;
    avatar.tint_rgba = 0xFFAABBCCu;
    avatar.display_name = "Pukey";
    expect_message_roundtrip(MsgTypeV3::AvatarState, 11, avatar);

    InviteOfferV3 invite_offer;
    invite_offer.invite_id = 77;
    invite_offer.settings_revision = 12;
    invite_offer.profile_hash = 0xABCDEF01u;
    invite_offer.timeout_ms = 15000;
    expect_message_roundtrip(MsgTypeV3::InviteOffer, 12, invite_offer);

    InviteResponseV3 invite_response;
    invite_response.invite_id = 77;
    invite_response.accepted = false;
    invite_response.reject_reason = InviteRejectReasonV3::Declined;
    expect_message_roundtrip(MsgTypeV3::InviteResponse, 13, invite_response);

    InviteCancelV3 invite_cancel;
    invite_cancel.invite_id = 77;
    invite_cancel.reason = 3;
    expect_message_roundtrip(MsgTypeV3::InviteCancel, 14, invite_cancel);

    StageReadyV3 stage_ready;
    stage_ready.match_id = 0x1001u;
    stage_ready.seat = 1;
    stage_ready.stage_ok = true;
    expect_message_roundtrip(MsgTypeV3::StageReady, 15, stage_ready);

    MatchPrepareV3 prepare;
    prepare.match_id = 0x1001u;
    prepare.mode = GameModeV3::ModeB;
    prepare.assigned_seat = 1;
    prepare.duel_map_path = "/Game/Maps/Duel_Arena";
    prepare.profile_hash = 0xABCDEF01u;
    prepare.session_seed_hint = 0x55667788u;
    expect_message_roundtrip(MsgTypeV3::MatchPrepare, 16, prepare);

    DecisionOptionV3 option = make_option(101, "Take the shot");
    expect_roundtrip(option);

    DecisionRequestV3 decision_request;
    decision_request.env = make_env();
    decision_request.decision_id = 555;
    decision_request.seat = 1;
    decision_request.kind = 6;
    decision_request.context_hash = 0x99887766u;
    decision_request.options = {make_option(101, "Take the shot"),
                                make_option(102, "Pass the glass")};
    expect_message_roundtrip(MsgTypeV3::DecisionRequest, 17, decision_request);

    DecisionResponseV3 decision_response;
    decision_response.env = make_env();
    decision_response.decision_id = 555;
    decision_response.selected_option_id = 102;
    decision_response.idempotency_key = 0xCAFEBABEu;
    decision_response.param0 = -9;
    decision_response.param1 = 2;
    decision_response.param2 = 1;
    expect_message_roundtrip(MsgTypeV3::DecisionResponse, 18, decision_response);
    {
        const std::vector<uint8_t> response_bytes = encode_payload(decision_response);
        DecisionResponseV3 decoded_response;
        PGMP_ASSERT(decode_payload(response_bytes.data(), response_bytes.size(),
                                    decoded_response));
        PGMP_ASSERT_EQ(decoded_response.param0, -9);
        PGMP_ASSERT_EQ(decoded_response.param1, 2);
        PGMP_ASSERT_EQ(decoded_response.param2, 1);
        DecisionResponseV3 defaults;
        PGMP_ASSERT_EQ(defaults.param0, 0);
        PGMP_ASSERT_EQ(defaults.param1, -1);
        PGMP_ASSERT_EQ(defaults.param2, 0);
    }

    DuelEventEntryV3 event = make_event(1001);
    expect_roundtrip(event);
    DuelEventsV3 duel_events;
    duel_events.env = make_env();
    duel_events.events = {make_event(1001), make_event(1002)};
    expect_message_roundtrip(MsgTypeV3::DuelEvents, 19, duel_events);

    DuelDeltaV3 duel_delta;
    duel_delta.env = make_env();
    duel_delta.base_revision = 42;
    duel_delta.new_hash = 0x12345678u;
    duel_delta.payload_bytes = {1, 2, 3, 4, 5, 6, 7, 8};
    expect_message_roundtrip(MsgTypeV3::DuelDelta, 20, duel_delta);

    SnapshotBeginV3 snap_begin;
    snap_begin.env = make_env();
    snap_begin.snapshot_id = 88;
    snap_begin.total_bytes = 1234;
    snap_begin.chunk_count = 3;
    snap_begin.state_hash = 0xABCD1234u;
    expect_message_roundtrip(MsgTypeV3::SnapshotBegin, 21, snap_begin);

    SnapshotChunkV3 snap_chunk;
    snap_chunk.env = make_env();
    snap_chunk.snapshot_id = 88;
    snap_chunk.chunk_index = 1;
    snap_chunk.data.resize(300);
    for (size_t i = 0; i < snap_chunk.data.size(); ++i) {
        snap_chunk.data[i] = static_cast<uint8_t>((i * 13u) & 0xFFu);
    }
    expect_message_roundtrip(MsgTypeV3::SnapshotChunk, 22, snap_chunk);

    SnapshotEndV3 snap_end;
    snap_end.env = make_env();
    snap_end.snapshot_id = 88;
    snap_end.state_hash = 0xABCD1234u;
    expect_message_roundtrip(MsgTypeV3::SnapshotEnd, 23, snap_end);

    StateAckV3 state_ack;
    state_ack.env = make_env();
    state_ack.acked_revision = 42;
    state_ack.acked_event_id = 1002;
    state_ack.acked_decision_id = 555;
    state_ack.state_hash = 0x12345678u;
    expect_message_roundtrip(MsgTypeV3::StateAck, 24, state_ack);

    ResyncRequestV3 resync;
    resync.env = make_env();
    resync.last_good_revision = 40;
    resync.reason = 2;
    expect_message_roundtrip(MsgTypeV3::ResyncRequest, 25, resync);

    PauseV3 pause;
    pause.env = make_env();
    pause.reason = 1;
    pause.pending_decision_id = 555;
    expect_message_roundtrip(MsgTypeV3::Pause, 26, pause);

    ResumeV3 resume;
    resume.env = make_env();
    resume.resumed_revision = 43;
    resume.pending_decision_id = 555;
    expect_message_roundtrip(MsgTypeV3::Resume, 27, resume);

    MatchAbortV3 abort;
    abort.env = make_env();
    abort.reason = 9;
    expect_message_roundtrip(MsgTypeV3::MatchAbort, 28, abort);

    MatchResultV3 result;
    result.env = make_env();
    result.winner_seat = WinnerSeatV3::Client;
    result.host_alcohol = 130;
    result.client_alcohol = 80;
    result.host_busted = true;
    result.client_busted = false;
    result.overkill = true;
    expect_message_roundtrip(MsgTypeV3::MatchResult, 29, result);

    ReturnToLobbyV3 return_lobby;
    return_lobby.env = make_env();
    return_lobby.lobby_map_path = "/Game/Maps/DuelArena";
    expect_message_roundtrip(MsgTypeV3::ReturnToLobby, 30, return_lobby);

    CastPaidFamRuleV3 cast_paid_fam_rule;
    cast_paid_fam_rule.env = make_env();
    cast_paid_fam_rule.rule_id = 14;
    cast_paid_fam_rule.idempotency_key = 0xFEDCBA9876543210ull;
    expect_message_roundtrip(MsgTypeV3::CastPaidFamRule, 31, cast_paid_fam_rule);

    CastPaidFamRuleV3 zero_rule;
    zero_rule.env = make_env();
    zero_rule.rule_id = 0;
    zero_rule.idempotency_key = 77;
    PGMP_ASSERT(encode_payload(zero_rule).empty());
    Writer zero_rule_wire;
    write_envelope(zero_rule_wire, make_env());
    zero_rule_wire.write_u32(0u);
    zero_rule_wire.write_u64(77u);
    CastPaidFamRuleV3 zero_rule_out;
    PGMP_ASSERT(!decode_payload(zero_rule_wire.bytes(), zero_rule_out));

    // Message type table validity.
    const uint16_t valid_types[] = {
        0x0101, 0x0102, 0x0103, 0x0104, 0x0105, 0x0110, 0x0111, 0x0112, 0x0113,
        0x0114, 0x0115, 0x0116, 0x0117, 0x0118, 0x0119, 0x0120, 0x0121, 0x0122,
        0x0123, 0x0124, 0x0125, 0x0126, 0x0127, 0x0128, 0x0129, 0x012A, 0x012B,
        0x012C, 0x012D, 0x012E, 0x012F,
    };
    for (uint16_t value : valid_types) PGMP_ASSERT(is_valid_msg_type(value));
    const uint16_t invalid_types[] = {0x0000, 0x0100, 0x0106, 0x011A, 0x0130, 0xFFFF};
    for (uint16_t value : invalid_types) PGMP_ASSERT(!is_valid_msg_type(value));
}

void test_fragmented_byte_feed() {
    std::vector<uint8_t> stream;
    std::vector<uint8_t> frame;

    HelloV3 hello;
    hello.player_name = "FragmentClient";
    hello.capabilities = kCapRequiredAll;
    hello.client_nonce = 42;
    PGMP_ASSERT(encode_message(MsgTypeV3::Hello, 1, hello, frame));
    stream.insert(stream.end(), frame.begin(), frame.end());

    PresenceBatchV3 batch;
    batch.samples = {make_sample(0, 1.0f), make_sample(1, 2.0f)};
    PGMP_ASSERT(encode_message(MsgTypeV3::PresenceBatch, 2, batch, frame));
    stream.insert(stream.end(), frame.begin(), frame.end());

    SnapshotChunkV3 chunk;
    chunk.env = make_env();
    chunk.snapshot_id = 5;
    chunk.chunk_index = 0;
    chunk.data.resize(4096);
    for (size_t i = 0; i < chunk.data.size(); ++i) {
        chunk.data[i] = static_cast<uint8_t>((i * 17u) & 0xFFu);
    }
    PGMP_ASSERT(encode_message(MsgTypeV3::SnapshotChunk, 3, chunk, frame));
    stream.insert(stream.end(), frame.begin(), frame.end());

    PingPongV3 ping;
    ping.timestamp_ms = 9876543210ull;
    PGMP_ASSERT(encode_message(MsgTypeV3::Ping, 4, ping, frame));
    stream.insert(stream.end(), frame.begin(), frame.end());

    StreamDecoderV3 decoder;
    DecodedFrameV3 decoded;
    std::vector<DecodedFrameV3> frames;
    for (size_t i = 0; i < stream.size(); ++i) {
        decoder.feed(&stream[i], 1);
        while (decoder.next(decoded)) frames.push_back(decoded);
    }
    PGMP_ASSERT_EQ(frames.size(), 4u);
    PGMP_ASSERT_EQ(frames[0].msg_type, static_cast<uint16_t>(MsgTypeV3::Hello));
    PGMP_ASSERT_EQ(frames[1].msg_type, static_cast<uint16_t>(MsgTypeV3::PresenceBatch));
    PGMP_ASSERT_EQ(frames[2].msg_type, static_cast<uint16_t>(MsgTypeV3::SnapshotChunk));
    PGMP_ASSERT_EQ(frames[3].msg_type, static_cast<uint16_t>(MsgTypeV3::Ping));
    for (size_t i = 0; i < frames.size(); ++i) {
        PGMP_ASSERT_EQ(frames[i].seq, static_cast<uint32_t>(i + 1u));
    }
    SnapshotChunkV3 decoded_chunk;
    PGMP_ASSERT(decode_message(frames[2], MsgTypeV3::SnapshotChunk, decoded_chunk));
    PGMP_ASSERT_EQ(decoded_chunk.data, chunk.data);
    PGMP_ASSERT_EQ(decoder.buffered_bytes(), 0u);
}

void test_garbage_prefix_resync() {
    // Partial magic prefix followed by a valid frame.
    std::vector<uint8_t> prefix = {0xAA, 0x50, 0x47};
    PingPongV3 ping;
    ping.timestamp_ms = 777;
    std::vector<uint8_t> frame;
    PGMP_ASSERT(encode_message(MsgTypeV3::Ping, 11, ping, frame));
    prefix.insert(prefix.end(), frame.begin(), frame.end());

    StreamDecoderV3 decoder;
    decoder.feed(prefix.data(), prefix.size());
    DecodedFrameV3 decoded;
    PGMP_ASSERT(decoder.next(decoded));
    PGMP_ASSERT_EQ(decoded.seq, 11u);
    PGMP_ASSERT_EQ(decoded.msg_type, static_cast<uint16_t>(MsgTypeV3::Ping));
    PingPongV3 got;
    PGMP_ASSERT(decode_message(decoded, MsgTypeV3::Ping, got));
    PGMP_ASSERT_EQ(got.timestamp_ms, 777ull);

    // Large garbage stays bounded and resynchronizes once a frame arrives.
    StreamDecoderV3 bounded;
    std::vector<uint8_t> garbage(1024u * 1024u, 0x5Au);
    size_t offset = 0;
    while (offset < garbage.size()) {
        const size_t chunk = std::min<size_t>(4096u, garbage.size() - offset);
        bounded.feed(garbage.data() + offset, chunk);
        offset += chunk;
        PGMP_ASSERT(!bounded.next(decoded));
        PGMP_ASSERT_EQ(bounded.last_error(), DecodeError::NeedMoreData);
        PGMP_ASSERT(bounded.buffered_bytes() <= 3u);
    }

    bounded.feed(frame.data(), frame.size());
    PGMP_ASSERT(bounded.next(decoded));
    PGMP_ASSERT_EQ(decoded.seq, 11u);
}

void test_crc_and_oversized_rejection() {
    PingPongV3 ping;
    ping.timestamp_ms = 111;
    std::vector<uint8_t> good1;
    std::vector<uint8_t> good2;
    PGMP_ASSERT(encode_message(MsgTypeV3::Ping, 10, ping, good1));
    ping.timestamp_ms = 222;
    PGMP_ASSERT(encode_message(MsgTypeV3::Pong, 11, ping, good2));

    std::vector<uint8_t> corrupt = good1;
    corrupt[kFrameHeaderBytes + 1u] ^= 0xFFu;
    corrupt.insert(corrupt.end(), good2.begin(), good2.end());

    StreamDecoderV3 decoder;
    decoder.feed(corrupt.data(), corrupt.size());
    DecodedFrameV3 decoded;
    PGMP_ASSERT(!decoder.next(decoded));
    PGMP_ASSERT_EQ(decoder.last_error(), DecodeError::CrcMismatch);
    PGMP_ASSERT(decoder.next(decoded));
    PGMP_ASSERT_EQ(decoded.msg_type, static_cast<uint16_t>(MsgTypeV3::Pong));
    PGMP_ASSERT_EQ(decoded.seq, 11u);

    // Oversized payload_len header followed by a valid frame resyncs.
    Writer header;
    header.write_u32(kMagic);
    header.write_u16(kProtocolVersion);
    header.write_u16(static_cast<uint16_t>(MsgTypeV3::Ping));
    header.write_u32(1u);
    header.write_u32(kMaxPayloadBytes + 1u);
    std::vector<uint8_t> oversized = header.bytes();
    std::vector<uint8_t> good3;
    PGMP_ASSERT(encode_message(MsgTypeV3::Ping, 12, ping, good3));
    oversized.insert(oversized.end(), good3.begin(), good3.end());

    StreamDecoderV3 decoder2;
    decoder2.feed(oversized.data(), oversized.size());
    PGMP_ASSERT(!decoder2.next(decoded));
    PGMP_ASSERT_EQ(decoder2.last_error(), DecodeError::PayloadTooLarge);
    PGMP_ASSERT(decoder2.next(decoded));
    PGMP_ASSERT_EQ(decoded.seq, 12u);
}

std::vector<uint8_t> make_v2_frame(uint16_t version, uint16_t msg_type,
                                   uint32_t seq, const std::vector<uint8_t>& payload) {
    Writer w;
    w.write_u32(0x504D4750u);
    w.write_u16(version);
    w.write_u16(msg_type);
    w.write_u32(seq);
    w.write_u32(static_cast<uint32_t>(payload.size()));
    w.write_bytes(payload.data(), payload.size());
    const uint32_t checksum = crc32(w.bytes().data(), w.size());
    w.write_u32(checksum);
    return w.take();
}

void test_explicit_v2_rejection() {
    const uint16_t versions[] = {1, 2, 4, 99};
    for (uint16_t version : versions) {
        const std::vector<uint8_t> v2 =
            make_v2_frame(version, 0x0003u, 77u, {1, 2, 3, 4, 5, 6, 7, 8});
        StreamDecoderV3 decoder;
        decoder.feed(v2.data(), v2.size());
        DecodedFrameV3 frame;
        PGMP_ASSERT(!decoder.next(frame));
        PGMP_ASSERT_EQ(decoder.last_error(), DecodeError::VersionMismatch);
        // Sticky fail-closed state.
        PGMP_ASSERT(!decoder.next(frame));
        PGMP_ASSERT_EQ(decoder.last_error(), DecodeError::VersionMismatch);
        decoder.clear();
        PGMP_ASSERT_EQ(decoder.last_error(), DecodeError::None);
    }

    // A v2 frame followed by a valid v3 frame must not silently resync.
    const std::vector<uint8_t> v2 = make_v2_frame(2, 0x0003u, 77u, {9, 9, 9, 9});
    PingPongV3 ping;
    ping.timestamp_ms = 424242;
    std::vector<uint8_t> v3_frame;
    PGMP_ASSERT(encode_message(MsgTypeV3::Ping, 5, ping, v3_frame));

    std::vector<uint8_t> stream = v2;
    stream.insert(stream.end(), v3_frame.begin(), v3_frame.end());

    StreamDecoderV3 decoder;
    decoder.feed(stream.data(), stream.size());
    DecodedFrameV3 decoded;
    PGMP_ASSERT(!decoder.next(decoded));
    PGMP_ASSERT_EQ(decoder.last_error(), DecodeError::VersionMismatch);
    PGMP_ASSERT(!decoder.next(decoded));
    PGMP_ASSERT_EQ(decoder.last_error(), DecodeError::VersionMismatch);

    decoder.clear();
    decoder.feed(v3_frame.data(), v3_frame.size());
    PGMP_ASSERT(decoder.next(decoded));
    PGMP_ASSERT_EQ(decoded.seq, 5u);
}

void test_truncated_payloads() {
    HelloV3 hello;
    hello.player_name = "Trunc";
    hello.capabilities = kCapRequiredAll;
    hello.resume_token = make_token(1);
    const std::vector<uint8_t> hello_bytes = encode_payload(hello);
    for (size_t cut = 0; cut < hello_bytes.size(); ++cut) {
        HelloV3 out{};
        PGMP_ASSERT(!decode_payload(hello_bytes.data(), cut, out));
    }

    RoomSettingsV3 settings = make_room_settings();
    const std::vector<uint8_t> settings_bytes = encode_payload(settings);
    for (size_t cut = 0; cut < settings_bytes.size(); ++cut) {
        RoomSettingsV3 out{};
        PGMP_ASSERT(!decode_payload(settings_bytes.data(), cut, out));
    }

    PresenceBatchV3 batch;
    batch.samples = {make_sample(0, 1.0f), make_sample(1, 2.0f)};
    const std::vector<uint8_t> batch_bytes = encode_payload(batch);
    for (size_t cut = 0; cut < batch_bytes.size(); ++cut) {
        PresenceBatchV3 out{};
        PGMP_ASSERT(!decode_payload(batch_bytes.data(), cut, out));
    }

    DecisionRequestV3 request;
    request.env = make_env();
    request.decision_id = 7;
    request.options = {make_option(1, "a"), make_option(2, "b")};
    const std::vector<uint8_t> request_bytes = encode_payload(request);
    for (size_t cut = 0; cut < request_bytes.size(); ++cut) {
        DecisionRequestV3 out{};
        PGMP_ASSERT(!decode_payload(request_bytes.data(), cut, out));
    }

    DecisionResponseV3 response;
    response.env = make_env();
    response.decision_id = 7;
    response.selected_option_id = 1;
    response.param1 = 2;
    response.param2 = 1;
    const std::vector<uint8_t> response_bytes = encode_payload(response);
    for (size_t cut = 0; cut < response_bytes.size(); ++cut) {
        DecisionResponseV3 out{};
        PGMP_ASSERT(!decode_payload(response_bytes.data(), cut, out));
    }

    CastPaidFamRuleV3 cast_rule;
    cast_rule.env = make_env();
    cast_rule.rule_id = 3;
    cast_rule.idempotency_key = 42;
    const std::vector<uint8_t> cast_rule_bytes = encode_payload(cast_rule);
    for (size_t cut = 0; cut < cast_rule_bytes.size(); ++cut) {
        CastPaidFamRuleV3 out{};
        PGMP_ASSERT(!decode_payload(cast_rule_bytes.data(), cut, out));
    }

    SnapshotChunkV3 chunk;
    chunk.env = make_env();
    chunk.snapshot_id = 1;
    chunk.data.resize(64, 0x33u);
    const std::vector<uint8_t> chunk_bytes = encode_payload(chunk);
    for (size_t cut = 0; cut < chunk_bytes.size(); ++cut) {
        SnapshotChunkV3 out{};
        PGMP_ASSERT(!decode_payload(chunk_bytes.data(), cut, out));
    }

    MatchResultV3 result;
    result.env = make_env();
    result.winner_seat = WinnerSeatV3::Draw;
    const std::vector<uint8_t> result_bytes = encode_payload(result);
    for (size_t cut = 0; cut < result_bytes.size(); ++cut) {
        MatchResultV3 out{};
        PGMP_ASSERT(!decode_payload(result_bytes.data(), cut, out));
    }
}

void test_oversized_collections() {
    PresenceBatchV3 big_batch;
    big_batch.samples.resize(kMaxVectorItems + 1u, make_sample(0, 1.0f));
    PGMP_ASSERT(encode_payload(big_batch).empty());

    Writer batch_wire;
    batch_wire.write_u32(kMaxVectorItems + 1u);
    PresenceBatchV3 batch_out;
    PGMP_ASSERT(!decode_payload(batch_wire.bytes(), batch_out));

    DuelEventsV3 big_events;
    big_events.env = make_env();
    big_events.events.resize(kMaxVectorItems + 1u, make_event(1));
    PGMP_ASSERT(encode_payload(big_events).empty());

    Writer events_wire;
    write_envelope(events_wire, make_env());
    events_wire.write_u32(kMaxVectorItems + 1u);
    DuelEventsV3 events_out;
    PGMP_ASSERT(!decode_payload(events_wire.bytes(), events_out));

    DecisionRequestV3 big_request;
    big_request.env = make_env();
    big_request.options.resize(kMaxVectorItems + 1u, make_option(1, "x"));
    PGMP_ASSERT(encode_payload(big_request).empty());

    Writer request_wire;
    write_envelope(request_wire, make_env());
    request_wire.write_u32(1u);
    request_wire.write_u8(0u);
    request_wire.write_u32(1u);
    request_wire.write_u32(1u);
    request_wire.write_u32(kMaxVectorItems + 1u);
    DecisionRequestV3 request_out;
    PGMP_ASSERT(!decode_payload(request_wire.bytes(), request_out));

    RoomSettingsV3 big_settings = make_room_settings();
    big_settings.unlocked_drink_ids.resize(kMaxVectorItems + 1u, 1);
    PGMP_ASSERT(encode_payload(big_settings).empty());

    AvatarStateV3 long_name;
    long_name.display_name = std::string(kMaxStringBytes + 1u, 'n');
    PGMP_ASSERT(encode_payload(long_name).empty());

    Writer string_wire;
    string_wire.write_u8(0u);
    string_wire.write_u32(1u);
    string_wire.write_u32(1u);
    string_wire.write_u32(kMaxStringBytes + 1u);
    string_wire.write_bytes(long_name.display_name.data(), long_name.display_name.size());
    AvatarStateV3 name_out;
    PGMP_ASSERT(!decode_payload(string_wire.bytes(), name_out));

    SnapshotChunkV3 big_chunk;
    big_chunk.env = make_env();
    big_chunk.snapshot_id = 1;
    big_chunk.data.assign(kMaxSnapshotChunkBytes + 1u, 0x55u);
    PGMP_ASSERT(encode_payload(big_chunk).empty());

    SnapshotChunkV3 boundary_chunk = big_chunk;
    boundary_chunk.data.assign(kMaxSnapshotChunkBytes, 0x55u);
    expect_roundtrip(boundary_chunk);

    Writer chunk_wire;
    write_envelope(chunk_wire, make_env());
    chunk_wire.write_u32(1u);
    chunk_wire.write_u32(0u);
    chunk_wire.write_u32(kMaxSnapshotChunkBytes + 1u);
    chunk_wire.write_bytes(big_chunk.data.data(), big_chunk.data.size());
    SnapshotChunkV3 chunk_out;
    PGMP_ASSERT(!decode_payload(chunk_wire.bytes(), chunk_out));

    DuelDeltaV3 big_delta;
    big_delta.env = make_env();
    big_delta.payload_bytes.assign(kMaxPayloadBytes + 1u, 0u);
    PGMP_ASSERT(encode_payload(big_delta).empty());
}

void test_invalid_enum_rejection() {
    // Encode rejects invalid enum values.
    HelloV3 bad_hello;
    bad_hello.role = static_cast<RoleV3>(9);
    PGMP_ASSERT(encode_payload(bad_hello).empty());

    HelloAckV3 bad_ack;
    bad_ack.reject_reason = static_cast<RejectReasonV3>(99);
    PGMP_ASSERT(encode_payload(bad_ack).empty());

    InviteResponseV3 bad_invite;
    bad_invite.reject_reason = static_cast<InviteRejectReasonV3>(99);
    PGMP_ASSERT(encode_payload(bad_invite).empty());

    MatchResultV3 bad_result;
    bad_result.winner_seat = static_cast<WinnerSeatV3>(99);
    PGMP_ASSERT(encode_payload(bad_result).empty());

    // Decode rejects invalid enum values at known offsets.
    HelloV3 hello;
    hello.player_name = "EnumTest";
    std::vector<uint8_t> hello_bytes = encode_payload(hello);
    PGMP_ASSERT(hello_bytes.size() > 4u);
    hello_bytes[4] = 2;
    HelloV3 hello_out;
    PGMP_ASSERT(!decode_payload(hello_bytes.data(), hello_bytes.size(), hello_out));

    HelloAckV3 ack;
    ack.accepted = true;
    std::vector<uint8_t> ack_bytes = encode_payload(ack);
    PGMP_ASSERT(ack_bytes.size() > 1u);
    ack_bytes[1] = 7;
    HelloAckV3 ack_out;
    PGMP_ASSERT(!decode_payload(ack_bytes.data(), ack_bytes.size(), ack_out));

    std::vector<uint8_t> bad_bool = encode_payload(ack);
    bad_bool[0] = 2;
    PGMP_ASSERT(!decode_payload(bad_bool.data(), bad_bool.size(), ack_out));

    RoomSettingsV3 settings = make_room_settings();
    std::vector<uint8_t> settings_bytes = encode_payload(settings);
    PGMP_ASSERT(settings_bytes.size() > 4u);
    settings_bytes[4] = 2;
    RoomSettingsV3 settings_out;
    PGMP_ASSERT(!decode_payload(settings_bytes.data(), settings_bytes.size(), settings_out));

    InviteResponseV3 invite;
    invite.invite_id = 1;
    std::vector<uint8_t> invite_bytes = encode_payload(invite);
    PGMP_ASSERT(invite_bytes.size() > 5u);
    invite_bytes[5] = 5;
    InviteResponseV3 invite_out;
    PGMP_ASSERT(!decode_payload(invite_bytes.data(), invite_bytes.size(), invite_out));

    MatchPrepareV3 prepare;
    prepare.match_id = 1;
    std::vector<uint8_t> prepare_bytes = encode_payload(prepare);
    PGMP_ASSERT(prepare_bytes.size() > 4u);
    prepare_bytes[4] = 2;
    MatchPrepareV3 prepare_out;
    PGMP_ASSERT(!decode_payload(prepare_bytes.data(), prepare_bytes.size(), prepare_out));

    MatchResultV3 result;
    result.env = make_env();
    result.winner_seat = WinnerSeatV3::Host;
    std::vector<uint8_t> result_bytes = encode_payload(result);
    PGMP_ASSERT(result_bytes.size() > kEnvelopeBytes);
    result_bytes[kEnvelopeBytes] = 3;
    MatchResultV3 result_out;
    PGMP_ASSERT(!decode_payload(result_bytes.data(), result_bytes.size(), result_out));
}

} // namespace

void run_pgmpx_wire_tests() {
    test_constants_and_crc32();
    test_writer_reader_bounds();
    test_envelope_and_frame_layout();
    test_all_message_roundtrips();
    test_fragmented_byte_feed();
    test_garbage_prefix_resync();
    test_crc_and_oversized_rejection();
    test_explicit_v2_rejection();
    test_truncated_payloads();
    test_oversized_collections();
    test_invalid_enum_rejection();
}
