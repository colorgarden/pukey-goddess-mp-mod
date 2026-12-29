#include "session.hpp"

#include <algorithm>
#include <utility>

namespace pgmp::v3 {

namespace {

constexpr size_t kMaxQueuedSendBytes = 1024u * 1024u;

bool token_is_zero(const std::array<uint8_t, 16>& token) {
    uint8_t acc = 0;
    for (uint8_t b : token) acc = static_cast<uint8_t>(acc | b);
    return acc == 0;
}

uint32_t derive_session_id(const HelloV3& hello) {
    Writer w;
    w.write_u64(hello.client_nonce);
    w.write_u32(hello.game_build);
    w.write_string(hello.player_name);
    const uint32_t id = crc32(w.bytes().data(), w.bytes().size());
    return id != 0 ? id : 1u;
}

uint32_t derive_resume_session_id(const std::array<uint8_t, 16>& token) {
    const uint32_t id = crc32(token.data(), token.size());
    return id != 0 ? id : 1u;
}

std::array<uint8_t, 16> derive_resume_token(uint32_t session_id,
                                            uint32_t host_epoch,
                                            uint64_t client_nonce,
                                            const std::string& name,
                                            uint8_t assigned_slot) {
    Writer w;
    w.write_u32(session_id);
    w.write_u32(host_epoch);
    w.write_u64(client_nonce);
    w.write_string(name);
    w.write_u8(assigned_slot);
    std::vector<uint8_t> material = w.bytes();
    std::array<uint8_t, 16> token{};
    for (uint32_t part = 0; part < 4; ++part) {
        std::vector<uint8_t> buf = material;
        buf.push_back(static_cast<uint8_t>(part + 1u));
        const uint32_t h = crc32(buf.data(), buf.size());
        token[part * 4u + 0u] = static_cast<uint8_t>(h & 0xFFu);
        token[part * 4u + 1u] = static_cast<uint8_t>((h >> 8) & 0xFFu);
        token[part * 4u + 2u] = static_cast<uint8_t>((h >> 16) & 0xFFu);
        token[part * 4u + 3u] = static_cast<uint8_t>((h >> 24) & 0xFFu);
    }
    if (token_is_zero(token)) token[0] = 1u;
    return token;
}

SessionCloseReasonV3 close_reason_for_decode(DecodeError error) {
    switch (error) {
        case DecodeError::VersionMismatch:
            return SessionCloseReasonV3::VersionMismatch;
        case DecodeError::CrcMismatch:
            return SessionCloseReasonV3::CrcMismatch;
        case DecodeError::PayloadTooLarge:
            return SessionCloseReasonV3::PayloadTooLarge;
        case DecodeError::None:
        case DecodeError::NeedMoreData:
            return SessionCloseReasonV3::DecodeError;
    }
    return SessionCloseReasonV3::DecodeError;
}

} // namespace

// ============================================================================
// SocketByteTransport
// ============================================================================

int SocketByteTransport::send_bytes(const uint8_t* data, size_t len) {
    if (sock_ == kInvalidSocket || (data == nullptr && len > 0)) return -1;
    if (len == 0) return 0;
    const int n = send_socket(sock_, data, len);
    if (n > 0) return n;
    if (n < 0 && socket_would_block(socket_last_error())) return 0;
    return -1;
}

int SocketByteTransport::recv_bytes(uint8_t* data, size_t len) {
    if (sock_ == kInvalidSocket || (data == nullptr && len > 0)) return -1;
    if (len == 0) return 0;
    const int n = recv_socket(sock_, data, len);
    if (n > 0) return n;
    if (n == 0) return -1; // peer closed
    if (socket_would_block(socket_last_error())) return 0;
    return -1;
}

// ============================================================================
// SnapshotReassembler
// ============================================================================

void SnapshotReassembler::reset() {
    in_progress_ = false;
    complete_ = false;
    snapshot_id_ = 0;
    total_bytes_ = 0;
    chunk_count_ = 0;
    chunks_received_ = 0;
    state_hash_ = 0;
    payload_.clear();
    last_reason_ = SnapshotRejectReason::None;
}

bool SnapshotReassembler::fail(SnapshotRejectReason reason) {
    last_reason_ = reason;
    return false;
}

bool SnapshotReassembler::begin(const SnapshotBeginV3& msg) {
    last_reason_ = SnapshotRejectReason::None;
    if (in_progress_) return fail(SnapshotRejectReason::AlreadyInProgress);
    if (msg.total_bytes > kMaxSnapshotTotalBytes) return fail(SnapshotRejectReason::TotalTooLarge);
    if (msg.chunk_count > kMaxSnapshotTotalBytes) return fail(SnapshotRejectReason::TooManyChunks);
    if (msg.chunk_count > msg.total_bytes) return fail(SnapshotRejectReason::TooManyChunks);
    if (msg.total_bytes > 0 && msg.chunk_count == 0) return fail(SnapshotRejectReason::SizeMismatch);

    complete_ = false;
    in_progress_ = true;
    snapshot_id_ = msg.snapshot_id;
    total_bytes_ = msg.total_bytes;
    chunk_count_ = msg.chunk_count;
    chunks_received_ = 0;
    state_hash_ = msg.state_hash;
    payload_.clear();
    payload_.reserve(msg.total_bytes);
    return true;
}

bool SnapshotReassembler::chunk(const SnapshotChunkV3& msg) {
    last_reason_ = SnapshotRejectReason::None;
    if (!in_progress_) return fail(SnapshotRejectReason::NoActiveSnapshot);
    if (msg.snapshot_id != snapshot_id_) return fail(SnapshotRejectReason::SnapshotIdMismatch);
    if (msg.chunk_index >= chunk_count_) return fail(SnapshotRejectReason::ChunkOutOfRange);
    if (msg.chunk_index < chunks_received_) return fail(SnapshotRejectReason::DuplicateChunk);
    if (msg.chunk_index > chunks_received_) return fail(SnapshotRejectReason::OutOfOrderChunk);
    if (msg.data.size() > kMaxSnapshotChunkBytes) return fail(SnapshotRejectReason::ChunkTooLarge);
    if (msg.data.size() > total_bytes_ - payload_.size()) {
        return fail(SnapshotRejectReason::TotalTooLarge);
    }
    payload_.insert(payload_.end(), msg.data.begin(), msg.data.end());
    ++chunks_received_;
    return true;
}

bool SnapshotReassembler::end(const SnapshotEndV3& msg) {
    last_reason_ = SnapshotRejectReason::None;
    if (!in_progress_) return fail(SnapshotRejectReason::NoActiveSnapshot);
    if (msg.snapshot_id != snapshot_id_) return fail(SnapshotRejectReason::SnapshotIdMismatch);
    if (chunks_received_ != chunk_count_) return fail(SnapshotRejectReason::MissingChunks);
    if (msg.state_hash != state_hash_) return fail(SnapshotRejectReason::HashMismatch);
    if (payload_.size() != total_bytes_) return fail(SnapshotRejectReason::SizeMismatch);
    const uint32_t actual = crc32(payload_.empty() ? nullptr : payload_.data(), payload_.size());
    if (actual != state_hash_) return fail(SnapshotRejectReason::HashMismatch);
    in_progress_ = false;
    complete_ = true;
    return true;
}

std::vector<uint8_t> SnapshotReassembler::take_payload() {
    complete_ = false;
    std::vector<uint8_t> out = std::move(payload_);
    payload_.clear();
    return out;
}

// ============================================================================
// RequestIdTracker
// ============================================================================

RequestIdTracker::RequestIdTracker(size_t window) : window_(window == 0 ? 1 : window) {}

bool RequestIdTracker::observe(uint32_t request_id) {
    if (seen_.count(request_id) != 0) return false;
    seen_.insert(request_id);
    order_.push_back(request_id);
    while (order_.size() > window_) {
        seen_.erase(order_.front());
        order_.pop_front();
    }
    return true;
}

bool RequestIdTracker::seen(uint32_t request_id) const {
    return seen_.count(request_id) != 0;
}

void RequestIdTracker::clear() {
    order_.clear();
    seen_.clear();
}

// ============================================================================
// SessionV3
// ============================================================================

SessionV3::SessionV3(SessionConfigV3 config, IByteTransport* transport)
    : config_(std::move(config)), transport_(transport), resume_token_(config_.resume_token) {
    host_epoch_ = config_.host_epoch;
}

void SessionV3::set_transport(IByteTransport* transport) {
    transport_ = transport;
}

void SessionV3::set_message_callback(MessageCallbackV3 cb) {
    message_cb_ = std::move(cb);
}

bool SessionV3::begin() {
    if (state_ != SessionStateV3::Idle) return false;
    if (config_.role == RoleV3::Host) {
        host_epoch_ = config_.host_epoch;
        state_ = SessionStateV3::Handshaking;
        return true;
    }

    HelloV3 hello;
    hello.min_ver = config_.min_version;
    hello.max_ver = config_.max_version;
    hello.role = RoleV3::Client;
    hello.game_build = config_.game_build;
    hello.capabilities = config_.capabilities;
    hello.player_name = config_.player_name;
    hello.client_nonce = config_.client_nonce;
    hello.resume_token = config_.resume_token;
    const std::vector<uint8_t> payload = encode_payload(hello);
    if (payload.empty()) return false;
    if (!enqueue_frame(MsgTypeV3::Hello, payload)) return false;
    state_ = SessionStateV3::Handshaking;
    return true;
}

bool SessionV3::enqueue_frame(MsgTypeV3 type, const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> frame;
    if (!encode_frame(static_cast<uint16_t>(type), next_seq_, payload.data(),
                      static_cast<uint32_t>(payload.size()), frame)) {
        return false;
    }
    if (send_buf_.size() - send_offset_ + frame.size() > kMaxQueuedSendBytes) {
        return false;
    }
    ++next_seq_;
    if (next_seq_ == 0) next_seq_ = 1;
    send_buf_.insert(send_buf_.end(), frame.begin(), frame.end());
    return true;
}

bool SessionV3::send_raw(MsgTypeV3 type, const std::vector<uint8_t>& payload) {
    if (state_ != SessionStateV3::Active) return false;
    if (!is_valid_msg_type(static_cast<uint16_t>(type))) return false;
    if (payload.size() > kMaxPayloadBytes) return false;
    return enqueue_frame(type, payload);
}

void SessionV3::close(SessionCloseReasonV3 reason) {
    state_ = SessionStateV3::Closed;
    close_reason_ = reason;
    send_buf_.clear();
    send_offset_ = 0;
}

void SessionV3::fail(SessionCloseReasonV3 reason, DecodeError decode_error) {
    if (decode_error != DecodeError::None) last_decode_error_ = decode_error;
    if (state_ == SessionStateV3::Closed) {
        close_reason_ = reason;
        return;
    }
    state_ = SessionStateV3::Closed;
    close_reason_ = reason;
    send_buf_.clear();
    send_offset_ = 0;
}

void SessionV3::flush_send() {
    if (transport_ == nullptr) return;
    while (send_offset_ < send_buf_.size()) {
        const size_t remaining = send_buf_.size() - send_offset_;
        const int n = transport_->send_bytes(send_buf_.data() + send_offset_, remaining);
        if (n > 0) {
            if (static_cast<size_t>(n) > remaining) {
                fail(SessionCloseReasonV3::TransportError);
                return;
            }
            send_offset_ += static_cast<size_t>(n);
        } else if (n == 0) {
            break;
        } else {
            fail(SessionCloseReasonV3::TransportError);
            return;
        }
    }
    if (send_offset_ >= send_buf_.size()) {
        send_buf_.clear();
        send_offset_ = 0;
    } else if (send_offset_ >= 4096u) {
        send_buf_.erase(send_buf_.begin(),
                        send_buf_.begin() + static_cast<std::ptrdiff_t>(send_offset_));
        send_offset_ = 0;
    }
}

void SessionV3::pump() {
    if (transport_ == nullptr || state_ == SessionStateV3::Closed) return;
    flush_send();
    if (state_ == SessionStateV3::Closed) return;
    if (state_ == SessionStateV3::Rejected) return;
    read_transport();
    flush_send();
}

void SessionV3::read_transport() {
    if (transport_ == nullptr) return;
    uint8_t buf[4096];
    for (;;) {
        const int n = transport_->recv_bytes(buf, sizeof(buf));
        if (n > 0) {
            decoder_.feed(buf, static_cast<size_t>(n));
            for (;;) {
                DecodedFrameV3 frame;
                if (decoder_.next(frame)) {
                    handle_frame(frame);
                    if (state_ == SessionStateV3::Closed ||
                        state_ == SessionStateV3::Rejected) {
                        return;
                    }
                } else {
                    const DecodeError err = decoder_.last_error();
                    if (err == DecodeError::NeedMoreData) break;
                    last_decode_error_ = err;
                    fail(close_reason_for_decode(err), err);
                    return;
                }
            }
        } else if (n == 0) {
            break;
        } else {
            fail(SessionCloseReasonV3::PeerClosed);
            return;
        }
    }
}

void SessionV3::handle_frame(const DecodedFrameV3& frame) {
    last_peer_seq_ = frame.seq;

    if (state_ == SessionStateV3::Idle) {
        if (config_.role == RoleV3::Host &&
            frame.msg_type == static_cast<uint16_t>(MsgTypeV3::Hello)) {
            state_ = SessionStateV3::Handshaking;
            handle_hello(frame);
        } else {
            fail(SessionCloseReasonV3::ProtocolError);
        }
        return;
    }

    if (state_ == SessionStateV3::Handshaking) {
        if (config_.role == RoleV3::Host) {
            if (frame.msg_type == static_cast<uint16_t>(MsgTypeV3::Hello)) {
                handle_hello(frame);
            } else {
                fail(SessionCloseReasonV3::ProtocolError);
            }
        } else {
            if (frame.msg_type == static_cast<uint16_t>(MsgTypeV3::HelloAck)) {
                handle_hello_ack(frame);
            } else {
                fail(SessionCloseReasonV3::ProtocolError);
            }
        }
        return;
    }

    if (state_ != SessionStateV3::Active) return;
    if (!is_valid_msg_type(frame.msg_type)) {
        fail(SessionCloseReasonV3::ProtocolError);
        return;
    }

    const auto type = static_cast<MsgTypeV3>(frame.msg_type);
    switch (type) {
        case MsgTypeV3::Hello:
        case MsgTypeV3::HelloAck:
            fail(SessionCloseReasonV3::ProtocolError);
            return;
        case MsgTypeV3::Disconnect: {
            DisconnectV3 msg;
            if (!decode_payload(frame.payload.data(), frame.payload.size(), msg)) {
                fail(SessionCloseReasonV3::ProtocolError);
                return;
            }
            peer_disconnect_reason_ = msg.reason;
            close(SessionCloseReasonV3::PeerClosed);
            return;
        }
        case MsgTypeV3::SnapshotBegin: {
            SnapshotBeginV3 msg;
            if (!decode_payload(frame.payload.data(), frame.payload.size(), msg)) {
                fail(SessionCloseReasonV3::ProtocolError);
                return;
            }
            snapshots_.begin(msg);
            break;
        }
        case MsgTypeV3::SnapshotChunk: {
            SnapshotChunkV3 msg;
            if (!decode_payload(frame.payload.data(), frame.payload.size(), msg)) {
                fail(SessionCloseReasonV3::ProtocolError);
                return;
            }
            snapshots_.chunk(msg);
            break;
        }
        case MsgTypeV3::SnapshotEnd: {
            SnapshotEndV3 msg;
            if (!decode_payload(frame.payload.data(), frame.payload.size(), msg)) {
                fail(SessionCloseReasonV3::ProtocolError);
                return;
            }
            snapshots_.end(msg);
            break;
        }
        default:
            break;
    }

    if (message_cb_) message_cb_(type, frame);
}

void SessionV3::handle_hello(const DecodedFrameV3& frame) {
    HelloV3 hello;
    if (!decode_payload(frame.payload.data(), frame.payload.size(), hello)) {
        fail(SessionCloseReasonV3::ProtocolError);
        return;
    }
    if (hello.role != RoleV3::Client) {
        fail(SessionCloseReasonV3::ProtocolError);
        return;
    }
    if (hello.min_ver > kProtocolVersion || hello.max_ver < kProtocolVersion) {
        reject_hello(RejectReasonV3::VersionMismatch);
        return;
    }
    if (hello.game_build != kGameBuildSig) {
        reject_hello(RejectReasonV3::BuildMismatch);
        return;
    }
    if ((config_.required_capabilities & ~config_.capabilities) != 0 ||
        (hello.capabilities & config_.required_capabilities) !=
            config_.required_capabilities) {
        reject_hello(RejectReasonV3::MissingCapability);
        return;
    }
    if (!token_is_zero(hello.resume_token)) {
        if (token_is_zero(config_.expected_resume_token) ||
            hello.resume_token != config_.expected_resume_token) {
            reject_hello(RejectReasonV3::InvalidResumeToken);
            return;
        }
    }
    if (config_.can_accept_client && !config_.can_accept_client(hello)) {
        reject_hello(RejectReasonV3::HostNotInLobby);
        return;
    }
    accept_hello(hello);
}

void SessionV3::accept_hello(const HelloV3& hello) {
    const bool resuming = !token_is_zero(hello.resume_token);
    if (config_.session_id != 0) {
        session_id_ = config_.session_id;
    } else if (resuming) {
        session_id_ = derive_resume_session_id(hello.resume_token);
    } else {
        session_id_ = derive_session_id(hello);
    }
    host_epoch_ = config_.host_epoch;
    assigned_slot_ = 1;
    negotiated_caps_ = hello.capabilities & config_.capabilities;
    peer_name_ = hello.player_name;
    if (!token_is_zero(config_.host_issued_resume_token)) {
        resume_token_ = config_.host_issued_resume_token;
    } else if (resuming) {
        resume_token_ = hello.resume_token;
    } else {
        resume_token_ = derive_resume_token(session_id_, host_epoch_,
                                            hello.client_nonce, hello.player_name,
                                            assigned_slot_);
    }

    HelloAckV3 ack;
    ack.accepted = true;
    ack.reject_reason = RejectReasonV3::None;
    ack.assigned_slot = assigned_slot_;
    ack.negotiated_caps = negotiated_caps_;
    ack.session_id = session_id_;
    ack.host_epoch = host_epoch_;
    ack.peer_name = config_.player_name;
    ack.resume_token = resume_token_;
    enqueue_frame(MsgTypeV3::HelloAck, encode_payload(ack));
    state_ = SessionStateV3::Active;
}

void SessionV3::reject_hello(RejectReasonV3 reason) {
    reject_reason_ = reason;
    HelloAckV3 ack;
    ack.accepted = false;
    ack.reject_reason = reason;
    ack.assigned_slot = 0;
    ack.negotiated_caps = 0;
    ack.session_id = 0;
    ack.host_epoch = config_.host_epoch;
    ack.peer_name = config_.player_name;
    ack.resume_token.fill(0);
    enqueue_frame(MsgTypeV3::HelloAck, encode_payload(ack));
    state_ = SessionStateV3::Rejected;
    close_reason_ = SessionCloseReasonV3::HandshakeRejected;
}

void SessionV3::handle_hello_ack(const DecodedFrameV3& frame) {
    HelloAckV3 ack;
    if (!decode_payload(frame.payload.data(), frame.payload.size(), ack)) {
        fail(SessionCloseReasonV3::ProtocolError);
        return;
    }
    host_epoch_ = ack.host_epoch;
    if (!ack.accepted) {
        reject_reason_ = ack.reject_reason;
        state_ = SessionStateV3::Rejected;
        close_reason_ = SessionCloseReasonV3::HandshakeRejected;
        return;
    }
    if (ack.reject_reason != RejectReasonV3::None) {
        fail(SessionCloseReasonV3::ProtocolError);
        return;
    }
    session_id_ = ack.session_id;
    assigned_slot_ = ack.assigned_slot;
    negotiated_caps_ = ack.negotiated_caps;
    peer_name_ = ack.peer_name;
    resume_token_ = ack.resume_token;
    config_.resume_token = ack.resume_token;
    state_ = SessionStateV3::Active;
}

} // namespace pgmp::v3
