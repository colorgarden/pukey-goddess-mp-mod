#pragma once

#include "../pgmpx/messages.hpp"
#include "duel_engine.hpp"
#include "duel_hash.hpp"
#include "duel_mode_b.hpp"
#include "duel_rules.hpp"
#include "duel_state.hpp"
#include "fair_profile.hpp"
#include "transition_journal.hpp"

#include <cstdint>
#include <deque>
#include <string>
#include <utility>
#include <vector>

namespace pgmp::pvp {

struct OutboundMsgV3 {
    pgmp::v3::MsgTypeV3 type = pgmp::v3::MsgTypeV3::MatchAbort;
    std::vector<uint8_t> payload;
};

// Host-authoritative match coordinator. Owns the only canonical DuelState and
// DuelEngine instance; clients only ever receive committed events, full-state
// deltas, chunked snapshots, decisions and results.
class MatchAuthority {
public:
    MatchAuthority();

    bool start_match(uint32_t match_id_u32,
                     uint64_t seed,
                     PvpMode mode,
                     const FairProfile& profile);

    TransitionResult handle_decision_response(SeatId seat,
                                              const pgmp::v3::DecisionResponseV3& msg);
    TransitionResult handle_cast_paid_fam_rule(SeatId seat,
                                               const pgmp::v3::CastPaidFamRuleV3& msg);
    TransitionResult handle_intent(const DuelIntent& intent);
    void handle_resync_request(const pgmp::v3::ResyncRequestV3& msg);
    void set_paused(bool paused, uint32_t reason = 0);

    void drain_outbound(std::vector<OutboundMsgV3>& out);

    const DuelState& state() const { return state_; }
    const TransitionJournal& journal() const { return journal_; }
    bool initialized() const { return initialized_; }
    bool paused() const { return paused_; }
    uint32_t match_id() const { return match_id_; }
    uint32_t epoch() const { return epoch_; }
    uint64_t state_hash() const { return compute_duel_hash(state_); }
    uint64_t client_view_hash() const {
        return compute_duel_hash(redact_state_for_seat(state_, SeatId::Client));
    }

private:
    pgmp::v3::Envelope make_env();
    TransitionResult reject(const std::string& reason) const;
    TransitionResult commit(const DuelIntent& intent,
                            uint64_t previous_revision,
                            DuelPhase previous_phase,
                            const TransitionResult& result);

    bool build_decision_request(pgmp::v3::DecisionRequestV3& out);
    bool translate_response(SeatId seat,
                            const pgmp::v3::DecisionResponseV3& msg,
                            DuelIntent& out_intent);
    void emit_events(const std::vector<DuelEvent>& events, uint64_t revision);
    void emit_delta(uint64_t base_revision,
                    const std::vector<uint8_t>& payload,
                    uint64_t new_hash);
    void emit_snapshot();
    void emit_decision_request();
    void emit_match_result();

    template <typename T>
    void enqueue(pgmp::v3::MsgTypeV3 type, const T& msg) {
        std::vector<uint8_t> payload = pgmp::v3::encode_payload(msg);
        if (!payload.empty()) {
            outbound_.push_back(OutboundMsgV3{type, std::move(payload)});
        }
    }

    DuelState state_;
    DefaultEffectExecutor executor_;
    DuelEngine engine_;
    ModeBPolicy mode_b_policy_;
    TransitionJournal journal_;
    std::deque<OutboundMsgV3> outbound_;
    uint32_t match_id_ = 0;
    uint32_t epoch_ = 0;
    uint32_t next_snapshot_id_ = 0;
    uint32_t next_request_id_ = 1;
    bool initialized_ = false;
    bool paused_ = false;
};

} // namespace pgmp::pvp
