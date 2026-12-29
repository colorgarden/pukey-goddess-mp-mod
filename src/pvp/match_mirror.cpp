#include "match_mirror.hpp"

#include <utility>

namespace pgmp::pvp {

namespace {

constexpr uint32_t kResyncNoState = 1;
constexpr uint32_t kResyncBaseRevision = 2;
constexpr uint32_t kResyncDeltaDecode = 3;
constexpr uint32_t kResyncDeltaHash = 4;
constexpr uint32_t kResyncSnapshotDecode = 5;
constexpr uint32_t kResyncSnapshotHash = 6;
constexpr uint32_t kResyncEventGap = 7;

} // namespace

MatchMirror::MatchMirror(SeatId local_seat) : local_seat_(local_seat) {}

pgmp::v3::Envelope MatchMirror::make_env() {
    pgmp::v3::Envelope env;
    env.match_id = match_id_;
    env.epoch = epoch_;
    env.revision = has_state_ ? static_cast<uint32_t>(state_.revision) : 0;
    env.request_id = next_request_id_++;
    env.flags = 0;
    return env;
}

bool MatchMirror::accept_env(const pgmp::v3::Envelope& env) {
    if (match_id_ != 0 && env.match_id != 0 && env.match_id != match_id_) {
        return false;
    }
    if (epoch_ != 0 && env.epoch != 0 && env.epoch != epoch_) {
        return false;
    }
    if (env.match_id != 0) match_id_ = env.match_id;
    if (env.epoch != 0) epoch_ = env.epoch;
    return true;
}

void MatchMirror::sync_pending_from_state() {
    if (state_.pending_decision.active) {
        pending_decision_id_ = state_.pending_decision.decision_id;
        pending_decision_seat_ = state_.pending_decision.seat;
        pending_decision_kind_ = state_.pending_decision.kind;
    } else {
        pending_decision_id_ = 0;
        pending_decision_kind_ = 0;
    }
}

void MatchMirror::queue_resync(uint32_t reason) {
    pgmp::v3::ResyncRequestV3 req;
    req.env = make_env();
    req.last_good_revision = has_state_ ? static_cast<uint32_t>(state_.revision) : 0;
    req.reason = reason;
    enqueue(pgmp::v3::MsgTypeV3::ResyncRequest, req);
}

void MatchMirror::enter_desync(uint32_t reason) {
    needs_resync_ = true;
    if (!resync_requested_) {
        resync_requested_ = true;
        queue_resync(reason);
    }
}

void MatchMirror::emit_state_ack() {
    pgmp::v3::StateAckV3 ack;
    ack.env = make_env();
    ack.acked_revision = static_cast<uint32_t>(state_.revision);
    ack.acked_event_id = static_cast<uint32_t>(state_.last_event_id);
    ack.acked_decision_id =
        state_.pending_decision.active ? state_.pending_decision.decision_id : 0;
    ack.state_hash = wire_state_hash(compute_duel_hash(state_));
    enqueue(pgmp::v3::MsgTypeV3::StateAck, ack);
}

bool MatchMirror::ingest_events(const pgmp::v3::DuelEventsV3& msg) {
    if (!accept_env(msg.env)) return false;
    if (msg.events.empty()) return true;
    if (!has_state_) {
        enter_desync(kResyncNoState);
        return false;
    }
    if (needs_resync_) return false;
    uint64_t expected = last_seen_event_id_ + 1;
    for (const pgmp::v3::DuelEventEntryV3& event : msg.events) {
        if (static_cast<uint64_t>(event.event_id) != expected) {
            enter_desync(kResyncEventGap);
            return false;
        }
        ++expected;
    }
    last_seen_event_id_ = expected - 1;
    return true;
}

bool MatchMirror::ingest_delta(const pgmp::v3::DuelDeltaV3& msg) {
    if (!accept_env(msg.env)) return false;
    if (!has_state_) {
        enter_desync(kResyncNoState);
        return false;
    }
    if (needs_resync_) return false;
    if (static_cast<uint32_t>(state_.revision) != msg.base_revision) {
        enter_desync(kResyncBaseRevision);
        return false;
    }
    DuelState next;
    if (!deserialize_state(msg.payload_bytes.data(), msg.payload_bytes.size(), next)) {
        enter_desync(kResyncDeltaDecode);
        return false;
    }
    if (wire_state_hash(compute_duel_hash(next)) != msg.new_hash) {
        enter_desync(kResyncDeltaHash);
        return false;
    }
    state_ = std::move(next);
    paused_ = state_.paused;
    sync_pending_from_state();
    emit_state_ack();
    return true;
}

bool MatchMirror::ingest_snapshot_begin(const pgmp::v3::SnapshotBeginV3& msg) {
    if (!accept_env(msg.env)) return false;
    snapshot_wire_hash_ = msg.env.request_id;
    if (!reassembler_.begin(msg)) {
        const uint32_t reason = static_cast<uint32_t>(reassembler_.last_reason());
        reassembler_.reset();
        enter_desync(reason);
        return false;
    }
    resync_requested_ = false;
    return true;
}

bool MatchMirror::ingest_snapshot_chunk(const pgmp::v3::SnapshotChunkV3& msg) {
    if (!accept_env(msg.env)) return false;
    if (!reassembler_.chunk(msg)) {
        const uint32_t reason = static_cast<uint32_t>(reassembler_.last_reason());
        reassembler_.reset();
        enter_desync(reason);
        return false;
    }
    return true;
}

bool MatchMirror::ingest_snapshot_end(const pgmp::v3::SnapshotEndV3& msg) {
    if (!accept_env(msg.env)) return false;
    if (!reassembler_.end(msg)) {
        const uint32_t reason = static_cast<uint32_t>(reassembler_.last_reason());
        reassembler_.reset();
        enter_desync(reason);
        return false;
    }
    const std::vector<uint8_t> payload = reassembler_.take_payload();
    DuelState next;
    if (!deserialize_state(payload.data(), payload.size(), next)) {
        reassembler_.reset();
        enter_desync(kResyncSnapshotDecode);
        return false;
    }
    if (wire_state_hash(compute_duel_hash(next)) != snapshot_wire_hash_) {
        reassembler_.reset();
        enter_desync(kResyncSnapshotHash);
        return false;
    }
    state_ = std::move(next);
    has_state_ = true;
    needs_resync_ = false;
    resync_requested_ = false;
    paused_ = state_.paused;
    sync_pending_from_state();
    last_seen_event_id_ = state_.last_event_id;
    emit_state_ack();
    return true;
}

void MatchMirror::ingest_decision_request(const pgmp::v3::DecisionRequestV3& msg) {
    if (!accept_env(msg.env)) return;
    if (msg.decision_id == 0 || msg.seat > 1u) return;
    pending_decision_id_ = msg.decision_id;
    pending_decision_seat_ = static_cast<SeatId>(msg.seat);
    pending_decision_kind_ = msg.kind;
}

void MatchMirror::ingest_pause(const pgmp::v3::PauseV3& msg) {
    if (!accept_env(msg.env)) return;
    paused_ = true;
    if (has_state_) state_.paused = true;
    if (msg.pending_decision_id != 0) pending_decision_id_ = msg.pending_decision_id;
}

void MatchMirror::ingest_resume(const pgmp::v3::ResumeV3& msg) {
    if (!accept_env(msg.env)) return;
    paused_ = false;
    if (has_state_) state_.paused = false;
    if (msg.pending_decision_id == 0) {
        pending_decision_id_ = 0;
        pending_decision_kind_ = 0;
        return;
    }
    pending_decision_id_ = msg.pending_decision_id;
    if (has_state_ && state_.pending_decision.active &&
        state_.pending_decision.decision_id == msg.pending_decision_id) {
        pending_decision_seat_ = state_.pending_decision.seat;
        pending_decision_kind_ = state_.pending_decision.kind;
    }
}

void MatchMirror::ingest_match_result(const pgmp::v3::MatchResultV3& msg) {
    if (!accept_env(msg.env)) return;
    match_result_ = msg;
    match_result_received_ = true;
    pending_decision_id_ = 0;
    pending_decision_kind_ = 0;
}

bool MatchMirror::input_enabled() const {
    if (!has_state_ || paused_ || needs_resync_ || reassembler_.in_progress() ||
        match_result_received_) {
        return false;
    }
    if (state_.outcome != MatchOutcome::Ongoing || state_.phase == DuelPhase::MatchEnd) {
        return false;
    }
    if (pending_decision_id_ == 0 || pending_decision_seat_ != local_seat_) {
        return false;
    }
    if (!state_.pending_decision.active) return false;
    if (state_.pending_decision.decision_id != pending_decision_id_) return false;
    return state_.pending_decision.seat == local_seat_;
}

void MatchMirror::drain_outbound(std::vector<MirrorOutboundMsgV3>& out) {
    out.insert(out.end(), outbound_.begin(), outbound_.end());
    outbound_.clear();
}

} // namespace pgmp::pvp
