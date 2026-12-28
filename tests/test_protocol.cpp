#include "../src/protocol.hpp"
#include "../src/stream_decoder.hpp"
#include "../src/sync_state.hpp"
#include "../src/sync_transport.hpp"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

using namespace pgmp;

namespace {

template <typename T>
std::vector<uint8_t> encode_and_check_payload(const T& msg) {
    const std::vector<uint8_t> bytes = encode_payload(msg);
    assert(!bytes.empty());
    assert(bytes.size() <= MAX_PAYLOAD_LEN);

    T decoded{};
    assert(decode_payload(bytes.data(), bytes.size(), decoded));
    assert(encode_payload(decoded) == bytes);

    T with_extra{};
    std::vector<uint8_t> extended = bytes;
    extended.push_back(0u);
    assert(!decode_payload(extended.data(), extended.size(), with_extra));

    T truncated{};
    assert(!decode_payload(bytes.data(), bytes.size() - 1u, truncated));
    return bytes;
}

void test_constants_and_crc() {
    assert(PROTOCOL_MAGIC == 0x504D4750u);
    assert(PROTOCOL_VERSION == 2u);
    assert(MAX_PAYLOAD_LEN == 65536u);
    assert(DEFAULT_PORT == 27420u);
    assert(GAME_BUILD_SIGNATURE == 0x58902052u);
    assert(PE_TIMESTAMP_EXPECTED == 0x8ED99CFFu);

    static const char kKnown[] = "123456789";
    assert(compute_crc32(kKnown, 9) == 0xCBF43926u);
}

void test_crc32_concurrent() {
    const char* known = "123456789";
    const uint32_t expected_known = compute_crc32(known, 9);

    std::vector<uint8_t> data(4096);
    for (size_t i = 0; i < data.size(); ++i) {
        data[i] = static_cast<uint8_t>((i * 37u + 11u) & 0xFFu);
    }
    const uint32_t expected = compute_crc32(data.data(), data.size());
    assert(expected != 0u);

    constexpr int kThreads = 8;
    constexpr int kIterations = 500;
    std::atomic<int> failures{0};
    std::vector<std::thread> threads;
    threads.reserve(kThreads);
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&]() {
            for (int i = 0; i < kIterations; ++i) {
                if (compute_crc32(known, 9) != expected_known) failures.fetch_add(1);
                if (compute_crc32(data.data(), data.size()) != expected) failures.fetch_add(1);
            }
        });
    }
    for (std::thread& th : threads) th.join();
    assert(failures.load() == 0);
}

void test_byte_by_byte_fragmentation() {
    MsgHello hello{};
    hello.protocol_version = PROTOCOL_VERSION;
    hello.role = static_cast<uint8_t>(Role::Host);
    hello.game_build = GAME_BUILD_SIGNATURE;
    copy_fixed_str(hello.player_name, sizeof(hello.player_name), "HostGoddess");

    MsgBoardSync board{};
    board.turn = 4;
    board.phase = 2;
    board.glass_count = 3;
    board.reason = 1;
    board.glasses[0].drink_id = 10;
    board.glasses[0].alcohol = 20;
    board.glasses[0].multiplier = 1.5f;
    board.glasses[0].flags = 1;

    MsgRuleStateSync rule{};
    rule.turn = 4;
    rule.gauge = 3;
    rule.gauge_max = 7;
    rule.primary_id = 101;
    rule.partner_id = 202;
    rule.active_skill_ids = {11, 22, 33};
    rule.last_suggested_id = 101;
    rule.last_suggested_partner_id = 202;
    rule.is_reroll = 1;
    rule.reroll_cost_paid = 50;

    std::vector<uint8_t> frame;
    std::vector<uint8_t> wire;
    encode_message(MsgType::Hello, 1, hello, frame);
    wire.insert(wire.end(), frame.begin(), frame.end());
    encode_message(MsgType::BoardSync, 2, board, frame);
    wire.insert(wire.end(), frame.begin(), frame.end());
    encode_message(MsgType::RuleStateSync, 3, rule, frame);
    wire.insert(wire.end(), frame.begin(), frame.end());

    StreamDecoder dec;
    DecodedPacket pkt;
    uint64_t crc_errors = 0;
    std::vector<uint32_t> seqs;
    for (size_t i = 0; i < wire.size(); ++i) {
        dec.feed(&wire[i], 1);
        while (dec.next(pkt, &crc_errors)) {
            seqs.push_back(pkt.seq);
            if (pkt.seq == 1) {
                MsgHello got{};
                assert(decode_message(pkt, MsgType::Hello, got));
                assert(got.protocol_version == PROTOCOL_VERSION);
                assert(std::string(got.player_name) == "HostGoddess");
            } else if (pkt.seq == 2) {
                MsgBoardSync got{};
                assert(decode_message(pkt, MsgType::BoardSync, got));
                assert(got.glass_count == 3);
                assert(got.glasses[0].drink_id == 10);
                assert(got.glasses[0].multiplier == 1.5f);
            } else {
                MsgRuleStateSync got{};
                assert(decode_message(pkt, MsgType::RuleStateSync, got));
                assert(got.active_skill_ids.size() == 3);
                assert(got.active_skill_ids[2] == 33);
                assert(got.reroll_cost_paid == 50);
            }
        }
    }
    assert(crc_errors == 0);
    assert(seqs.size() == 3);
    assert(seqs[0] == 1 && seqs[1] == 2 && seqs[2] == 3);
    assert(dec.buffered_bytes() == 0);
}

