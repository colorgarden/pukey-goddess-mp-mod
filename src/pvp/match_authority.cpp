// allow: SIZE_OK — cohesive host-authority validation, snapshot framing and commit coordinator
#include "match_authority.hpp"

#include "duel_hash.hpp"

#include <algorithm>
#include <cstddef>

namespace pgmp::pvp {

namespace {

constexpr uint32_t kDecDish = 1;
constexpr uint32_t kDecCard = 2;
constexpr uint32_t kDecGlass = 3;
constexpr uint32_t kDecRule = 4;
constexpr size_t kSnapshotChunkBytes = 256;

pgmp::v3::DecisionOptionV3 make_option(uint32_t id,
                                       DuelIntentKind kind,
                                       int32_t param1,
                                       const char* label) {
    pgmp::v3::DecisionOptionV3 option;
    option.option_id = id;
    option.param0 = static_cast<int32_t>(kind);
    option.param1 = param1;
    option.label = label;
    return option;
}

} // namespace

MatchAuthority::MatchAuthority()
    : engine_(&executor_), mode_b_policy_(&executor_) {}

pgmp::v3::Envelope MatchAuthority::make_env() {
    pgmp::v3::Envelope env;
    env.match_id = match_id_;
    env.epoch = epoch_;
    env.revision = static_cast<uint32_t>(state_.revision);
    env.request_id = next_request_id_++;
    env.flags = 0;
    return env;
}

TransitionResult MatchAuthority::reject(const std::string& reason) const {
    TransitionResult result;
    result.accepted = false;
    result.reject_reason = reason;
    result.new_revision = state_.revision;
    result.state_hash = compute_duel_hash(state_);
    return result;
}

bool MatchAuthority::start_match(uint32_t match_id_u32,
                                 uint64_t seed,
                                 PvpMode mode,
                                 const FairProfile& profile) {
    if (!validate_fair_profile(profile, nullptr)) {
        return false;
    }
    DuelState fresh;
    fresh.match_id = std::to_string(match_id_u32);
    fresh.epoch = 1;
    if (!apply_fair_profile_to_state(profile, mode, fresh)) {
        return false;
    }
    std::vector<DuelEvent> events;
    if (!engine_.start_match(fresh, seed, mode, events)) {
        return false;
    }
    state_ = std::move(fresh);
    match_id_ = match_id_u32;
    epoch_ = 1;
    paused_ = false;
    initialized_ = true;
    outbound_.clear();
    journal_.clear();
    next_snapshot_id_ = 0;
    next_request_id_ = 1;

    std::vector<uint8_t> serialized;
    serialize_state(state_, serialized);
    TransitionJournalEntry entry;
    entry.revision = state_.revision;
    entry.state_hash = compute_duel_hash(state_);
    entry.decision_id = state_.pending_decision.active ? state_.pending_decision.decision_id : 0;
    entry.serialized_delta_bytes = static_cast<uint32_t>(serialized.size());
    entry.events = events;
    journal_.record(entry);

    emit_snapshot();
    if (state_.pending_decision.active) {
        emit_decision_request();
    }
    return true;
}

TransitionResult MatchAuthority::handle_decision_response(
    SeatId seat,
    const pgmp::v3::DecisionResponseV3& msg) {
    if (!initialized_) return reject("match not initialized");
    if (msg.env.match_id != match_id_) return reject("match_id mismatch");
    if (msg.env.epoch != epoch_) return reject("epoch mismatch");
    if (msg.idempotency_key != 0) {
        TransitionResult cached;
        if (journal_.lookup_idempotency(seat, msg.idempotency_key, cached)) {
            return cached;
        }
    }
    if (paused_ || state_.paused) return reject("match is paused");
    if (state_.outcome != MatchOutcome::Ongoing) return reject("match already ended");
    if (!state_.pending_decision.active) return reject("no active pending decision");
    if (state_.pending_decision.seat != seat) return reject("seat does not own pending decision");
    if (msg.decision_id != state_.pending_decision.decision_id) return reject("decision_id mismatch");
    if (static_cast<uint64_t>(msg.env.revision) != state_.revision) {
        return reject("revision mismatch");
    }
    DuelIntent intent;
    if (!translate_response(seat, msg, intent)) {
        return reject("invalid decision option");
    }
    if (state_.mode == PvpMode::ModeB_ClientFam) {
        std::string policy_err;
        if (!mode_b_policy_.validate_intent(state_, intent, &policy_err)) {
            return reject(policy_err.empty() ? "Mode B policy rejected intent" : policy_err);
        }
    }
    return handle_intent(intent);
}

TransitionResult MatchAuthority::handle_cast_paid_fam_rule(
    SeatId seat,
    const pgmp::v3::CastPaidFamRuleV3& msg) {
    if (!initialized_) return reject("match not initialized");
    if (msg.env.match_id != match_id_) return reject("match_id mismatch");
    if (msg.env.epoch != epoch_) return reject("epoch mismatch");
    if (msg.idempotency_key != 0) {
        TransitionResult cached;
        if (journal_.lookup_idempotency(seat, msg.idempotency_key, cached)) {
            return cached;
        }
    }
    if (paused_ || state_.paused) return reject("match is paused");
    if (state_.outcome != MatchOutcome::Ongoing) return reject("match already ended");
    if (static_cast<uint64_t>(msg.env.revision) != state_.revision) {
        return reject("revision mismatch");
    }
    DuelIntent intent;
    intent.seat = seat;
    intent.expected_revision = state_.revision;
    intent.idempotency_key = msg.idempotency_key;
    intent.decision_id = 0;
    intent.kind = DuelIntentKind::CastPaidFamRule;
    intent.arg0 = static_cast<int32_t>(msg.rule_id);
    if (state_.mode == PvpMode::ModeB_ClientFam) {
        std::string policy_err;
        if (!mode_b_policy_.validate_intent(state_, intent, &policy_err)) {
            return reject(policy_err.empty() ? "Mode B policy rejected intent" : policy_err);
        }
    }
    return handle_intent(intent);
}

TransitionResult MatchAuthority::handle_intent(const DuelIntent& intent) {
    if (!initialized_) return reject("match not initialized");
    if (intent.idempotency_key != 0) {
        TransitionResult cached;
        if (journal_.lookup_idempotency(intent.seat, intent.idempotency_key, cached)) {
            return cached;
        }
    }
    if (paused_ || state_.paused) return reject("match is paused");
    if (state_.outcome != MatchOutcome::Ongoing) return reject("match already ended");
    if (intent.decision_id != 0 && state_.pending_decision.active &&
        intent.decision_id != state_.pending_decision.decision_id) {
        return reject("decision_id mismatch");
    }
    if (intent.expected_revision != state_.revision) return reject("revision mismatch");
    if (state_.mode == PvpMode::ModeB_ClientFam) {
        std::string policy_err;
        if (!mode_b_policy_.validate_intent(state_, intent, &policy_err)) {
            return reject(policy_err.empty() ? "Mode B policy rejected intent" : policy_err);
        }
    }

    const uint64_t previous_revision = state_.revision;
    const DuelPhase previous_phase = state_.phase;
    TransitionResult result = engine_.submit_intent(state_, intent);
    if (!result.accepted) {
        return result;
    }
    return commit(intent, previous_revision, previous_phase, result);
}

TransitionResult MatchAuthority::commit(const DuelIntent& intent,
                                        uint64_t previous_revision,
                                        DuelPhase previous_phase,
                                        const TransitionResult& result) {
    std::vector<uint8_t> serialized;
    serialize_state(state_, serialized);
    TransitionJournalEntry entry;
    entry.revision = result.new_revision;
    entry.state_hash = result.state_hash;
    entry.decision_id = state_.pending_decision.active ? state_.pending_decision.decision_id : 0;
    entry.serialized_delta_bytes = static_cast<uint32_t>(serialized.size());
    entry.events = result.events;
    journal_.record(entry);
    if (intent.idempotency_key != 0) {
        journal_.remember_idempotency(intent.seat, intent.idempotency_key, result);
    }

    emit_events(result.events, result.new_revision);
    const DuelState client_state = redact_state_for_seat(state_, SeatId::Client);
    std::vector<uint8_t> client_bytes;
    serialize_state(client_state, client_bytes);
    emit_delta(previous_revision, client_bytes, compute_duel_hash(client_state));
    if (state_.phase != previous_phase) {
        emit_snapshot();
    }
    if (state_.outcome != MatchOutcome::Ongoing || state_.phase == DuelPhase::MatchEnd) {
        emit_match_result();
    } else if (state_.pending_decision.active) {
        emit_decision_request();
    }
    return result;
}

bool MatchAuthority::build_decision_request(pgmp::v3::DecisionRequestV3& out) {
    if (!state_.pending_decision.active) {
        return false;
    }
    const PendingDecision& pending = state_.pending_decision;
    pgmp::v3::DecisionRequestV3 request;
    request.env = make_env();
    request.decision_id = pending.decision_id;
    request.seat = static_cast<uint8_t>(pending.seat);
    request.kind = pending.kind;
    request.context_hash = static_cast<uint32_t>(pending.context_hash);

    if (pending.kind == kDecDish) {
        request.options.push_back(make_option(0, DuelIntentKind::AcceptDish, 0, "accept"));
        request.options.push_back(make_option(1, DuelIntentKind::RerollDish, 0, "reroll"));
    } else if (pending.kind == kDecCard) {
        request.options.push_back(make_option(0, DuelIntentKind::PassCardPhase, 0, "pass"));
        const SeatState& seat = state_.seats[static_cast<size_t>(pending.seat)];
        for (const CardInstance& card : seat.hand) {
            if (card.instance_id == 0) continue;
            request.options.push_back(make_option(card.instance_id,
                                                  DuelIntentKind::PlayCard,
                                                  static_cast<int32_t>(card.instance_id),
                                                  "play"));
        }
    } else if (pending.kind == kDecGlass) {
        for (uint32_t slot : pending.option_ids) {
            if (slot > 2u) continue;
            request.options.push_back(make_option(slot,
                                                  DuelIntentKind::CommitGlassPick,
                                                  static_cast<int32_t>(slot),
                                                  "pick"));
        }
    } else if (pending.kind == kDecRule) {
        request.options.push_back(make_option(0, DuelIntentKind::AcceptRuleProposal, 0, "accept"));
        request.options.push_back(make_option(1, DuelIntentKind::RerollRuleProposal, 0, "reroll"));
    } else {
        return false;
    }
    if (request.options.empty()) {
        return false;
    }
    out = std::move(request);
    return true;
}

bool MatchAuthority::translate_response(SeatId seat,
                                        const pgmp::v3::DecisionResponseV3& msg,
                                        DuelIntent& out_intent) {
    pgmp::v3::DecisionRequestV3 request;
    if (!build_decision_request(request)) {
        return false;
    }
    const pgmp::v3::DecisionOptionV3* chosen = nullptr;
    for (const pgmp::v3::DecisionOptionV3& option : request.options) {
        if (option.option_id == msg.selected_option_id) {
            chosen = &option;
            break;
        }
    }
    if (chosen == nullptr || chosen->param0 < 0 ||
        chosen->param0 > static_cast<int32_t>(DuelIntentKind::AbortMatch)) {
        return false;
    }
    out_intent = DuelIntent{};
    out_intent.seat = seat;
    out_intent.expected_revision = state_.revision;
    out_intent.idempotency_key = msg.idempotency_key;
    out_intent.decision_id = msg.decision_id;
    out_intent.kind = static_cast<DuelIntentKind>(chosen->param0);
    out_intent.arg0 = chosen->param1;
    out_intent.arg1 = msg.param1;
    out_intent.arg2 = msg.param2;
    return true;
}

void MatchAuthority::emit_events(const std::vector<DuelEvent>& events, uint64_t revision) {
    pgmp::v3::DuelEventsV3 msg;
    msg.env = make_env();
    msg.env.revision = static_cast<uint32_t>(revision);
    msg.events.reserve(events.size());
    for (const DuelEvent& event : events) {
        pgmp::v3::DuelEventEntryV3 entry;
        entry.event_id = static_cast<uint32_t>(event.event_id);
        entry.kind = event.kind;
        entry.actor_seat = static_cast<uint8_t>(event.actor_seat);
        entry.target_seat = static_cast<uint8_t>(event.target_seat);
        entry.arg0 = static_cast<int32_t>(event.arg0);
        entry.arg1 = static_cast<int32_t>(event.arg1);
        entry.arg2 = static_cast<int32_t>(event.arg2);
        msg.events.push_back(entry);
    }
    enqueue(pgmp::v3::MsgTypeV3::DuelEvents, msg);
}

void MatchAuthority::emit_delta(uint64_t base_revision,
                                const std::vector<uint8_t>& payload,
                                uint64_t new_hash) {
    pgmp::v3::DuelDeltaV3 msg;
    msg.env = make_env();
    msg.base_revision = static_cast<uint32_t>(base_revision);
    msg.new_hash = wire_state_hash(new_hash);
    msg.payload_bytes = payload;
    enqueue(pgmp::v3::MsgTypeV3::DuelDelta, msg);
}

void MatchAuthority::emit_snapshot() {
    const DuelState client_state = redact_state_for_seat(state_, SeatId::Client);
    std::vector<uint8_t> bytes;
    serialize_state(client_state, bytes);
    const uint32_t wire_hash = wire_state_hash(compute_duel_hash(client_state));
    const uint32_t snapshot_id = ++next_snapshot_id_;
    const uint32_t total_bytes = static_cast<uint32_t>(bytes.size());
    const uint32_t chunk_count =
        total_bytes == 0 ? 0u
                         : static_cast<uint32_t>((total_bytes + kSnapshotChunkBytes - 1u) /
                                                 kSnapshotChunkBytes);
    const uint32_t payload_crc = pgmp::v3::crc32(bytes.data(), bytes.size());

    pgmp::v3::Envelope env;
    env.match_id = match_id_;
    env.epoch = epoch_;
    env.revision = static_cast<uint32_t>(state_.revision);
    // Snapshot envelopes carry the truncated duel hash in request_id; the
    // reassembler's state_hash remains the payload CRC32.
    env.request_id = wire_hash;
    env.flags = 0;

    pgmp::v3::SnapshotBeginV3 begin;
    begin.env = env;
    begin.snapshot_id = snapshot_id;
    begin.total_bytes = total_bytes;
    begin.chunk_count = chunk_count;
    begin.state_hash = payload_crc;
    enqueue(pgmp::v3::MsgTypeV3::SnapshotBegin, begin);

    for (uint32_t i = 0; i < chunk_count; ++i) {
        const size_t start = static_cast<size_t>(i) * kSnapshotChunkBytes;
        const size_t len = std::min(kSnapshotChunkBytes, bytes.size() - start);
        pgmp::v3::SnapshotChunkV3 chunk;
        chunk.env = env;
        chunk.snapshot_id = snapshot_id;
        chunk.chunk_index = i;
        chunk.data.assign(bytes.begin() + static_cast<std::ptrdiff_t>(start),
                          bytes.begin() + static_cast<std::ptrdiff_t>(start + len));
        enqueue(pgmp::v3::MsgTypeV3::SnapshotChunk, chunk);
    }

    pgmp::v3::SnapshotEndV3 end;
    end.env = env;
    end.snapshot_id = snapshot_id;
    end.state_hash = payload_crc;
    enqueue(pgmp::v3::MsgTypeV3::SnapshotEnd, end);
}

void MatchAuthority::emit_decision_request() {
    pgmp::v3::DecisionRequestV3 request;
    if (!build_decision_request(request)) {
        return;
    }
    enqueue(pgmp::v3::MsgTypeV3::DecisionRequest, request);
}

void MatchAuthority::emit_match_result() {
    pgmp::v3::MatchResultV3 msg;
    msg.env = make_env();
    switch (state_.outcome) {
        case MatchOutcome::HostWin:
            msg.winner_seat = pgmp::v3::WinnerSeatV3::Host;
            break;
        case MatchOutcome::ClientWin:
            msg.winner_seat = pgmp::v3::WinnerSeatV3::Client;
            break;
        case MatchOutcome::Ongoing:
        case MatchOutcome::Draw:
        case MatchOutcome::Aborted:
            msg.winner_seat = pgmp::v3::WinnerSeatV3::Draw;
            break;
    }
    msg.host_alcohol = state_.seats[0].drinker.alcohol_current;
    msg.client_alcohol = state_.seats[1].drinker.alcohol_current;
    msg.host_busted = state_.seats[0].drinker.busted;
    msg.client_busted = state_.seats[1].drinker.busted;
    msg.overkill = state_.seats[0].drinker.overkill || state_.seats[1].drinker.overkill;
    enqueue(pgmp::v3::MsgTypeV3::MatchResult, msg);
}

void MatchAuthority::handle_resync_request(const pgmp::v3::ResyncRequestV3& msg) {
    if (!initialized_) return;
    if (msg.env.match_id != match_id_ || msg.env.epoch != epoch_) return;
    emit_snapshot();
    if (state_.pending_decision.active) {
        emit_decision_request();
    }
}

void MatchAuthority::set_paused(bool paused, uint32_t reason) {
    if (!initialized_ || state_.outcome != MatchOutcome::Ongoing) return;
    if (paused_ == paused) return;
    paused_ = paused;
    state_.paused = paused;
    const uint32_t pending_id =
        state_.pending_decision.active ? state_.pending_decision.decision_id : 0;
    if (paused_) {
        pgmp::v3::PauseV3 msg;
        msg.env = make_env();
        msg.reason = reason;
        msg.pending_decision_id = pending_id;
        enqueue(pgmp::v3::MsgTypeV3::Pause, msg);
    } else {
        pgmp::v3::ResumeV3 msg;
        msg.env = make_env();
        msg.resumed_revision = static_cast<uint32_t>(state_.revision);
        msg.pending_decision_id = pending_id;
        enqueue(pgmp::v3::MsgTypeV3::Resume, msg);
    }
}

void MatchAuthority::drain_outbound(std::vector<OutboundMsgV3>& out) {
    out.insert(out.end(), outbound_.begin(), outbound_.end());
    outbound_.clear();
}

} // namespace pgmp::pvp
