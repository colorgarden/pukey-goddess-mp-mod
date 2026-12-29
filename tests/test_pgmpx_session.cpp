#include "../src/pgmpx/session.hpp"
#include "../src/pgmpx/messages.hpp"
#include "../src/pgmpx/wire.hpp"
#include "test_support.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <deque>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

using namespace pgmp;
using namespace pgmp::v3;

namespace {

uint64_t now_ms() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

struct Channel {
    std::vector<uint8_t> data;
    size_t head = 0;

    void push(const uint8_t* p, size_t n) {
        if (n > 0) data.insert(data.end(), p, p + n);
    }

    size_t pop(uint8_t* out, size_t cap) {
        const size_t avail = data.size() - head;
        if (avail == 0) return 0;
        const size_t n = avail < cap ? avail : cap;
        std::memcpy(out, data.data() + head, n);
        head += n;
        if (head == data.size()) {
            data.clear();
            head = 0;
        }
        return n;
    }

    size_t size() const { return data.size() - head; }
};

class PipeEndpoint : public IByteTransport {
public:
    PipeEndpoint(Channel* out, Channel* in) : out_(out), in_(in) {}

    int send_bytes(const uint8_t* data, size_t len) override {
        if (fail_send) return -1;
        if (len == 0) return 0;
        out_->push(data, len);
        return static_cast<int>(len);
    }

    int recv_bytes(uint8_t* data, size_t len) override {
        if (fail_recv) return -1;
        return static_cast<int>(in_->pop(data, len));
    }

    bool fail_send = false;
    bool fail_recv = false;

private:
    Channel* out_;
    Channel* in_;
};

class BytePipe {
public:
    BytePipe() : endpoint_a(&a_to_b, &b_to_a), endpoint_b(&b_to_a, &a_to_b) {}