void test_coalesced_frames() {
    constexpr uint32_t kCount = 2000;
    std::vector<uint8_t> blob;
    for (uint32_t i = 0; i < kCount; ++i) {
        MsgGlassSelect gs{};
        gs.turn = static_cast<int32_t>(i);
        gs.glass_index = static_cast<int32_t>(i % 3u);
        gs.drink_id = static_cast<int32_t>(1000u + i);
        gs.seq_in_turn = 0;
        std::vector<uint8_t> frame;
        encode_message(MsgType::GlassSelect, i + 1u, gs, frame);
        blob.insert(blob.end(), frame.begin(), frame.end());
    }

    StreamDecoder dec;
    dec.feed(blob.data(), blob.size());
    DecodedPacket pkt;
    uint64_t crc_errors = 0;
    for (uint32_t i = 0; i < kCount; ++i) {
        assert(dec.next(pkt, &crc_errors));
        assert(pkt.type == MsgType::GlassSelect);
        assert(pkt.seq == i + 1u);
        MsgGlassSelect gs{};
        assert(decode_payload(pkt.payload.data(), pkt.payload.size(), gs));
        assert(gs.turn == static_cast<int32_t>(i));
        assert(gs.drink_id == static_cast<int32_t>(1000u + i));
    }
    assert(!dec.next(pkt, &crc_errors));
    assert(crc_errors == 0);
    assert(dec.buffered_bytes() == 0);
}

void test_corrupt_frame_recovery() {
    MsgPingPong p1{111};
    MsgPingPong p2{222};
    std::vector<uint8_t> good1;
    std::vector<uint8_t> good2;
    encode_message(MsgType::Ping, 10, p1, good1);
    encode_message(MsgType::Pong, 11, p2, good2);

    std::vector<uint8_t> corrupt = good1;
    corrupt[sizeof(FrameHeader) + 1u] ^= 0xFFu;

    std::vector<uint8_t> stream;
    stream.push_back(0xDEu);
    stream.push_back(0xADu);
    stream.insert(stream.end(), corrupt.begin(), corrupt.end());
    stream.insert(stream.end(), good1.begin(), good1.end());
    stream.insert(stream.end(), good2.begin(), good2.end());

    StreamDecoder dec;
    dec.feed(stream.data(), stream.size());
    DecodedPacket pkt;
    uint64_t crc_errors = 0;
    assert(dec.next(pkt, &crc_errors));
    assert(pkt.type == MsgType::Ping);
    assert(pkt.seq == 10);
    assert(crc_errors == 1);
    assert(dec.next(pkt, &crc_errors));
    assert(pkt.type == MsgType::Pong);
    assert(pkt.seq == 11);
    assert(crc_errors == 1);
    assert(!dec.next(pkt, &crc_errors));
}

