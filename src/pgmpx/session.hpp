#pragma once

#include "messages.hpp"
#include "wire.hpp"
#include "../socket_ops.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <unordered_set>
#include <vector>

namespace pgmp::v3 {

// ============================================================================
// Byte transport abstraction
// ============================================================================

class IByteTransport {
public:
    virtual ~IByteTransport() = default;
    // >0 bytes transferred, 0 would block / no data available, <0 fatal error.
    virtual int send_bytes(const uint8_t* data, size_t len) = 0;
    virtual int recv_bytes(uint8_t* data, size_t len) = 0;
};

// Adapter over a nonblocking TCP socket created by socket_ops.
class SocketByteTransport : public IByteTransport {
public:
    explicit SocketByteTransport(NativeSocket sock) : sock_(sock) {}

    int send_bytes(const uint8_t* data, size_t len) override;
    int recv_bytes(uint8_t* data, size_t len) override;

    NativeSocket socket() const { return sock_; }

private:
    NativeSocket sock_;
};

// ============================================================================
// Snapshot reassembly
// ============================================================================

enum class SnapshotRejectReason : uint8_t {
    None = 0,
    AlreadyInProgress = 1,
    NoActiveSnapshot = 2,
    SnapshotIdMismatch = 3,
    ChunkOutOfRange = 4,
    DuplicateChunk = 5,
    OutOfOrderChunk = 6,
    ChunkTooLarge = 7,
    TooManyChunks = 8,
    TotalTooLarge = 9,
    SizeMismatch = 10,
    MissingChunks = 11,
    HashMismatch = 12,
};

class SnapshotReassembler {
public:
    void reset();

    bool begin(const SnapshotBeginV3& msg);
    bool chunk(const SnapshotChunkV3& msg);
    bool end(const SnapshotEndV3& msg);

    bool in_progress() const { return in_progress_; }
    bool complete() const { return complete_; }
    const std::vector<uint8_t>& payload() const { return payload_; }
    std::vector<uint8_t> take_payload();
    uint32_t snapshot_id() const { return snapshot_id_; }
    uint32_t state_hash() const { return state_hash_; }
    uint32_t chunks_received() const { return chunks_received_; }
    uint32_t chunk_count() const { return chunk_count_; }
    SnapshotRejectReason last_reason() const { return last_reason_; }

private:
    bool fail(SnapshotRejectReason reason);

    bool in_progress_ = false;
    bool complete_ = false;
    uint32_t snapshot_id_ = 0;
    uint32_t total_bytes_ = 0;
    uint32_t chunk_count_ = 0;
    uint32_t chunks_received_ = 0;
    uint32_t state_hash_ = 0;
    std::vector<uint8_t> payload_;
    SnapshotRejectReason last_reason_ = SnapshotRejectReason::None;
};

// ============================================================================
// Duplicate request_id detector (bounded sliding window)
// ============================================================================

class RequestIdTracker {
public:
    explicit RequestIdTracker(size_t window = 256);

    // Returns true for the first observation of request_id, false for repeats.
    bool observe(uint32_t request_id);
    bool seen(uint32_t request_id) const;
    void clear();

private:
    size_t window_;
    std::deque<uint32_t> order_;
    std::unordered_set<uint32_t> seen_;
};

// ============================================================================
// Session
// ============================================================================

enum class SessionStateV3 : uint8_t {
    Idle = 0,
    Handshaking = 1,
    Active = 2,
    Closed = 3,
    Rejected = 4,
};

enum class SessionCloseReasonV3 : uint8_t {
    None = 0,
    LocalClose = 1,
    PeerClosed = 2,
    TransportError = 3,
    DecodeError = 4,
    VersionMismatch = 5,
    CrcMismatch = 6,
    PayloadTooLarge = 7,
    ProtocolError = 8,
    HandshakeRejected = 9,
};

struct SessionConfigV3 {
    RoleV3 role = RoleV3::Client;
    std::string player_name = "Player";
    uint32_t capabilities = kCapRequiredAll;
    uint32_t required_capabilities = kCapRequiredAll;
    uint16_t min_version = kProtocolVersion;
    uint16_t max_version = kProtocolVersion;
    uint32_t game_build = kGameBuildSig;
    uint64_t client_nonce = 0;
    std::array<uint8_t, 16> resume_token{};
    std::array<uint8_t, 16> expected_resume_token{};
    std::array<uint8_t, 16> host_issued_resume_token{};
    uint32_t host_epoch = 1;
    uint32_t session_id = 0;
    std::function<bool(const HelloV3&)> can_accept_client;
};

using MessageCallbackV3 = std::function<void(MsgTypeV3, const DecodedFrameV3&)>;

class SessionV3 {
public:
    explicit SessionV3(SessionConfigV3 config = {}, IByteTransport* transport = nullptr);