    Channel a_to_b;
    Channel b_to_a;
    PipeEndpoint endpoint_a;
    PipeEndpoint endpoint_b;
};

SessionConfigV3 host_config() {
    SessionConfigV3 cfg;
    cfg.role = RoleV3::Host;
    cfg.player_name = "Hostess";
    cfg.capabilities = kCapRequiredAll;
    cfg.required_capabilities = kCapRequiredAll;
    cfg.host_epoch = 7;
    return cfg;
}

SessionConfigV3 client_config() {
    SessionConfigV3 cfg;
    cfg.role = RoleV3::Client;
    cfg.player_name = "Drinker";
    cfg.capabilities = kCapRequiredAll;
    cfg.game_build = kGameBuildSig;
    cfg.client_nonce = 0xAABBCCDDEEFF0011ull;
    return cfg;
}

void run_handshake(SessionV3& host, SessionV3& client) {
    PGMP_ASSERT(host.begin());
    PGMP_ASSERT(client.begin());
    for (int i = 0; i < 20; ++i) {
        host.pump();
        client.pump();
        if (host.state() != SessionStateV3::Handshaking &&
            client.state() != SessionStateV3::Handshaking) {
            break;
        }
    }
}

void pump_until(SessionV3& a, SessionV3& b, const std::function<bool()>& done,
                int max_rounds = 200) {
    for (int i = 0; i < max_rounds && !done(); ++i) {
        a.pump();
        b.pump();
    }
}

bool token_is_zero(const std::array<uint8_t, 16>& token) {
    for (uint8_t b : token) {
        if (b != 0) return false;
    }
    return true;
}

std::vector<uint8_t> make_payload(size_t size) {
    std::vector<uint8_t> out(size);
    for (size_t i = 0; i < size; ++i) {
        out[i] = static_cast<uint8_t>((i * 29u + 7u) & 0xFFu);
    }
    return out;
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
    w.write_u32(crc32(w.bytes().data(), w.size()));
    return w.take();
}

void make_snapshot_messages(uint32_t snapshot_id,
                            const std::vector<uint8_t>& payload,
                            uint32_t chunk_size,
                            SnapshotBeginV3& begin,
                            std::vector<SnapshotChunkV3>& chunks,
                            SnapshotEndV3& end) {
    const Envelope env = []() {
        Envelope e;
        e.match_id = 900;
        e.epoch = 2;
        e.revision = 4;
        e.request_id = 77;
        return e;
    }();
    const uint32_t total = static_cast<uint32_t>(payload.size());
    const uint32_t count =
        total == 0 ? 0u : (total + chunk_size - 1u) / chunk_size;
    const uint32_t hash = crc32(payload.empty() ? nullptr : payload.data(), payload.size());

    begin = SnapshotBeginV3{};
    begin.env = env;
    begin.snapshot_id = snapshot_id;
    begin.total_bytes = total;
    begin.chunk_count = count;
    begin.state_hash = hash;

    chunks.clear();
    for (uint32_t i = 0; i < count; ++i) {
        SnapshotChunkV3 chunk;
        chunk.env = env;
        chunk.snapshot_id = snapshot_id;
        chunk.chunk_index = i;
        const size_t start = static_cast<size_t>(i) * chunk_size;
        const size_t len = std::min<size_t>(chunk_size, payload.size() - start);
        chunk.data.assign(payload.begin() + static_cast<std::ptrdiff_t>(start),
                          payload.begin() + static_cast<std::ptrdiff_t>(start + len));
        chunks.push_back(std::move(chunk));
    }

    end = SnapshotEndV3{};
    end.env = env;
    end.snapshot_id = snapshot_id;
    end.state_hash = hash;
}

void test_handshake_success() {
    BytePipe pipe;
    SessionConfigV3 host_cfg = host_config();
    host_cfg.session_id = 0x12345678u;
    int gate_calls = 0;
    HelloV3 gate_hello;
    host_cfg.can_accept_client = [&](const HelloV3& hello) {
        ++gate_calls;
        gate_hello = hello;
        return true;
    };
    SessionConfigV3 client_cfg = client_config();

    SessionV3 host(host_cfg, &pipe.endpoint_a);
    SessionV3 client(client_cfg, &pipe.endpoint_b);

    int callbacks = 0;
    client.set_message_callback([&](MsgTypeV3, const DecodedFrameV3&) { ++callbacks; });

    // Sending before becoming Active must fail.
    PingPongV3 early;
    early.timestamp_ms = 1;
    PGMP_ASSERT(!client.send(MsgTypeV3::Ping, early));

    run_handshake(host, client);

    PGMP_ASSERT_EQ(host.state(), SessionStateV3::Active);
    PGMP_ASSERT_EQ(client.state(), SessionStateV3::Active);
    PGMP_ASSERT_EQ(callbacks, 0);
    PGMP_ASSERT_EQ(gate_calls, 1);
    PGMP_ASSERT_EQ(gate_hello.role, RoleV3::Client);
    PGMP_ASSERT_EQ(gate_hello.game_build, kGameBuildSig);
    PGMP_ASSERT_EQ(gate_hello.capabilities, kCapRequiredAll);
    PGMP_ASSERT(gate_hello.player_name == "Drinker");
    PGMP_ASSERT_EQ(gate_hello.client_nonce, 0xAABBCCDDEEFF0011ull);

    PGMP_ASSERT(host.peer_name() == "Drinker");
    PGMP_ASSERT(client.peer_name() == "Hostess");
    PGMP_ASSERT_EQ(host.session_id(), 0x12345678u);
    PGMP_ASSERT_EQ(client.session_id(), 0x12345678u);
    PGMP_ASSERT_EQ(host.host_epoch(), 7u);
    PGMP_ASSERT_EQ(client.host_epoch(), 7u);
    PGMP_ASSERT_EQ(client.assigned_slot(), 1u);
    PGMP_ASSERT_EQ(client.negotiated_caps(), kCapRequiredAll);
    PGMP_ASSERT_EQ(host.next_seq(), 2u);
    PGMP_ASSERT_EQ(client.next_seq(), 2u);
    PGMP_ASSERT(!token_is_zero(host.resume_token()));
    PGMP_ASSERT(host.resume_token() == client.resume_token());
    PGMP_ASSERT_EQ(host.close_reason(), SessionCloseReasonV3::None);
    PGMP_ASSERT_EQ(client.close_reason(), SessionCloseReasonV3::None);
}

void test_reject_v2() {
    // Raw legacy v2 frame on the wire fails closed with VersionMismatch.
    BytePipe pipe;
    SessionV3 host(host_config(), &pipe.endpoint_a);
    PGMP_ASSERT(host.begin());
    const std::vector<uint8_t> v2 = make_v2_frame(2, 0x0003u, 1u, {1, 2, 3, 4});
    PGMP_ASSERT_EQ(pipe.endpoint_b.send_bytes(v2.data(), v2.size()),
                   static_cast<int>(v2.size()));
    host.pump();
    PGMP_ASSERT_EQ(host.state(), SessionStateV3::Closed);
    PGMP_ASSERT_EQ(host.close_reason(), SessionCloseReasonV3::VersionMismatch);
    PGMP_ASSERT_EQ(host.last_decode_error(), DecodeError::VersionMismatch);

    // A v3-framed Hello claiming only v2 support is rejected with an ack.
    BytePipe pipe2;
    SessionV3 host2(host_config(), &pipe2.endpoint_a);
    SessionConfigV3 client_cfg = client_config();
    client_cfg.min_version = 2;
    client_cfg.max_version = 2;
    SessionV3 client2(client_cfg, &pipe2.endpoint_b);
    run_handshake(host2, client2);
    PGMP_ASSERT_EQ(host2.state(), SessionStateV3::Rejected);
    PGMP_ASSERT_EQ(client2.state(), SessionStateV3::Rejected);
    PGMP_ASSERT_EQ(host2.reject_reason(), RejectReasonV3::VersionMismatch);
    PGMP_ASSERT_EQ(client2.reject_reason(), RejectReasonV3::VersionMismatch);
    PGMP_ASSERT_EQ(host2.close_reason(), SessionCloseReasonV3::HandshakeRejected);
    PGMP_ASSERT_EQ(client2.close_reason(), SessionCloseReasonV3::HandshakeRejected);
}

void test_reject_build_mismatch() {
    BytePipe pipe;
    SessionV3 host(host_config(), &pipe.endpoint_a);
    SessionConfigV3 cfg = client_config();
    cfg.game_build = 0xDEADBEEFu;
    SessionV3 client(cfg, &pipe.endpoint_b);
    run_handshake(host, client);
    PGMP_ASSERT_EQ(host.state(), SessionStateV3::Rejected);
    PGMP_ASSERT_EQ(client.state(), SessionStateV3::Rejected);
    PGMP_ASSERT_EQ(host.reject_reason(), RejectReasonV3::BuildMismatch);
    PGMP_ASSERT_EQ(client.reject_reason(), RejectReasonV3::BuildMismatch);
}

void test_reject_missing_capability() {
    BytePipe pipe;
    SessionConfigV3 host_cfg = host_config();
    host_cfg.required_capabilities = kCapModeA | kCapModeB | kCapReconnect;
    SessionV3 host(host_cfg, &pipe.endpoint_a);
    SessionConfigV3 cfg = client_config();
    cfg.capabilities = kCapModeA | kCapModeB;
    SessionV3 client(cfg, &pipe.endpoint_b);
    run_handshake(host, client);
    PGMP_ASSERT_EQ(host.state(), SessionStateV3::Rejected);
    PGMP_ASSERT_EQ(client.state(), SessionStateV3::Rejected);
    PGMP_ASSERT_EQ(host.reject_reason(), RejectReasonV3::MissingCapability);
    PGMP_ASSERT_EQ(client.reject_reason(), RejectReasonV3::MissingCapability);
}

void test_reject_host_not_in_lobby() {
    BytePipe pipe;
    SessionConfigV3 host_cfg = host_config();
    int gate_calls = 0;
    host_cfg.can_accept_client = [&](const HelloV3&) {
        ++gate_calls;
        return false;
    };
    SessionV3 host(host_cfg, &pipe.endpoint_a);
    SessionV3 client(client_config(), &pipe.endpoint_b);
    run_handshake(host, client);
    PGMP_ASSERT_EQ(gate_calls, 1);
    PGMP_ASSERT_EQ(host.state(), SessionStateV3::Rejected);
    PGMP_ASSERT_EQ(client.state(), SessionStateV3::Rejected);
    PGMP_ASSERT_EQ(host.reject_reason(), RejectReasonV3::HostNotInLobby);
    PGMP_ASSERT_EQ(client.reject_reason(), RejectReasonV3::HostNotInLobby);
    PGMP_ASSERT_EQ(host.assigned_slot(), 0u);
}

void test_resume_token_handoff() {
    std::array<uint8_t, 16> token{};
    {
        BytePipe pipe;
        SessionV3 host(host_config(), &pipe.endpoint_a);
        SessionV3 client(client_config(), &pipe.endpoint_b);
        run_handshake(host, client);
        PGMP_ASSERT_EQ(host.state(), SessionStateV3::Active);
        PGMP_ASSERT_EQ(client.state(), SessionStateV3::Active);
        token = host.resume_token();
        PGMP_ASSERT(!token_is_zero(token));
        PGMP_ASSERT(client.resume_token() == token);
    }

    // Matching resume token is accepted and keeps the token/session.
    {
        BytePipe pipe;
        SessionConfigV3 host_cfg = host_config();
        host_cfg.expected_resume_token = token;
        host_cfg.session_id = 0x77770001u;
        host_cfg.host_epoch = 3;
        SessionConfigV3 client_cfg = client_config();
        client_cfg.resume_token = token;
        SessionV3 host(host_cfg, &pipe.endpoint_a);
        SessionV3 client(client_cfg, &pipe.endpoint_b);
        run_handshake(host, client);
        PGMP_ASSERT_EQ(host.state(), SessionStateV3::Active);
        PGMP_ASSERT_EQ(client.state(), SessionStateV3::Active);
        PGMP_ASSERT(host.resume_token() == token);
        PGMP_ASSERT(client.resume_token() == token);
        PGMP_ASSERT_EQ(host.session_id(), 0x77770001u);
        PGMP_ASSERT_EQ(client.session_id(), 0x77770001u);
        PGMP_ASSERT_EQ(client.host_epoch(), 3u);
    }

    // Wrong resume token is rejected.
    {
        BytePipe pipe;
        SessionConfigV3 host_cfg = host_config();
        host_cfg.expected_resume_token = token;
        SessionConfigV3 client_cfg = client_config();
        client_cfg.resume_token = token;
        client_cfg.resume_token[15] ^= 0x5Au;
        SessionV3 host(host_cfg, &pipe.endpoint_a);
        SessionV3 client(client_cfg, &pipe.endpoint_b);
        run_handshake(host, client);
        PGMP_ASSERT_EQ(host.state(), SessionStateV3::Rejected);
        PGMP_ASSERT_EQ(client.state(), SessionStateV3::Rejected);
        PGMP_ASSERT_EQ(host.reject_reason(), RejectReasonV3::InvalidResumeToken);
        PGMP_ASSERT_EQ(client.reject_reason(), RejectReasonV3::InvalidResumeToken);
    }

    // Unknown token against a host with no expected token is rejected.
    {
        BytePipe pipe;
        SessionConfigV3 client_cfg = client_config();
        client_cfg.resume_token = token;
        SessionV3 host(host_config(), &pipe.endpoint_a);
        SessionV3 client(client_cfg, &pipe.endpoint_b);
        run_handshake(host, client);
        PGMP_ASSERT_EQ(host.state(), SessionStateV3::Rejected);
        PGMP_ASSERT_EQ(client.state(), SessionStateV3::Rejected);
        PGMP_ASSERT_EQ(host.reject_reason(), RejectReasonV3::InvalidResumeToken);
    }
}

void test_host_issued_resume_token() {
    std::array<uint8_t, 16> issued{};
    for (size_t i = 0; i < issued.size(); ++i) {
        issued[i] = static_cast<uint8_t>((0x40u + i * 11u) & 0xFFu);
    }
    PGMP_ASSERT(!token_is_zero(issued));

    {
        BytePipe pipe;
        SessionConfigV3 host_cfg = host_config();
        host_cfg.host_issued_resume_token = issued;
        host_cfg.expected_resume_token = issued;
        SessionV3 host(host_cfg, &pipe.endpoint_a);
        SessionV3 client(client_config(), &pipe.endpoint_b);
        run_handshake(host, client);
        PGMP_ASSERT_EQ(host.state(), SessionStateV3::Active);
        PGMP_ASSERT_EQ(client.state(), SessionStateV3::Active);
        PGMP_ASSERT(host.resume_token() == issued);
        PGMP_ASSERT(client.resume_token() == issued);
    }

    {
        BytePipe pipe;
        SessionConfigV3 host_cfg = host_config();
        host_cfg.host_issued_resume_token = issued;
        host_cfg.expected_resume_token = issued;
        SessionConfigV3 client_cfg = client_config();
        client_cfg.resume_token = issued;
        SessionV3 host(host_cfg, &pipe.endpoint_a);
        SessionV3 client(client_cfg, &pipe.endpoint_b);
        run_handshake(host, client);
        PGMP_ASSERT_EQ(host.state(), SessionStateV3::Active);
        PGMP_ASSERT_EQ(client.state(), SessionStateV3::Active);
        PGMP_ASSERT(host.resume_token() == issued);
        PGMP_ASSERT(client.resume_token() == issued);
    }

    {
        BytePipe pipe;
        SessionConfigV3 host_cfg = host_config();
        host_cfg.expected_resume_token = issued;
        SessionConfigV3 client_cfg = client_config();
        client_cfg.resume_token = issued;
        client_cfg.resume_token[0] ^= 0xFFu;
        SessionV3 host(host_cfg, &pipe.endpoint_a);
        SessionV3 client(client_cfg, &pipe.endpoint_b);
        run_handshake(host, client);
        PGMP_ASSERT_EQ(host.state(), SessionStateV3::Rejected);
        PGMP_ASSERT_EQ(client.state(), SessionStateV3::Rejected);
        PGMP_ASSERT_EQ(host.reject_reason(), RejectReasonV3::InvalidResumeToken);
        PGMP_ASSERT_EQ(client.reject_reason(), RejectReasonV3::InvalidResumeToken);
    }
}

void test_snapshot_reassembler() {
    const std::vector<uint8_t> payload = make_payload(30000);
    SnapshotBeginV3 begin;
    std::vector<SnapshotChunkV3> chunks;
    SnapshotEndV3 end;
    make_snapshot_messages(42, payload, 10000, begin, chunks, end);
    PGMP_ASSERT_EQ(chunks.size(), 3u);

    SnapshotReassembler r;
    PGMP_ASSERT(r.begin(begin));
    PGMP_ASSERT(r.in_progress());
    PGMP_ASSERT_EQ(r.last_reason(), SnapshotRejectReason::None);
    for (const SnapshotChunkV3& chunk : chunks) {
        PGMP_ASSERT(r.chunk(chunk));
    }
    PGMP_ASSERT_EQ(r.chunks_received(), 3u);
    PGMP_ASSERT(r.end(end));
    PGMP_ASSERT(r.complete());
    PGMP_ASSERT(!r.in_progress());
    PGMP_ASSERT_EQ(r.last_reason(), SnapshotRejectReason::None);
    PGMP_ASSERT_EQ(r.payload(), payload);
    PGMP_ASSERT_EQ(r.snapshot_id(), 42u);
    PGMP_ASSERT_EQ(r.take_payload(), payload);
    PGMP_ASSERT(!r.complete());

    // Out-of-order chunk.
    {
        SnapshotReassembler rr;
        PGMP_ASSERT(rr.begin(begin));
        PGMP_ASSERT(!rr.chunk(chunks[1]));
        PGMP_ASSERT_EQ(rr.last_reason(), SnapshotRejectReason::OutOfOrderChunk);
        PGMP_ASSERT(rr.in_progress());
    }

    // Duplicate chunk.
    {
        SnapshotReassembler rr;
        PGMP_ASSERT(rr.begin(begin));
        PGMP_ASSERT(rr.chunk(chunks[0]));
        PGMP_ASSERT(!rr.chunk(chunks[0]));
        PGMP_ASSERT_EQ(rr.last_reason(), SnapshotRejectReason::DuplicateChunk);
    }

    // Out-of-range chunk index.
    {
        SnapshotReassembler rr;
        PGMP_ASSERT(rr.begin(begin));
        SnapshotChunkV3 bad = chunks[0];
        bad.chunk_index = 3;
        PGMP_ASSERT(!rr.chunk(bad));
        PGMP_ASSERT_EQ(rr.last_reason(), SnapshotRejectReason::ChunkOutOfRange);
    }

    // Snapshot id mismatch on chunk and end.
    {
        SnapshotReassembler rr;
        PGMP_ASSERT(rr.begin(begin));
        SnapshotChunkV3 bad_chunk = chunks[0];
        bad_chunk.snapshot_id = 99;
        PGMP_ASSERT(!rr.chunk(bad_chunk));
        PGMP_ASSERT_EQ(rr.last_reason(), SnapshotRejectReason::SnapshotIdMismatch);
        SnapshotEndV3 bad_end = end;
        bad_end.snapshot_id = 99;
        PGMP_ASSERT(!rr.end(bad_end));
        PGMP_ASSERT_EQ(rr.last_reason(), SnapshotRejectReason::SnapshotIdMismatch);
    }

    // Oversized chunk data.
    {
        SnapshotReassembler rr;
        PGMP_ASSERT(rr.begin(begin));
        SnapshotChunkV3 bad = chunks[0];
        bad.data.assign(kMaxSnapshotChunkBytes + 1u, 0x11u);
        PGMP_ASSERT(!rr.chunk(bad));
        PGMP_ASSERT_EQ(rr.last_reason(), SnapshotRejectReason::ChunkTooLarge);
    }

    // Cumulative payload exceeds total_bytes.
    {
        SnapshotBeginV3 small;
        small.env = begin.env;
        small.snapshot_id = 5;
        small.total_bytes = 100;
        small.chunk_count = 1;
        small.state_hash = 0;
        SnapshotChunkV3 bad;
        bad.env = begin.env;
        bad.snapshot_id = 5;
        bad.chunk_index = 0;
        bad.data.assign(200, 0x22u);
        SnapshotReassembler rr;
        PGMP_ASSERT(rr.begin(small));
        PGMP_ASSERT(!rr.chunk(bad));
        PGMP_ASSERT_EQ(rr.last_reason(), SnapshotRejectReason::TotalTooLarge);
    }

    // Missing chunk at end.
    {
        SnapshotReassembler rr;
        PGMP_ASSERT(rr.begin(begin));
        PGMP_ASSERT(rr.chunk(chunks[0]));
        PGMP_ASSERT(rr.chunk(chunks[1]));
        PGMP_ASSERT(!rr.end(end));
        PGMP_ASSERT_EQ(rr.last_reason(), SnapshotRejectReason::MissingChunks);
    }

    // Corrupt payload hash rejection.
    {
        std::vector<SnapshotChunkV3> corrupt = chunks;
        corrupt[1].data[10] ^= 0xFFu;
        SnapshotReassembler rr;
        PGMP_ASSERT(rr.begin(begin));
        for (const SnapshotChunkV3& chunk : corrupt) {
            PGMP_ASSERT(rr.chunk(chunk));
        }
        PGMP_ASSERT(!rr.end(end));
        PGMP_ASSERT_EQ(rr.last_reason(), SnapshotRejectReason::HashMismatch);
    }

    // End hash mismatch against Begin.
    {
        SnapshotReassembler rr;
        PGMP_ASSERT(rr.begin(begin));
        for (const SnapshotChunkV3& chunk : chunks) PGMP_ASSERT(rr.chunk(chunk));
        SnapshotEndV3 bad_end = end;
        bad_end.state_hash ^= 1u;
        PGMP_ASSERT(!rr.end(bad_end));
        PGMP_ASSERT_EQ(rr.last_reason(), SnapshotRejectReason::HashMismatch);
    }

    // Exact size mismatch (chunk count matches, payload shorter than total).
    {
        const std::vector<uint8_t> short_payload = make_payload(50);
        SnapshotBeginV3 small;
        small.env = begin.env;
        small.snapshot_id = 6;
        small.total_bytes = 100;
        small.chunk_count = 1;
        small.state_hash = crc32(short_payload.data(), short_payload.size());
        SnapshotChunkV3 chunk;
        chunk.env = begin.env;
        chunk.snapshot_id = 6;
        chunk.chunk_index = 0;
        chunk.data = short_payload;
        SnapshotEndV3 small_end;
        small_end.env = begin.env;
        small_end.snapshot_id = 6;
        small_end.state_hash = small.state_hash;
        SnapshotReassembler rr;
        PGMP_ASSERT(rr.begin(small));
        PGMP_ASSERT(rr.chunk(chunk));
        PGMP_ASSERT(!rr.end(small_end));
        PGMP_ASSERT_EQ(rr.last_reason(), SnapshotRejectReason::SizeMismatch);
    }

    // No active snapshot.
    {
        SnapshotReassembler rr;
        PGMP_ASSERT(!rr.chunk(chunks[0]));
        PGMP_ASSERT_EQ(rr.last_reason(), SnapshotRejectReason::NoActiveSnapshot);
        PGMP_ASSERT(!rr.end(end));
        PGMP_ASSERT_EQ(rr.last_reason(), SnapshotRejectReason::NoActiveSnapshot);
    }

    // Already in progress.
    {
        SnapshotReassembler rr;
        PGMP_ASSERT(rr.begin(begin));
        PGMP_ASSERT(!rr.begin(begin));
        PGMP_ASSERT_EQ(rr.last_reason(), SnapshotRejectReason::AlreadyInProgress);
        PGMP_ASSERT(rr.in_progress());
    }

    // Begin bounds validation.
    {
        SnapshotBeginV3 bad = begin;
        bad.total_bytes = kMaxSnapshotTotalBytes + 1u;
        SnapshotReassembler rr;
        PGMP_ASSERT(!rr.begin(bad));
        PGMP_ASSERT_EQ(rr.last_reason(), SnapshotRejectReason::TotalTooLarge);
        PGMP_ASSERT(!rr.in_progress());
    }
    {
        SnapshotBeginV3 bad = begin;
        bad.chunk_count = bad.total_bytes + 1u;
        SnapshotReassembler rr;
        PGMP_ASSERT(!rr.begin(bad));
        PGMP_ASSERT_EQ(rr.last_reason(), SnapshotRejectReason::TooManyChunks);
    }
    {
        SnapshotBeginV3 bad = begin;
        bad.chunk_count = kMaxSnapshotTotalBytes + 1u;
        SnapshotReassembler rr;
        PGMP_ASSERT(!rr.begin(bad));
        PGMP_ASSERT_EQ(rr.last_reason(), SnapshotRejectReason::TooManyChunks);
    }
    {
        SnapshotBeginV3 bad = begin;
        bad.chunk_count = 0;
        SnapshotReassembler rr;
        PGMP_ASSERT(!rr.begin(bad));
        PGMP_ASSERT_EQ(rr.last_reason(), SnapshotRejectReason::SizeMismatch);
    }

    // Reset clears state.
    r.reset();
    PGMP_ASSERT(!r.in_progress());
    PGMP_ASSERT(!r.complete());
    PGMP_ASSERT(r.payload().empty());
}

void test_snapshot_through_session() {
    BytePipe pipe;
    SessionV3 host(host_config(), &pipe.endpoint_a);
    SessionV3 client(client_config(), &pipe.endpoint_b);
    run_handshake(host, client);
    PGMP_ASSERT_EQ(host.state(), SessionStateV3::Active);
    PGMP_ASSERT_EQ(client.state(), SessionStateV3::Active);

    const std::vector<uint8_t> payload = make_payload(20000);
    SnapshotBeginV3 begin;
    std::vector<SnapshotChunkV3> chunks;
    SnapshotEndV3 end;
    make_snapshot_messages(55, payload, 8192, begin, chunks, end);
    PGMP_ASSERT_EQ(chunks.size(), 3u);

    std::vector<MsgTypeV3> seen_types;
    client.set_message_callback([&](MsgTypeV3 type, const DecodedFrameV3&) {
        seen_types.push_back(type);
    });

    PGMP_ASSERT(host.send(MsgTypeV3::SnapshotBegin, begin));
    for (const SnapshotChunkV3& chunk : chunks) {
        PGMP_ASSERT(host.send(MsgTypeV3::SnapshotChunk, chunk));
    }
    PGMP_ASSERT(host.send(MsgTypeV3::SnapshotEnd, end));

    pump_until(host, client, [&]() { return client.snapshots().complete(); });
    PGMP_ASSERT(client.snapshots().complete());
    PGMP_ASSERT_EQ(client.snapshots().last_reason(), SnapshotRejectReason::None);
    PGMP_ASSERT_EQ(client.snapshots().payload(), payload);
    PGMP_ASSERT_EQ(seen_types.size(), 5u);
    PGMP_ASSERT_EQ(seen_types[0], MsgTypeV3::SnapshotBegin);
    PGMP_ASSERT_EQ(seen_types[1], MsgTypeV3::SnapshotChunk);
    PGMP_ASSERT_EQ(seen_types[2], MsgTypeV3::SnapshotChunk);
    PGMP_ASSERT_EQ(seen_types[3], MsgTypeV3::SnapshotChunk);
    PGMP_ASSERT_EQ(seen_types[4], MsgTypeV3::SnapshotEnd);
}

void test_ordered_bidirectional_delivery() {
    BytePipe pipe;
    SessionV3 host(host_config(), &pipe.endpoint_a);
    SessionV3 client(client_config(), &pipe.endpoint_b);
    run_handshake(host, client);
    PGMP_ASSERT_EQ(host.state(), SessionStateV3::Active);
    PGMP_ASSERT_EQ(client.state(), SessionStateV3::Active);

    struct Received {
        MsgTypeV3 type;
        uint32_t seq;
        uint64_t timestamp;
    };
    std::vector<Received> host_seen;
    std::vector<Received> client_seen;
    host.set_message_callback([&](MsgTypeV3 type, const DecodedFrameV3& frame) {
        PingPongV3 msg;
        PGMP_ASSERT(decode_payload(frame.payload.data(), frame.payload.size(), msg));
        host_seen.push_back({type, frame.seq, msg.timestamp_ms});
    });
    client.set_message_callback([&](MsgTypeV3 type, const DecodedFrameV3& frame) {
        PingPongV3 msg;
        PGMP_ASSERT(decode_payload(frame.payload.data(), frame.payload.size(), msg));
        client_seen.push_back({type, frame.seq, msg.timestamp_ms});
    });

    constexpr uint32_t kCount = 40;
    for (uint32_t i = 0; i < kCount; ++i) {
        PingPongV3 c2h;
        c2h.timestamp_ms = 1000ull + i;
        PGMP_ASSERT(client.send(MsgTypeV3::Ping, c2h));
        PingPongV3 h2c;
        h2c.timestamp_ms = 2000ull + i;
        PGMP_ASSERT(host.send(MsgTypeV3::Pong, h2c));
    }

    pump_until(host, client, [&]() {
        return host_seen.size() == kCount && client_seen.size() == kCount;
    });
    PGMP_ASSERT_EQ(host_seen.size(), static_cast<size_t>(kCount));
    PGMP_ASSERT_EQ(client_seen.size(), static_cast<size_t>(kCount));

    for (uint32_t i = 0; i < kCount; ++i) {
        PGMP_ASSERT_EQ(host_seen[i].type, MsgTypeV3::Ping);
        PGMP_ASSERT_EQ(host_seen[i].seq, i + 2u);
        PGMP_ASSERT_EQ(host_seen[i].timestamp, 1000ull + i);
        PGMP_ASSERT_EQ(client_seen[i].type, MsgTypeV3::Pong);
        PGMP_ASSERT_EQ(client_seen[i].seq, i + 2u);
        PGMP_ASSERT_EQ(client_seen[i].timestamp, 2000ull + i);
    }
    PGMP_ASSERT_EQ(host.last_peer_seq(), kCount + 1u);
    PGMP_ASSERT_EQ(client.last_peer_seq(), kCount + 1u);
    PGMP_ASSERT_EQ(host.next_seq(), kCount + 2u);
    PGMP_ASSERT_EQ(client.next_seq(), kCount + 2u);
    PGMP_ASSERT_EQ(host.pending_send_bytes(), 0u);
    PGMP_ASSERT_EQ(client.pending_send_bytes(), 0u);
}

void test_request_id_tracker() {
    RequestIdTracker tracker(4);
    PGMP_ASSERT(tracker.observe(10));
    PGMP_ASSERT(!tracker.observe(10));
    PGMP_ASSERT(tracker.seen(10));
    PGMP_ASSERT(tracker.observe(11));
    PGMP_ASSERT(tracker.observe(12));
    PGMP_ASSERT(tracker.observe(13));
    PGMP_ASSERT(tracker.observe(14));
    PGMP_ASSERT(!tracker.seen(10));
    PGMP_ASSERT(tracker.observe(10));
    PGMP_ASSERT(!tracker.observe(14));
    tracker.clear();
    PGMP_ASSERT(!tracker.seen(11));
    PGMP_ASSERT(tracker.observe(11));

    RequestIdTracker tiny(0);
    PGMP_ASSERT(tiny.observe(1));
    PGMP_ASSERT(!tiny.observe(1));
}

void test_close_and_error_reasons() {
    // Peer Disconnect closes with PeerClosed and carries the reason.
    {
        BytePipe pipe;
        SessionV3 host(host_config(), &pipe.endpoint_a);
        SessionV3 client(client_config(), &pipe.endpoint_b);
        run_handshake(host, client);
        DisconnectV3 msg;
        msg.reason = 42;
        PGMP_ASSERT(host.send(MsgTypeV3::Disconnect, msg));
        pump_until(host, client, [&]() { return client.state() == SessionStateV3::Closed; });
        PGMP_ASSERT_EQ(client.state(), SessionStateV3::Closed);
        PGMP_ASSERT_EQ(client.close_reason(), SessionCloseReasonV3::PeerClosed);
        PGMP_ASSERT_EQ(client.peer_disconnect_reason(), 42u);
        PingPongV3 ping;
        PGMP_ASSERT(!client.send(MsgTypeV3::Ping, ping));
    }

    // Bad CRC frame closes the session with CrcMismatch.
    {
        BytePipe pipe;
        SessionV3 host(host_config(), &pipe.endpoint_a);
        SessionV3 client(client_config(), &pipe.endpoint_b);
        run_handshake(host, client);
        PingPongV3 ping;
        ping.timestamp_ms = 5;
        std::vector<uint8_t> frame;
        PGMP_ASSERT(encode_message(MsgTypeV3::Ping, 9, ping, frame));
        frame[kFrameHeaderBytes + 1u] ^= 0xFFu;
        PGMP_ASSERT_EQ(pipe.endpoint_b.send_bytes(frame.data(), frame.size()),
                       static_cast<int>(frame.size()));
        host.pump();
        PGMP_ASSERT_EQ(host.state(), SessionStateV3::Closed);
        PGMP_ASSERT_EQ(host.close_reason(), SessionCloseReasonV3::CrcMismatch);
        PGMP_ASSERT_EQ(host.last_decode_error(), DecodeError::CrcMismatch);
    }

    // Oversized payload header closes with PayloadTooLarge.
    {
        BytePipe pipe;
        SessionV3 host(host_config(), &pipe.endpoint_a);
        SessionV3 client(client_config(), &pipe.endpoint_b);
        run_handshake(host, client);
        Writer header;
        header.write_u32(kMagic);
        header.write_u16(kProtocolVersion);
        header.write_u16(static_cast<uint16_t>(MsgTypeV3::Ping));
        header.write_u32(1u);
        header.write_u32(kMaxPayloadBytes + 1u);
        PGMP_ASSERT_EQ(pipe.endpoint_b.send_bytes(header.bytes().data(), header.size()),
                       static_cast<int>(header.size()));
        host.pump();
        PGMP_ASSERT_EQ(host.state(), SessionStateV3::Closed);
        PGMP_ASSERT_EQ(host.close_reason(), SessionCloseReasonV3::PayloadTooLarge);
        PGMP_ASSERT_EQ(host.last_decode_error(), DecodeError::PayloadTooLarge);
    }

    // Unknown msg type with valid framing is a protocol error.
    {
        BytePipe pipe;
        SessionV3 host(host_config(), &pipe.endpoint_a);
        SessionV3 client(client_config(), &pipe.endpoint_b);
        run_handshake(host, client);
        std::vector<uint8_t> frame;
        const uint8_t payload[1] = {0};
        PGMP_ASSERT(encode_frame(0x01FFu, 5u, payload, 1u, frame));
        PGMP_ASSERT_EQ(pipe.endpoint_b.send_bytes(frame.data(), frame.size()),
                       static_cast<int>(frame.size()));
        host.pump();
        PGMP_ASSERT_EQ(host.state(), SessionStateV3::Closed);
        PGMP_ASSERT_EQ(host.close_reason(), SessionCloseReasonV3::ProtocolError);
    }

    // Local close prevents further sends.
    {
        BytePipe pipe;
        SessionV3 host(host_config(), &pipe.endpoint_a);
        SessionV3 client(client_config(), &pipe.endpoint_b);
        run_handshake(host, client);
        host.close(SessionCloseReasonV3::LocalClose);
        PGMP_ASSERT_EQ(host.state(), SessionStateV3::Closed);
        PGMP_ASSERT_EQ(host.close_reason(), SessionCloseReasonV3::LocalClose);
        PingPongV3 ping;
        PGMP_ASSERT(!host.send(MsgTypeV3::Ping, ping));
    }

    // Send failure closes with TransportError.
    {
        BytePipe pipe;
        SessionV3 host(host_config(), &pipe.endpoint_a);
        SessionV3 client(client_config(), &pipe.endpoint_b);
        run_handshake(host, client);
        pipe.endpoint_a.fail_send = true;
        PingPongV3 ping;
        PGMP_ASSERT(host.send(MsgTypeV3::Ping, ping));
        host.pump();
        PGMP_ASSERT_EQ(host.state(), SessionStateV3::Closed);
        PGMP_ASSERT_EQ(host.close_reason(), SessionCloseReasonV3::TransportError);
    }

    // Peer EOF closes with PeerClosed.
    {
        BytePipe pipe;
        SessionV3 host(host_config(), &pipe.endpoint_a);
        SessionV3 client(client_config(), &pipe.endpoint_b);
        run_handshake(host, client);
        pipe.endpoint_a.fail_recv = true;
        host.pump();
        PGMP_ASSERT_EQ(host.state(), SessionStateV3::Closed);
        PGMP_ASSERT_EQ(host.close_reason(), SessionCloseReasonV3::PeerClosed);
    }
}

uint16_t reserve_free_port() {
    int s = ::socket(AF_INET, SOCK_STREAM, 0);
    PGMP_ASSERT(s >= 0);
    int one = 1;
    (void)setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    PGMP_ASSERT(::bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
    socklen_t len = sizeof(addr);
    PGMP_ASSERT(::getsockname(s, reinterpret_cast<sockaddr*>(&addr), &len) == 0);
    const uint16_t port = ntohs(addr.sin_port);
    ::close(s);
    return port;
}

void test_loopback_tcp_transport() {
    const uint16_t port = reserve_free_port();
    std::string err;
    NativeSocket listen_sock = kInvalidSocket;
    PGMP_ASSERT(bind_and_listen_tcp(port, listen_sock, &err));
    std::atomic<bool> running{true};
    NativeSocket client_sock = connect_tcp("127.0.0.1", port, 2000, running, &err);
    PGMP_ASSERT(client_sock != kInvalidSocket);
    PGMP_ASSERT(wait_readable(listen_sock, 1000) >= 0);
    NativeSocket host_sock = accept_tcp(listen_sock, nullptr, nullptr);
    PGMP_ASSERT(host_sock != kInvalidSocket);
    close_native_socket(listen_sock);

    SocketByteTransport host_transport(host_sock);
    SocketByteTransport client_transport(client_sock);
    SessionV3 host(host_config(), &host_transport);
    SessionV3 client(client_config(), &client_transport);

    uint64_t received_ts = 0;
    host.set_message_callback([&](MsgTypeV3 type, const DecodedFrameV3& frame) {
        if (type != MsgTypeV3::Ping) return;
        PingPongV3 msg;
        if (decode_payload(frame.payload.data(), frame.payload.size(), msg)) {
            received_ts = msg.timestamp_ms;
        }
    });

    PGMP_ASSERT(host.begin());
    PGMP_ASSERT(client.begin());
    uint64_t deadline = now_ms() + 3000;
    while (now_ms() < deadline &&
           (host.state() != SessionStateV3::Active ||
            client.state() != SessionStateV3::Active)) {
        host.pump();
        client.pump();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    PGMP_ASSERT_EQ(host.state(), SessionStateV3::Active);
    PGMP_ASSERT_EQ(client.state(), SessionStateV3::Active);

    PingPongV3 ping;
    ping.timestamp_ms = 0x123456789ull;
    PGMP_ASSERT(client.send(MsgTypeV3::Ping, ping));
    deadline = now_ms() + 3000;
    while (now_ms() < deadline && received_ts != ping.timestamp_ms) {
        host.pump();
        client.pump();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    PGMP_ASSERT_EQ(received_ts, ping.timestamp_ms);

    close_native_socket(host_sock);
    close_native_socket(client_sock);
}

} // namespace

void run_pgmpx_session_tests() {
    test_handshake_success();
    test_reject_v2();
    test_reject_build_mismatch();
    test_reject_missing_capability();
    test_reject_host_not_in_lobby();
    test_resume_token_handoff();
    test_host_issued_resume_token();
    test_snapshot_reassembler();
    test_snapshot_through_session();
    test_ordered_bidirectional_delivery();
    test_request_id_tracker();
    test_close_and_error_reasons();
    test_loopback_tcp_transport();
}