void test_v1_and_wrong_build_rejection() {
    ByteWriter v1;
    v1.write_u32(PROTOCOL_MAGIC);
    v1.write_u16(1u);
    v1.write_u16(static_cast<uint16_t>(MsgType::Ping));
    v1.write_u32(77u);
    v1.write_u32(8u);
    v1.write_u64(424242ull);
    const uint32_t v1_crc = compute_crc32(v1.bytes().data(), v1.size());
    v1.write_u32(v1_crc);
    const std::vector<uint8_t> v1_frame = v1.take();

    ByteWriter bad_len;
    bad_len.write_u32(PROTOCOL_MAGIC);
    bad_len.write_u16(PROTOCOL_VERSION);
    bad_len.write_u16(static_cast<uint16_t>(MsgType::MatchStart));
    bad_len.write_u32(1u);
    bad_len.write_u32(0xFFFFFFFFu);
    const std::vector<uint8_t> bad_len_bytes = bad_len.take();

    MsgPingPong ping{999ull};
    std::vector<uint8_t> v2_frame;
    encode_message(MsgType::Ping, 99, ping, v2_frame);

    std::vector<uint8_t> stream;
    stream.insert(stream.end(), v1_frame.begin(), v1_frame.end());
    stream.insert(stream.end(), bad_len_bytes.begin(), bad_len_bytes.end());
    stream.insert(stream.end(), v2_frame.begin(), v2_frame.end());

    StreamDecoder dec;
    dec.feed(stream.data(), stream.size());
    DecodedPacket pkt;
    uint64_t crc_errors = 0;
    assert(dec.next(pkt, &crc_errors));
    assert(pkt.type == MsgType::Ping);
    assert(pkt.seq == 99);
    assert(crc_errors == 0);
    assert(!dec.next(pkt, &crc_errors));

    MsgHello hello{};
    hello.protocol_version = 1;
    hello.role = static_cast<uint8_t>(Role::Client);
    hello.game_build = GAME_BUILD_SIGNATURE;
    assert(!validate_hello(hello));

    hello.protocol_version = PROTOCOL_VERSION;
    hello.game_build = 0x11223344u;
    assert(!validate_hello(hello));

    hello.game_build = GAME_BUILD_SIGNATURE;
    assert(validate_hello(hello));
}

void test_garbage_resync_bounded() {
    const size_t cap = StreamDecoder::DEFAULT_MAX_BUFFER_BYTES;
    assert(cap == 256u * 1024u);
    std::vector<uint8_t> garbage(1024u * 1024u, 0x5Au);

    StreamDecoder dec;
    size_t offset = 0;
    while (offset < garbage.size()) {
        const size_t chunk = std::min<size_t>(4096u, garbage.size() - offset);
        dec.feed(garbage.data() + offset, chunk);
        offset += chunk;
        assert(dec.buffered_bytes() <= cap);
    }
    DecodedPacket pkt;
    uint64_t crc_errors = 0;
    assert(!dec.next(pkt, &crc_errors));
    assert(crc_errors == 0);
    assert(dec.buffered_bytes() <= 3u);

    StreamDecoder one_shot;
    one_shot.feed(garbage.data(), garbage.size());
    assert(one_shot.buffered_bytes() <= cap);
    assert(!one_shot.next(pkt, &crc_errors));
    assert(one_shot.buffered_bytes() <= 3u);

    MsgPingPong ping{9876543210ull};
    std::vector<uint8_t> wire;
    encode_message(MsgType::Ping, 7, ping, wire);
    dec.feed(wire.data(), wire.size());
    assert(dec.next(pkt, &crc_errors));
    assert(pkt.type == MsgType::Ping);
    assert(pkt.seq == 7);
    MsgPingPong got{};
    assert(decode_payload(pkt.payload.data(), pkt.payload.size(), got));
    assert(got.timestamp_ms == 9876543210ull);
}

