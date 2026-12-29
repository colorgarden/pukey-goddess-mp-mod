#pragma once

#include "../pgmpx/messages.hpp"
#include "../pgmpx/session.hpp"
#include "duel_hash.hpp"
#include "duel_state.hpp"
#include "transition_journal.hpp"

#include <cstdint>
#include <deque>
#include <utility>
#include <vector>

namespace pgmp::pvp {

struct MirrorOutboundMsgV3 {
    pgmp::v3::MsgTypeV3 type = pgmp::v3::MsgTypeV3::ResyncRequest;
    std::vector<uint8_t> payload;
};

// Client-side read-only mirror. It never executes rules, rolls RNG or mutates
// state outside host-authored messages. Any mismatch disables input and asks
// the host for a fresh chunked snapshot.
class MatchMirror {
public:
    explicit MatchMirror(SeatId local_seat = SeatId::Client);

    bool ingest_events(const pgmp::v3::DuelEventsV3& msg);
    bool ingest_delta(const pgmp::v3::DuelDeltaV3& msg);
    bool ingest_snapshot_begin(const pgmp::v3::SnapshotBeginV3& msg);
    bool ingest_snapshot_chunk(const pgmp::v3::SnapshotChunkV3& msg);
    bool ingest_snapshot_end(const pgmp::v3::SnapshotEndV3& msg);
    void ingest_decision_request(const pgmp::v3::DecisionRequestV3& msg);
    void ingest_pause(const pgmp::v3::PauseV3& msg);
    void ingest_resume(const pgmp::v3::ResumeV3& msg);
    void ingest_match_result(const pgmp::v3::MatchResultV3& msg);

    void set_local_seat(SeatId seat) { local_seat_ = seat; }
    void request_resync(uint32_t reason) { queue_resync(reason); }
    bool input_enabled() const;
    bool has_state() const { return has_state_; }
    bool needs_resync() const { return needs_resync_; }
    bool paused() const { return paused_; }
    bool match_result_received() const { return match_result_received_; }
    SeatId local_seat() const { return local_seat_; }
    uint64_t revision() const { return state_.revision; }
    uint64_t state_hash() const { return compute_duel_hash(state_); }
    uint32_t pending_decision_id() const { return pending_decision_id_; }
    const DuelState& state() const { return state_; }
    const pgmp::v3::MatchResultV3& match_result() const { return match_result_; }
    void drain_outbound(std::vector<MirrorOutboundMsgV3>& out);

private:
    pgmp::v3::Envelope make_env();
    bool accept_env(const pgmp::v3::Envelope& env);
    void sync_pending_from_state();
    void enter_desync(uint32_t reason);
    void queue_resync(uint32_t reason);
    void emit_state_ack();

    template <typename T>
    void enqueue(pgmp::v3::MsgTypeV3 type, const T& msg) {
        std::vector<uint8_t> payload = pgmp::v3::encode_payload(msg);
        if (!payload.empty()) {
            outbound_.push_back(MirrorOutboundMsgV3{type, std::move(payload)});
        }
    }

    DuelState state_;
    pgmp::v3::SnapshotReassembler reassembler_;
    std::deque<MirrorOutboundMsgV3> outbound_;
    SeatId local_seat_ = SeatId::Client;
    SeatId pending_decision_seat_ = SeatId::Host;
    uint32_t match_id_ = 0;
    uint32_t epoch_ = 0;
    uint32_t next_request_id_ = 1;
    uint32_t snapshot_wire_hash_ = 0;
    uint64_t last_seen_event_id_ = 0;
    uint32_t pending_decision_id_ = 0;
    uint32_t pending_decision_kind_ = 0;
    bool has_state_ = false;
    bool paused_ = false;
    bool needs_resync_ = false;
    bool resync_requested_ = false;
    bool match_result_received_ = false;
    pgmp::v3::MatchResultV3 match_result_;
};

} // namespace pgmp::pvp