    void set_transport(IByteTransport* transport);

    // Client: sends Hello. Host: waits for Hello. Idle -> Handshaking.
    bool begin();

    // Drives transport I/O: flush pending bytes, read available bytes, flush responses.
    void pump();

    bool send_raw(MsgTypeV3 type, const std::vector<uint8_t>& payload);

    template <typename T>
    bool send(MsgTypeV3 type, const T& msg) {
        const std::vector<uint8_t> payload = encode_payload(msg);
        if (payload.empty()) return false;
        return send_raw(type, payload);
    }

    void close(SessionCloseReasonV3 reason = SessionCloseReasonV3::LocalClose);
    void set_message_callback(MessageCallbackV3 cb);

    SessionStateV3 state() const { return state_; }
    SessionCloseReasonV3 close_reason() const { return close_reason_; }
    RejectReasonV3 reject_reason() const { return reject_reason_; }
    DecodeError last_decode_error() const { return last_decode_error_; }
    uint32_t peer_disconnect_reason() const { return peer_disconnect_reason_; }
    uint32_t next_seq() const { return next_seq_; }
    uint32_t last_peer_seq() const { return last_peer_seq_; }
    uint32_t session_id() const { return session_id_; }
    uint32_t host_epoch() const { return host_epoch_; }
    uint8_t assigned_slot() const { return assigned_slot_; }
    uint32_t negotiated_caps() const { return negotiated_caps_; }
    const std::string& peer_name() const { return peer_name_; }
    const std::array<uint8_t, 16>& resume_token() const { return resume_token_; }
    size_t pending_send_bytes() const { return send_buf_.size() - send_offset_; }
    SnapshotReassembler& snapshots() { return snapshots_; }
    const SnapshotReassembler& snapshots() const { return snapshots_; }

private:
    bool enqueue_frame(MsgTypeV3 type, const std::vector<uint8_t>& payload);
    void flush_send();
    void read_transport();
    void handle_frame(const DecodedFrameV3& frame);
    void handle_hello(const DecodedFrameV3& frame);
    void handle_hello_ack(const DecodedFrameV3& frame);
    void accept_hello(const HelloV3& hello);
    void reject_hello(RejectReasonV3 reason);
    void fail(SessionCloseReasonV3 reason, DecodeError decode_error = DecodeError::None);

    SessionConfigV3 config_;
    IByteTransport* transport_ = nullptr;

    SessionStateV3 state_ = SessionStateV3::Idle;
    SessionCloseReasonV3 close_reason_ = SessionCloseReasonV3::None;
    RejectReasonV3 reject_reason_ = RejectReasonV3::None;
    DecodeError last_decode_error_ = DecodeError::None;
    uint32_t peer_disconnect_reason_ = 0;

    StreamDecoderV3 decoder_;
    std::vector<uint8_t> send_buf_;
    size_t send_offset_ = 0;
    uint32_t next_seq_ = 1;
    uint32_t last_peer_seq_ = 0;

    uint32_t session_id_ = 0;
    uint32_t host_epoch_ = 0;
    uint8_t assigned_slot_ = 0;
    uint32_t negotiated_caps_ = 0;
    std::string peer_name_;
    std::array<uint8_t, 16> resume_token_{};

    SnapshotReassembler snapshots_;
    MessageCallbackV3 message_cb_;
};

} // namespace pgmp::v3