void test_all_message_roundtrips() {
    MsgHello hello{};
    hello.protocol_version = PROTOCOL_VERSION;
    hello.role = static_cast<uint8_t>(Role::Host);
    hello.game_build = GAME_BUILD_SIGNATURE;
    copy_fixed_str(hello.player_name, sizeof(hello.player_name), "HostGoddess");
    (void)encode_and_check_payload(hello);

    MsgHelloAck ack{};
    ack.accepted = 1;
    ack.peer_role = static_cast<uint8_t>(Role::Client);
    ack.session_seed = 0x12345678u;
    copy_fixed_str(ack.peer_name, sizeof(ack.peer_name), "ClientDrinker");
    (void)encode_and_check_payload(ack);

    MsgPingPong ping{1234567890123ull};
    (void)encode_and_check_payload(ping);

    MsgDisconnect disconnect{static_cast<uint32_t>(DisconnectReason::PeerClosed)};
    (void)encode_and_check_payload(disconnect);

    MsgChat chat{};
    std::memset(chat.text, 0, sizeof(chat.text));
    copy_fixed_str(chat.text, sizeof(chat.text), "hello world");
    (void)encode_and_check_payload(chat);

    MsgMatchStart match{};
    match.match_id = 101;
    match.session_seed = 0xCAFEBABEu;
    match.round_num = 2;
    match.host_alc_max = 120;
    match.client_alc_max = 110;
    match.host_goes_first = 1;
    (void)encode_and_check_payload(match);

    MsgResyncRequest resync{};
    resync.match_id = 101;
    resync.current_revision = 12;
    resync.reason = 2;
    (void)encode_and_check_payload(resync);

    MsgDeckSync deck{};
    deck.turn = 3;
    deck.deck_drink_ids = {1, 2, 3, 4};
    deck.discard_drink_ids = {5, 6};
    (void)encode_and_check_payload(deck);

    MsgBoardSync board{};
    board.turn = 4;
    board.phase = 2;
    board.glass_count = 3;
    board.reason = 1;
    board.glasses[0] = {10, 20, 1.5f, 1, {0, 0, 0}};
    board.glasses[1] = {11, 40, 2.0f, 3, {0, 0, 0}};
    (void)encode_and_check_payload(board);

    MsgCoinFlip coin_flip{};
    coin_flip.turn = 4;
    coin_flip.host_won_coin = 1;
    (void)encode_and_check_payload(coin_flip);

    MsgGlassSelect glass{};
    glass.turn = 4;
    glass.glass_index = 2;
    glass.drink_id = 1020;
    glass.seq_in_turn = 1;
    (void)encode_and_check_payload(glass);

    MsgDrinkPlayed played{};
    played.turn = 5;
    played.drink_id = 30;
    (void)encode_and_check_payload(played);

    MsgTrickUsed trick{};
    trick.turn = 5;
    trick.skill_item_id = 3001;
    trick.target_glass_index = 2;
    (void)encode_and_check_payload(trick);

    MsgTrickCanceled canceled{};
    canceled.turn = 5;
    canceled.skill_item_id = 3001;
    canceled.reason = 7;
    (void)encode_and_check_payload(canceled);

    MsgFamSkillSync fam{};
    fam.turn = 6;
    fam.fam_skill_id = 5001;
    (void)encode_and_check_payload(fam);

    MsgStatusSync status{};
    status.turn = 6;
    status.sender_alcohol = 10;
    status.sender_alcohol_max = 100;
    status.sender_tp = 5;
    status.opp_alcohol = 80;
    status.opp_alcohol_max = 100;
    status.sender_busted = 0;
    status.opp_busted = 1;
    (void)encode_and_check_payload(status);

    MsgDeckMutation mutation{};
    mutation.turn = 7;
    mutation.drink_id = 1020;
    mutation.is_bless = 1;
    (void)encode_and_check_payload(mutation);

    MsgCardInventorySync inventory{};
    inventory.turn = 8;
    inventory.equipped_skill_ids = {101, 102};
    inventory.equipped_ranks = {1, 3};
    inventory.drink_hand_ids = {201, 202, 203};
    (void)encode_and_check_payload(inventory);

    MsgCardStateSync card_state{};
    card_state.turn = 8;
    card_state.sealed_skill_ids = {301, 302};
    card_state.face_down_skill_ids = {401};
    (void)encode_and_check_payload(card_state);

    MsgCoinSync coins{};
    coins.slot = static_cast<uint8_t>(PlayerSlot::Client);
    coins.fair_pvp_baseline = 1;
    coins.balance = 1234567890123LL;
    coins.delta = -500;
    coins.reason = 3;
    coins.coin_gain_mult = 1.25f;
    coins.coin_used_mult = 0.5f;
    coins.fam_coin_gain_mult = 2.0f;
    (void)encode_and_check_payload(coins);

    MsgRuleStateSync rule{};
    rule.turn = 9;
    rule.gauge = 4;
    rule.gauge_max = 8;
    rule.primary_id = 9001;
    rule.partner_id = 9002;
    rule.last_suggested_id = 9001;
    rule.last_suggested_partner_id = 9002;
    rule.reroll_cost_paid = 30;
    rule.is_reroll = 1;
    rule.active_skill_ids = {9001, 9002, 9003};
    (void)encode_and_check_payload(rule);

    MsgAlcoholFullSync alcohol{};
    alcohol.turn = 10;
    alcohol.slot = static_cast<uint8_t>(PlayerSlot::Host);
    alcohol.cool_off_override = 1;
    alcohol.is_recover_coin_flip = 0;
    alcohol.is_reverse_glass_select = 1;
    alcohol.is_finished_1st_cheer = 1;
    alcohol.drinker.busted = 1;
    alcohol.drinker.alcohol_state = 4;
    alcohol.drinker.alcohol_current = 77;
    alcohol.drinker.alcohol_previous = 70;
    alcohol.drinker.alcohol_max = 100;
    alcohol.drinker.alcohol_percent = 77.5f;
    alcohol.drinker.level = 3;
    alcohol.drinker.total_tp = 44;
    alcohol.drinker.total_alcohol_consumed = 120;
    alcohol.drinker.last_drink_power = 15;
    alcohol.drinker.lp = 2;
    alcohol.drinker.max_lp = 5;
    (void)encode_and_check_payload(alcohol);

    MsgSoulSync soul{};
    soul.slot = static_cast<uint8_t>(PlayerSlot::Client);
    soul.state.alcohol_max_bonus = 40;
    soul.state.free_change_count_bonus = 2;
    soul.state.hand_limit_bonus = 1;
    soul.state.required_alcohol_offset = -10;
    soul.state.coin_gained_multiplier = 1.5f;
    for (size_t i = 0; i < SOUL_RAW_STATE_BYTES; ++i) {
        soul.state.raw_passive_bytes[i] = static_cast<uint8_t>((i * 7u + 3u) & 0xFFu);
        soul.state.raw_round_bytes[i] = static_cast<uint8_t>((i * 11u + 5u) & 0xFFu);
    }
    soul.state.acquired_soul_ids = {9001, 9002, 9003};
    soul.state.acquired_soul_counts = {2, 1, 4};
    soul.state.is_reset = 1;
    soul.state.fair_pvp_baseline = 0;
    (void)encode_and_check_payload(soul);
}

void test_byte_reader_bounds() {
    ByteWriter writer;
    writer.write_u16(0x1234u);
    writer.write_u32(0xDEADBEEFu);
    writer.write_f32(2.5f);
    const std::vector<uint8_t> bytes = writer.take();

    ByteReader reader(bytes);
    uint16_t a = 0;
    uint32_t b = 0;
    float c = 0.0f;
    assert(reader.read_u16(a) && a == 0x1234u);
    assert(reader.read_u32(b) && b == 0xDEADBEEFu);
    assert(reader.read_f32(c) && c == 2.5f);
    assert(reader.remaining() == 0);

    uint8_t extra = 0;
    assert(!reader.read_u8(extra));

    ByteReader short_reader(bytes.data(), 2);
    uint32_t too_big = 0;
    assert(!short_reader.read_u32(too_big));
    assert(short_reader.offset() == 0);

    const uint8_t bad_bool[1] = {2};
    ByteReader bool_reader(bad_bool, 1);
    bool value = false;
    assert(!bool_reader.read_bool(value));

    ByteWriter signed_writer;
    signed_writer.write_i64(-123456789012345LL);
    signed_writer.write_i32(-42);
    ByteReader signed_reader(signed_writer.bytes());
    int64_t i64 = 0;
    int32_t i32 = 0;
    assert(signed_reader.read_i64(i64) && i64 == -123456789012345LL);
    assert(signed_reader.read_i32(i32) && i32 == -42);
}

class FakeTransport : public ISyncTransport {
public:
    bool send_raw(MsgType type, const void* payload, uint32_t len) override {
        last_type = type;
        const auto* bytes = static_cast<const uint8_t*>(payload);
        last_payload.assign(bytes, bytes + len);
        ++send_count;
        return true;
    }

    bool is_connected() const override { return connected; }
    Role role() const override { return role_value; }
    uint32_t session_seed() const override { return seed_value; }

    MsgType last_type{};
    std::vector<uint8_t> last_payload;
    int send_count = 0;
    bool connected = true;
    Role role_value = Role::Host;
    uint32_t seed_value = 0x12345678u;
};

void test_transport_helpers() {
    FakeTransport transport;
    assert(transport.is_connected());
    assert(transport.role() == Role::Host);
    assert(transport.session_seed() == 0x12345678u);

    MsgPingPong ping{42};
    assert(transport.send_message(MsgType::Ping, ping));
    assert(transport.send_count == 1);
    assert(transport.last_type == MsgType::Ping);
    MsgPingPong got{};
    assert(decode_payload(transport.last_payload.data(), transport.last_payload.size(), got));
    assert(got.timestamp_ms == 42);

    MsgDisconnect disconnect{static_cast<uint32_t>(DisconnectReason::Normal)};
    assert(transport.send_struct(MsgType::Disconnect, disconnect));
    assert(transport.send_count == 2);
    assert(transport.last_type == MsgType::Disconnect);
    assert(transport.last_payload.size() == sizeof(MsgDisconnect));
}

} // namespace

void run_protocol_tests() {
    test_constants_and_crc();
    test_crc32_concurrent();
    test_byte_by_byte_fragmentation();
    test_coalesced_frames();
    test_corrupt_frame_recovery();
    test_v1_and_wrong_build_rejection();
    test_garbage_resync_bounded();
    test_all_message_roundtrips();
    test_byte_reader_bounds();
    test_transport_helpers();
    std::printf("[PASS] protocol tests\n");
}
