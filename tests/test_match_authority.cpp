// allow: SIZE_OK — adversarial integration tests for T8 authority and mirror
#include "test_support.hpp"

#include "../src/pgmpx/messages.hpp"
#include "../src/pgmpx/session.hpp"
#include "../src/pvp/fair_profile.hpp"
#include "../src/pvp/match_authority.hpp"
#include "../src/pvp/match_mirror.hpp"
#include "../src/pvp/transition_journal.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

namespace {

using namespace pgmp::v3;
using namespace pgmp::pvp;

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
        if (len == 0) return 0;
        out_->push(data, len);
        return static_cast<int>(len);
    }
    int recv_bytes(uint8_t* data, size_t len) override {
        return static_cast<int>(in_->pop(data, len));
    }

private:
    Channel* out_;
    Channel* in_;
};

struct BytePipe {
    BytePipe() : endpoint_a(&a_to_b, &b_to_a), endpoint_b(&b_to_a, &a_to_b) {}
    Channel a_to_b;
    Channel b_to_a;
    PipeEndpoint endpoint_a;
    PipeEndpoint endpoint_b;
};

FairProfile test_profile(int32_t alcohol_max = 30) {
    FairProfile profile = make_default_fair_profile();
    profile.alcohol_max = alcohol_max;
    profile.starting_coins = 500;
    profile.fam_starting_coins = 500;
    return profile;
}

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
    cfg.client_nonce = 0x1122334455667788ull;
    return cfg;
}

void handshake(SessionV3& host, SessionV3& client) {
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
    PGMP_ASSERT_EQ(host.state(), SessionStateV3::Active);
    PGMP_ASSERT_EQ(client.state(), SessionStateV3::Active);
}

void pump_until_idle(SessionV3& host, SessionV3& client, BytePipe& pipe) {
    for (int i = 0; i < 4000; ++i) {
        host.pump();
        client.pump();
        if (host.pending_send_bytes() == 0 && client.pending_send_bytes() == 0 &&
            pipe.a_to_b.size() == 0 && pipe.b_to_a.size() == 0) {
            return;
        }
    }
    PGMP_ASSERT(false);
}

uint32_t default_option(const DuelState& state) {
    if (state.pending_decision.kind == 3u && !state.pending_decision.option_ids.empty()) {
        return state.pending_decision.option_ids.front();
    }
    return 0u;
}

DuelIntentKind host_kind_for(uint32_t kind) {
    switch (kind) {
        case 1u:
            return DuelIntentKind::AcceptDish;
        case 2u:
            return DuelIntentKind::PassCardPhase;
        case 3u:
            return DuelIntentKind::CommitGlassPick;
        case 4u:
            return DuelIntentKind::AcceptRuleProposal;
        default:
            return DuelIntentKind::PassCardPhase;
    }
}

DecisionResponseV3 make_response(const MatchAuthority& auth,
                                 uint32_t revision,
                                 uint32_t decision_id,
                                 uint32_t option_id,
                                 uint32_t idempotency_key) {
    DecisionResponseV3 resp;
    resp.env.match_id = auth.match_id();
    resp.env.epoch = auth.epoch();
    resp.env.revision = revision;
    resp.decision_id = decision_id;
    resp.selected_option_id = option_id;
    resp.idempotency_key = idempotency_key;
    return resp;
}

TransitionResult send_response(MatchAuthority& auth, uint32_t option_id, uint32_t key) {
    const DuelState& state = auth.state();
    return auth.handle_decision_response(
        state.pending_decision.seat,
        make_response(auth, static_cast<uint32_t>(state.revision),
                      state.pending_decision.decision_id, option_id, key));
}

bool feed_message(MatchMirror& mirror, const OutboundMsgV3& msg) {
    switch (msg.type) {
        case MsgTypeV3::DuelEvents: {
            DuelEventsV3 m;
            return decode_payload(msg.payload.data(), msg.payload.size(), m) &&
                   mirror.ingest_events(m);
        }
        case MsgTypeV3::DuelDelta: {
            DuelDeltaV3 m;
            return decode_payload(msg.payload.data(), msg.payload.size(), m) &&
                   mirror.ingest_delta(m);
        }
        case MsgTypeV3::SnapshotBegin: {
            SnapshotBeginV3 m;
            return decode_payload(msg.payload.data(), msg.payload.size(), m) &&
                   mirror.ingest_snapshot_begin(m);
        }
        case MsgTypeV3::SnapshotChunk: {
            SnapshotChunkV3 m;
            return decode_payload(msg.payload.data(), msg.payload.size(), m) &&
                   mirror.ingest_snapshot_chunk(m);
        }
        case MsgTypeV3::SnapshotEnd: {
            SnapshotEndV3 m;
            return decode_payload(msg.payload.data(), msg.payload.size(), m) &&
                   mirror.ingest_snapshot_end(m);
        }
        case MsgTypeV3::DecisionRequest: {
            DecisionRequestV3 m;
            if (!decode_payload(msg.payload.data(), msg.payload.size(), m)) return false;
            mirror.ingest_decision_request(m);
            return true;
        }
        case MsgTypeV3::Pause: {
            PauseV3 m;
            if (!decode_payload(msg.payload.data(), msg.payload.size(), m)) return false;
            mirror.ingest_pause(m);
            return true;
        }
        case MsgTypeV3::Resume: {
            ResumeV3 m;
            if (!decode_payload(msg.payload.data(), msg.payload.size(), m)) return false;
            mirror.ingest_resume(m);
            return true;
        }
        case MsgTypeV3::MatchResult: {
            MatchResultV3 m;
            if (!decode_payload(msg.payload.data(), msg.payload.size(), m)) return false;
            mirror.ingest_match_result(m);
            return true;
        }
        default:
            return true;
    }
}

void deliver_all(MatchMirror& mirror, const std::vector<OutboundMsgV3>& msgs) {
    for (const OutboundMsgV3& msg : msgs) {
        (void)feed_message(mirror, msg);
    }
}

bool has_type(const std::vector<MirrorOutboundMsgV3>& msgs, MsgTypeV3 type) {
    for (const MirrorOutboundMsgV3& msg : msgs) {
        if (msg.type == type) return true;
    }
    return false;
}

void test_transition_journal_bounds() {
    TransitionJournal journal(3, 2);
    for (uint64_t rev = 1; rev <= 5; ++rev) {
        TransitionJournalEntry entry;
        entry.revision = rev;
        entry.state_hash = rev * 100u;
        journal.record(entry);
    }
    PGMP_ASSERT_EQ(journal.size(), 3u);
    PGMP_ASSERT(journal.find_by_revision(1) == nullptr);
    PGMP_ASSERT(journal.find_by_revision(2) == nullptr);
    PGMP_ASSERT(journal.find_by_revision(3) != nullptr);
    PGMP_ASSERT(journal.latest() != nullptr);
    PGMP_ASSERT_EQ(journal.latest()->revision, 5u);

    TransitionResult result;
    result.accepted = true;
    result.new_revision = 9;
    result.state_hash = 999;
    result.events.push_back(DuelEvent{});
    journal.remember_idempotency(SeatId::Client, 11, result);
    journal.remember_idempotency(SeatId::Client, 12, result);
    journal.remember_idempotency(SeatId::Host, 13, result);
    PGMP_ASSERT_EQ(journal.idempotency_size(), 2u);
    TransitionResult out;
    PGMP_ASSERT(!journal.lookup_idempotency(SeatId::Client, 11, out));
    PGMP_ASSERT(journal.lookup_idempotency(SeatId::Client, 12, out));
    PGMP_ASSERT(out.accepted);
    PGMP_ASSERT_EQ(out.new_revision, 9u);
    PGMP_ASSERT_EQ(out.events.size(), 1u);
    PGMP_ASSERT(!journal.lookup_idempotency(SeatId::Client, 13, out));
    PGMP_ASSERT(journal.lookup_idempotency(SeatId::Host, 13, out));
}

void test_full_round_over_session() {
    BytePipe pipe;
    SessionV3 host(host_config(), &pipe.endpoint_a);
    SessionV3 client(client_config(), &pipe.endpoint_b);
    handshake(host, client);

    MatchAuthority authority;
    MatchMirror mirror(SeatId::Client);

    client.set_message_callback([&](MsgTypeV3 type, const DecodedFrameV3& frame) {
        OutboundMsgV3 msg;
        msg.type = type;
        msg.payload = frame.payload;
        (void)feed_message(mirror, msg);
        std::vector<MirrorOutboundMsgV3> out;
        mirror.drain_outbound(out);
        for (const MirrorOutboundMsgV3& m : out) {
            (void)client.send_raw(m.type, m.payload);
        }
    });
    host.set_message_callback([&](MsgTypeV3 type, const DecodedFrameV3& frame) {
        if (type == MsgTypeV3::DecisionResponse) {
            DecisionResponseV3 resp;
            if (decode_payload(frame.payload.data(), frame.payload.size(), resp)) {
                (void)authority.handle_decision_response(SeatId::Client, resp);
            }
            std::vector<OutboundMsgV3> out;
            authority.drain_outbound(out);
            for (const OutboundMsgV3& m : out) {
                (void)host.send_raw(m.type, m.payload);
            }
        }
    });

    PGMP_ASSERT(authority.start_match(101u, 0x123456789ABCDEFull,
                                      PvpMode::ModeA_Symmetric, test_profile(30)));
    std::vector<OutboundMsgV3> initial;
    authority.drain_outbound(initial);
    PGMP_ASSERT(initial.size() >= 4u);
    PGMP_ASSERT_EQ(initial.front().type, MsgTypeV3::SnapshotBegin);
    PGMP_ASSERT_EQ(initial.back().type, MsgTypeV3::DecisionRequest);
    bool saw_chunk = false;
    bool saw_end = false;
    for (const OutboundMsgV3& msg : initial) {
        if (msg.type == MsgTypeV3::SnapshotChunk) saw_chunk = true;
        if (msg.type == MsgTypeV3::SnapshotEnd) saw_end = true;
        PGMP_ASSERT(host.send_raw(msg.type, msg.payload));
    }
    PGMP_ASSERT(saw_chunk && saw_end);
    pump_until_idle(host, client, pipe);
    PGMP_ASSERT(mirror.has_state());
    PGMP_ASSERT(!mirror.needs_resync());
    PGMP_ASSERT_EQ(mirror.state_hash(), authority.client_view_hash());
    PGMP_ASSERT_EQ(mirror.revision(), authority.state().revision);

    uint32_t client_key = 1000u;
    uint32_t host_key = 2000u;
    int client_responses = 0;
    int host_intents = 0;
    for (int step = 0; step < 60; ++step) {
        PGMP_ASSERT_EQ(mirror.state_hash(), authority.client_view_hash());
        if (authority.state().round_number >= 2u) break;
        PGMP_ASSERT_EQ(authority.state().outcome, MatchOutcome::Ongoing);
        PGMP_ASSERT(authority.state().pending_decision.active);
        const PendingDecision pending = authority.state().pending_decision;
        if (pending.seat == SeatId::Client) {
            PGMP_ASSERT(mirror.input_enabled());
            DecisionResponseV3 resp = make_response(
                authority, static_cast<uint32_t>(mirror.revision()), pending.decision_id,
                default_option(mirror.state()), ++client_key);
            PGMP_ASSERT(client.send_raw(MsgTypeV3::DecisionResponse, encode_payload(resp)));
            ++client_responses;
        } else {
            PGMP_ASSERT(!mirror.input_enabled());
            DuelIntent intent;
            intent.seat = SeatId::Host;
            intent.expected_revision = authority.state().revision;
            intent.idempotency_key = ++host_key;
            intent.decision_id = pending.decision_id;
            intent.kind = host_kind_for(pending.kind);
            intent.arg0 = intent.kind == DuelIntentKind::CommitGlassPick
                              ? static_cast<int32_t>(default_option(authority.state()))
                              : 0;
            TransitionResult result = authority.handle_intent(intent);
            PGMP_ASSERT(result.accepted);
            std::vector<OutboundMsgV3> out;
            authority.drain_outbound(out);
            for (const OutboundMsgV3& msg : out) {
                PGMP_ASSERT(host.send_raw(msg.type, msg.payload));
            }
            ++host_intents;
        }
        pump_until_idle(host, client, pipe);
        PGMP_ASSERT_EQ(mirror.revision(), authority.state().revision);
        PGMP_ASSERT_EQ(mirror.state_hash(), authority.client_view_hash());
        PGMP_ASSERT(!mirror.needs_resync());
    }
    PGMP_ASSERT(authority.state().round_number >= 2u);
    PGMP_ASSERT(client_responses > 0);
    PGMP_ASSERT(host_intents > 0);

    DuelIntent abort;
    abort.seat = SeatId::Host;
    abort.expected_revision = authority.state().revision;
    abort.kind = DuelIntentKind::AbortMatch;
    abort.arg0 = 1;
    abort.idempotency_key = ++host_key;
    TransitionResult abort_result = authority.handle_intent(abort);
    PGMP_ASSERT(abort_result.accepted);
    std::vector<OutboundMsgV3> abort_msgs;
    authority.drain_outbound(abort_msgs);
    for (const OutboundMsgV3& msg : abort_msgs) {
        PGMP_ASSERT(host.send_raw(msg.type, msg.payload));
    }
    pump_until_idle(host, client, pipe);
    PGMP_ASSERT(mirror.match_result_received());
    PGMP_ASSERT(!mirror.input_enabled());
    PGMP_ASSERT_EQ(mirror.match_result().winner_seat, WinnerSeatV3::Draw);
    PGMP_ASSERT_EQ(mirror.state_hash(), authority.client_view_hash());
    PGMP_ASSERT_EQ(authority.state().outcome, MatchOutcome::Aborted);
}

void test_authority_validation_and_idempotency() {
    MatchAuthority authority;
    PGMP_ASSERT(authority.start_match(77u, 0xCAFEBABEull,
                                      PvpMode::ModeA_Symmetric, test_profile(30)));
    std::vector<OutboundMsgV3> initial;
    authority.drain_outbound(initial);
    const uint64_t hash0 = authority.state_hash();
    const SeatId seat = authority.state().pending_decision.seat;
    const SeatId bad_seat = other_seat(seat);
    const uint32_t decision_id = authority.state().pending_decision.decision_id;
    const uint32_t revision = static_cast<uint32_t>(authority.state().revision);
    const size_t journal0 = authority.journal().size();

    TransitionResult stale = authority.handle_decision_response(
        seat, make_response(authority, revision - 1u, decision_id, 0, 1));
    PGMP_ASSERT(!stale.accepted);
    PGMP_ASSERT(stale.reject_reason.find("revision") != std::string::npos);
    PGMP_ASSERT_EQ(authority.state_hash(), hash0);

    DecisionResponseV3 wrong_match =
        make_response(authority, revision, decision_id, 0, 2);
    wrong_match.env.match_id += 1u;
    PGMP_ASSERT(!authority.handle_decision_response(seat, wrong_match).accepted);

    DecisionResponseV3 wrong_epoch =
        make_response(authority, revision, decision_id, 0, 3);
    wrong_epoch.env.epoch += 1u;
    PGMP_ASSERT(!authority.handle_decision_response(seat, wrong_epoch).accepted);

    TransitionResult wrong_seat = authority.handle_decision_response(
        bad_seat, make_response(authority, revision, decision_id, 0, 4));
    PGMP_ASSERT(!wrong_seat.accepted);
    PGMP_ASSERT(wrong_seat.reject_reason.find("seat") != std::string::npos);
    PGMP_ASSERT_EQ(authority.state_hash(), hash0);

    TransitionResult wrong_decision = authority.handle_decision_response(
        seat, make_response(authority, revision, decision_id + 1u, 0, 5));
    PGMP_ASSERT(!wrong_decision.accepted);
    PGMP_ASSERT(wrong_decision.reject_reason.find("decision_id") != std::string::npos);
    PGMP_ASSERT_EQ(authority.state_hash(), hash0);

    std::vector<OutboundMsgV3> empty;
    authority.drain_outbound(empty);
    PGMP_ASSERT(empty.empty());

    const uint32_t key = 0xABC001u;
    DecisionResponseV3 valid =
        make_response(authority, revision, decision_id, 0, key);
    TransitionResult accepted = authority.handle_decision_response(seat, valid);
    PGMP_ASSERT(accepted.accepted);
    const uint64_t hash1 = authority.state_hash();
    const uint64_t revision1 = authority.state().revision;
    const size_t journal1 = authority.journal().size();
    PGMP_ASSERT_EQ(journal1, journal0 + 1u);
    std::vector<OutboundMsgV3> out1;
    authority.drain_outbound(out1);
    PGMP_ASSERT(!out1.empty());

    TransitionResult duplicate = authority.handle_decision_response(seat, valid);
    PGMP_ASSERT(duplicate.accepted);
    PGMP_ASSERT_EQ(duplicate.new_revision, accepted.new_revision);
    PGMP_ASSERT_EQ(duplicate.state_hash, accepted.state_hash);
    PGMP_ASSERT_EQ(authority.state_hash(), hash1);
    PGMP_ASSERT_EQ(authority.state().revision, revision1);
    PGMP_ASSERT_EQ(authority.journal().size(), journal1);
    std::vector<OutboundMsgV3> duplicate_out;
    authority.drain_outbound(duplicate_out);
    PGMP_ASSERT(duplicate_out.empty());

    const uint32_t active_decision = authority.state().pending_decision.decision_id;
    const SeatId active_seat = authority.state().pending_decision.seat;
    const uint32_t active_revision = static_cast<uint32_t>(authority.state().revision);
    authority.set_paused(true, 42);
    std::vector<OutboundMsgV3> pause_out;
    authority.drain_outbound(pause_out);
    PGMP_ASSERT_EQ(pause_out.size(), 1u);
    PGMP_ASSERT_EQ(pause_out.front().type, MsgTypeV3::Pause);
    const uint64_t paused_hash = authority.state_hash();
    TransitionResult while_paused = authority.handle_decision_response(
        active_seat, make_response(authority, active_revision, active_decision, 0, 0xABC002u));
    PGMP_ASSERT(!while_paused.accepted);
    PGMP_ASSERT(while_paused.reject_reason.find("paused") != std::string::npos);
    PGMP_ASSERT_EQ(authority.state_hash(), paused_hash);

    DuelIntent local_intent;
    local_intent.seat = active_seat;
    local_intent.expected_revision = authority.state().revision;
    local_intent.decision_id = active_decision;
    local_intent.kind = host_kind_for(authority.state().pending_decision.kind);
    local_intent.idempotency_key = 0xABC003u;
    TransitionResult local_paused = authority.handle_intent(local_intent);
    PGMP_ASSERT(!local_paused.accepted);
    PGMP_ASSERT(local_paused.reject_reason.find("paused") != std::string::npos);

    authority.set_paused(false, 0);
    std::vector<OutboundMsgV3> resume_out;
    authority.drain_outbound(resume_out);
    PGMP_ASSERT_EQ(resume_out.size(), 1u);
    PGMP_ASSERT_EQ(resume_out.front().type, MsgTypeV3::Resume);
    PGMP_ASSERT_EQ(authority.state_hash(), hash1);

    TransitionResult resumed = authority.handle_decision_response(
        active_seat,
        make_response(authority, active_revision, active_decision,
                      default_option(authority.state()), 0xABC004u));
    PGMP_ASSERT(resumed.accepted);
}

void test_mirror_resync_and_snapshot_integrity() {
    MatchAuthority authority;
    MatchMirror mirror(SeatId::Client);
    PGMP_ASSERT(authority.start_match(202u, 0x5EEDull,
                                      PvpMode::ModeA_Symmetric, test_profile(60)));
    std::vector<OutboundMsgV3> initial;
    authority.drain_outbound(initial);
    deliver_all(mirror, initial);
    PGMP_ASSERT(mirror.has_state());
    PGMP_ASSERT_EQ(mirror.state_hash(), authority.client_view_hash());
    PGMP_ASSERT(!mirror.needs_resync());
    PGMP_ASSERT_EQ(authority.state().pending_decision.kind, 1u);

    TransitionResult r1 = send_response(authority, 1u, 0x5001u);
    PGMP_ASSERT(r1.accepted);
    std::vector<OutboundMsgV3> msgs1;
    authority.drain_outbound(msgs1);
    bool saw_delta = false;
    bool saw_snapshot = false;
    for (const OutboundMsgV3& msg : msgs1) {
        if (msg.type == MsgTypeV3::DuelDelta) saw_delta = true;
        if (msg.type == MsgTypeV3::SnapshotBegin) saw_snapshot = true;
    }
    PGMP_ASSERT(saw_delta && !saw_snapshot);
    for (const OutboundMsgV3& msg : msgs1) {
        if (msg.type != MsgTypeV3::DuelDelta) (void)feed_message(mirror, msg);
    }
    PGMP_ASSERT_EQ(mirror.revision(), 1u);

    TransitionResult r2 = send_response(authority, 0u, 0x5002u);
    PGMP_ASSERT(r2.accepted);
    std::vector<OutboundMsgV3> msgs2;
    authority.drain_outbound(msgs2);
    const OutboundMsgV3* delta2 = nullptr;
    for (const OutboundMsgV3& msg : msgs2) {
        if (msg.type == MsgTypeV3::DuelDelta) delta2 = &msg;
    }
    PGMP_ASSERT(delta2 != nullptr);
    DuelDeltaV3 decoded_delta;
    PGMP_ASSERT(decode_payload(delta2->payload.data(), delta2->payload.size(), decoded_delta));
    PGMP_ASSERT(!mirror.ingest_delta(decoded_delta));
    PGMP_ASSERT(mirror.needs_resync());
    PGMP_ASSERT(!mirror.input_enabled());

    std::vector<MirrorOutboundMsgV3> mout;
    mirror.drain_outbound(mout);
    PGMP_ASSERT(has_type(mout, MsgTypeV3::ResyncRequest));
    ResyncRequestV3 request;
    bool decoded_request = false;
    for (const MirrorOutboundMsgV3& msg : mout) {
        if (msg.type == MsgTypeV3::ResyncRequest &&
            decode_payload(msg.payload.data(), msg.payload.size(), request)) {
            decoded_request = true;
        }
    }
    PGMP_ASSERT(decoded_request);

    authority.handle_resync_request(request);
    std::vector<OutboundMsgV3> resync_msgs;
    authority.drain_outbound(resync_msgs);
    bool begin = false;
    bool chunk = false;
    bool end = false;
    bool decision = false;
    for (const OutboundMsgV3& msg : resync_msgs) {
        if (msg.type == MsgTypeV3::SnapshotBegin) begin = true;
        if (msg.type == MsgTypeV3::SnapshotChunk) chunk = true;
        if (msg.type == MsgTypeV3::SnapshotEnd) end = true;
        if (msg.type == MsgTypeV3::DecisionRequest) decision = true;
    }
    PGMP_ASSERT(begin && chunk && end && decision);
    for (const OutboundMsgV3& msg : resync_msgs) {
        PGMP_ASSERT(feed_message(mirror, msg));
    }
    PGMP_ASSERT(!mirror.needs_resync());
    PGMP_ASSERT_EQ(mirror.revision(), authority.state().revision);
    PGMP_ASSERT_EQ(mirror.state_hash(), authority.client_view_hash());

    std::vector<MirrorOutboundMsgV3> ack_out;
    mirror.drain_outbound(ack_out);
    bool got_ack = false;
    for (const MirrorOutboundMsgV3& msg : ack_out) {
        StateAckV3 ack;
        if (msg.type == MsgTypeV3::StateAck &&
            decode_payload(msg.payload.data(), msg.payload.size(), ack)) {
            got_ack = true;
            PGMP_ASSERT_EQ(ack.acked_revision, static_cast<uint32_t>(authority.state().revision));
            PGMP_ASSERT_EQ(ack.state_hash, wire_state_hash(authority.client_view_hash()));
        }
    }
    PGMP_ASSERT(got_ack);
}

void test_snapshot_corruption_and_chunk_order() {
    MatchAuthority authority;
    PGMP_ASSERT(authority.start_match(303u, 9ull, PvpMode::ModeA_Symmetric,
                                      test_profile(60)));
    std::vector<OutboundMsgV3> initial;
    authority.drain_outbound(initial);
    SnapshotBeginV3 begin;
    SnapshotEndV3 end;
    std::vector<SnapshotChunkV3> chunks;
    bool got_begin = false;
    bool got_end = false;
    for (const OutboundMsgV3& msg : initial) {
        if (msg.type == MsgTypeV3::SnapshotBegin) {
            got_begin = decode_payload(msg.payload.data(), msg.payload.size(), begin);
        } else if (msg.type == MsgTypeV3::SnapshotChunk) {
            SnapshotChunkV3 chunk;
            PGMP_ASSERT(decode_payload(msg.payload.data(), msg.payload.size(), chunk));
            chunks.push_back(chunk);
        } else if (msg.type == MsgTypeV3::SnapshotEnd) {
            got_end = decode_payload(msg.payload.data(), msg.payload.size(), end);
        }
    }
    PGMP_ASSERT(got_begin && got_end);
    PGMP_ASSERT(chunks.size() >= 2u);

    MatchMirror corrupt_mirror(SeatId::Client);
    std::vector<SnapshotChunkV3> bad_chunks = chunks;
    PGMP_ASSERT(!bad_chunks.front().data.empty());
    bad_chunks.front().data[0] ^= 0xFFu;
    PGMP_ASSERT(corrupt_mirror.ingest_snapshot_begin(begin));
    for (const SnapshotChunkV3& chunk : bad_chunks) {
        PGMP_ASSERT(corrupt_mirror.ingest_snapshot_chunk(chunk));
    }
    PGMP_ASSERT(!corrupt_mirror.ingest_snapshot_end(end));
    PGMP_ASSERT(!corrupt_mirror.has_state());
    PGMP_ASSERT(corrupt_mirror.needs_resync());
    std::vector<MirrorOutboundMsgV3> out;
    corrupt_mirror.drain_outbound(out);
    PGMP_ASSERT(has_type(out, MsgTypeV3::ResyncRequest));

    MatchMirror order_mirror(SeatId::Client);
    PGMP_ASSERT(order_mirror.ingest_snapshot_begin(begin));
    PGMP_ASSERT(!order_mirror.ingest_snapshot_chunk(chunks[1]));
    PGMP_ASSERT(!order_mirror.has_state());
    PGMP_ASSERT(order_mirror.needs_resync());
    out.clear();
    order_mirror.drain_outbound(out);
    PGMP_ASSERT(has_type(out, MsgTypeV3::ResyncRequest));

    PGMP_ASSERT(order_mirror.ingest_snapshot_begin(begin));
    for (const SnapshotChunkV3& chunk : chunks) {
        PGMP_ASSERT(order_mirror.ingest_snapshot_chunk(chunk));
    }
    PGMP_ASSERT(order_mirror.ingest_snapshot_end(end));
    PGMP_ASSERT(order_mirror.has_state());
    PGMP_ASSERT(!order_mirror.needs_resync());
    PGMP_ASSERT_EQ(order_mirror.state_hash(), authority.client_view_hash());
}

void test_lost_event_triggers_resync() {
    MatchAuthority authority;
    MatchMirror mirror(SeatId::Client);
    PGMP_ASSERT(authority.start_match(404u, 0xBEEFull, PvpMode::ModeA_Symmetric,
                                      test_profile(60)));
    std::vector<OutboundMsgV3> initial;
    authority.drain_outbound(initial);
    deliver_all(mirror, initial);
    PGMP_ASSERT_EQ(mirror.state_hash(), authority.client_view_hash());
    const uint64_t last_seen_before = mirror.state().last_event_id;

    TransitionResult r1 = send_response(authority, 1u, 0x6001u);
    PGMP_ASSERT(r1.accepted);
    std::vector<OutboundMsgV3> msgs1;
    authority.drain_outbound(msgs1);
    for (const OutboundMsgV3& msg : msgs1) {
        if (msg.type == MsgTypeV3::DuelDelta) {
            DuelDeltaV3 delta;
            PGMP_ASSERT(decode_payload(msg.payload.data(), msg.payload.size(), delta));
            PGMP_ASSERT(mirror.ingest_delta(delta));
        }
    }
    PGMP_ASSERT_EQ(mirror.state_hash(), authority.client_view_hash());
    PGMP_ASSERT_EQ(mirror.state().last_event_id > last_seen_before, true);

    TransitionResult r2 = send_response(authority, 1u, 0x6002u);
    PGMP_ASSERT(r2.accepted);
    std::vector<OutboundMsgV3> msgs2;
    authority.drain_outbound(msgs2);
    DuelEventsV3 events2;
    bool have_events = false;
    for (const OutboundMsgV3& msg : msgs2) {
        if (msg.type == MsgTypeV3::DuelEvents) {
            have_events = decode_payload(msg.payload.data(), msg.payload.size(), events2);
        }
    }
    PGMP_ASSERT(have_events && !events2.events.empty());
    PGMP_ASSERT(!mirror.ingest_events(events2));
    PGMP_ASSERT(mirror.needs_resync());
    PGMP_ASSERT(!mirror.input_enabled());
    std::vector<MirrorOutboundMsgV3> out;
    mirror.drain_outbound(out);
    PGMP_ASSERT(has_type(out, MsgTypeV3::ResyncRequest));
}

void test_redact_state_for_seat_direct() {
    MatchAuthority authority;
    PGMP_ASSERT(authority.start_match(909u, 0xBEEFCAFEull, PvpMode::ModeA_Symmetric,
                                      test_profile(60)));
    std::vector<OutboundMsgV3> initial;
    authority.drain_outbound(initial);

    DuelState base = authority.state();
    CardInstance liver;
    liver.instance_id = 9001u;
    liver.card_id = 101u;
    liver.rank = 2u;
    liver.remaining_turns = 2u;
    CardInstance baddrunk;
    baddrunk.instance_id = 9002u;
    baddrunk.card_id = 201u;
    baddrunk.rank = 3u;
    baddrunk.remaining_turns = 2u;
    base.seats[0].hand.push_back(liver);
    base.seats[0].hand.push_back(baddrunk);
    PGMP_ASSERT(validate_invariants(base));
    const DuelState original = base;

    const DuelState redacted = redact_state_for_seat(base, SeatId::Client);
    PGMP_ASSERT(validate_invariants(redacted));
    PGMP_ASSERT_EQ(redacted.seats[0].hand.size(), original.seats[0].hand.size());
    bool saw_non_status = false;
    for (size_t i = 0; i < original.seats[0].hand.size(); ++i) {
        const CardInstance& before = original.seats[0].hand[i];
        const CardInstance& after = redacted.seats[0].hand[i];
        PGMP_ASSERT_EQ(after.instance_id, before.instance_id);
        if (before.card_id == 101u || before.card_id == 201u) {
            PGMP_ASSERT_EQ(after.card_id, before.card_id);
            PGMP_ASSERT_EQ(after.rank, before.rank);
            PGMP_ASSERT_EQ(after.remaining_turns, before.remaining_turns);
            PGMP_ASSERT_EQ(after.face_down, before.face_down);
            PGMP_ASSERT_EQ(after.sealed, before.sealed);
        } else {
            saw_non_status = true;
            PGMP_ASSERT_EQ(after.card_id, 1u);
            PGMP_ASSERT_EQ(after.rank, static_cast<uint8_t>(1u));
            PGMP_ASSERT(after.face_down);
            PGMP_ASSERT(!after.sealed);
            PGMP_ASSERT_EQ(after.remaining_turns, static_cast<uint8_t>(0u));
        }
    }
    PGMP_ASSERT(saw_non_status);
    PGMP_ASSERT_EQ(redacted.seats[1].hand.size(), original.seats[1].hand.size());
    for (size_t i = 0; i < original.seats[1].hand.size(); ++i) {
        PGMP_ASSERT_EQ(redacted.seats[1].hand[i].instance_id,
                       original.seats[1].hand[i].instance_id);
        PGMP_ASSERT_EQ(redacted.seats[1].hand[i].card_id,
                       original.seats[1].hand[i].card_id);
        PGMP_ASSERT_EQ(redacted.seats[1].hand[i].rank, original.seats[1].hand[i].rank);
        PGMP_ASSERT_EQ(redacted.seats[1].hand[i].face_down,
                       original.seats[1].hand[i].face_down);
        PGMP_ASSERT_EQ(redacted.seats[1].hand[i].sealed, original.seats[1].hand[i].sealed);
    }

    DuelState masked = base;
    masked.phase = DuelPhase::GlassCommitFirst;
    masked.board[0].drink_id = 10u;
    masked.board[0].base_alcohol = 1;
    masked.board[0].final_alcohol = 1;
    masked.board[0].multiplier = 1;
    masked.board[0].opened_by_mask = 0u;
    masked.board[1].drink_id = 20u;
    masked.board[1].base_alcohol = 5;
    masked.board[1].final_alcohol = 5;
    masked.board[1].multiplier = 1;
    masked.board[1].opened_by_mask =
        static_cast<uint8_t>(1u << static_cast<unsigned>(SeatId::Client));
    masked.board[2].drink_id = 30u;
    masked.board[2].base_alcohol = -3;
    masked.board[2].final_alcohol = -3;
    masked.board[2].multiplier = 1;
    masked.board[2].opened_by_mask = 0u;
    masked.glass_commit_seat0 = 2;
    masked.glass_commit_seat1 = 0;
    PGMP_ASSERT(validate_invariants(masked));

    const DuelState client_view = redact_state_for_seat(masked, SeatId::Client);
    PGMP_ASSERT(validate_invariants(client_view));
    PGMP_ASSERT_EQ(client_view.board[0].drink_id, 0u);
    PGMP_ASSERT_EQ(client_view.board[0].base_alcohol, static_cast<int16_t>(0));
    PGMP_ASSERT_EQ(client_view.board[0].final_alcohol, static_cast<int16_t>(0));
    PGMP_ASSERT_EQ(client_view.board[1].drink_id, 20u);
    PGMP_ASSERT_EQ(client_view.board[1].base_alcohol, static_cast<int16_t>(5));
    PGMP_ASSERT_EQ(client_view.board[1].final_alcohol, static_cast<int16_t>(5));
    PGMP_ASSERT_EQ(client_view.board[2].drink_id, 0u);
    PGMP_ASSERT_EQ(client_view.glass_commit_seat0, static_cast<int8_t>(-1));
    PGMP_ASSERT_EQ(client_view.glass_commit_seat1, static_cast<int8_t>(0));

    const DuelState host_view = redact_state_for_seat(masked, SeatId::Host);
    PGMP_ASSERT(validate_invariants(host_view));
    PGMP_ASSERT_EQ(host_view.board[0].drink_id, 0u);
    PGMP_ASSERT_EQ(host_view.board[1].drink_id, 0u);
    PGMP_ASSERT_EQ(host_view.board[2].drink_id, 0u);
    PGMP_ASSERT_EQ(host_view.glass_commit_seat0, static_cast<int8_t>(2));
    PGMP_ASSERT_EQ(host_view.glass_commit_seat1, static_cast<int8_t>(-1));

    DuelState revealed = masked;
    revealed.phase = DuelPhase::GlassReveal;
    const DuelState revealed_view = redact_state_for_seat(revealed, SeatId::Client);
    PGMP_ASSERT(validate_invariants(revealed_view));
    PGMP_ASSERT_EQ(revealed_view.board[0].drink_id, 10u);
    PGMP_ASSERT_EQ(revealed_view.board[2].drink_id, 30u);
    PGMP_ASSERT_EQ(revealed_view.glass_commit_seat0, static_cast<int8_t>(2));
    PGMP_ASSERT_EQ(revealed_view.glass_commit_seat1, static_cast<int8_t>(0));
}

void test_wire_redaction_and_secret_glass_commit() {
    MatchAuthority authority;
    std::vector<OutboundMsgV3> initial;
    bool found = false;
    for (uint64_t seed = 0x2000ull; seed < 0x2100ull; ++seed) {
        if (!authority.start_match(950u, seed, PvpMode::ModeA_Symmetric, test_profile(60))) {
            continue;
        }
        initial.clear();
        authority.drain_outbound(initial);
        if (authority.state().first_seat == SeatId::Host) {
            found = true;
            break;
        }
    }
    PGMP_ASSERT(found);

    const uint32_t expected_wire_hash = wire_state_hash(authority.client_view_hash());
    bool saw_snapshot_begin = false;
    for (const OutboundMsgV3& msg : initial) {
        if (msg.type == MsgTypeV3::SnapshotBegin) {
            SnapshotBeginV3 begin;
            PGMP_ASSERT(decode_payload(msg.payload.data(), msg.payload.size(), begin));
            PGMP_ASSERT_EQ(begin.env.request_id, expected_wire_hash);
            saw_snapshot_begin = true;
        }
    }
    PGMP_ASSERT(saw_snapshot_begin);

    MatchMirror mirror(SeatId::Client);
    for (const OutboundMsgV3& msg : initial) {
        PGMP_ASSERT(feed_message(mirror, msg));
    }
    std::vector<MirrorOutboundMsgV3> mirror_out;
    mirror.drain_outbound(mirror_out);
    PGMP_ASSERT(mirror.has_state());
    PGMP_ASSERT_EQ(mirror.state_hash(), authority.client_view_hash());
    PGMP_ASSERT(mirror.state_hash() != authority.state_hash());
    const DuelState& canonical_initial = authority.state();
    const DuelState& mirror_initial = mirror.state();
    PGMP_ASSERT_EQ(mirror_initial.seats[0].hand.size(),
                   canonical_initial.seats[0].hand.size());
    bool saw_non_status = false;
    for (size_t i = 0; i < canonical_initial.seats[0].hand.size(); ++i) {
        const CardInstance& before = canonical_initial.seats[0].hand[i];
        const CardInstance& after = mirror_initial.seats[0].hand[i];
        PGMP_ASSERT_EQ(after.instance_id, before.instance_id);
        if (before.card_id != 101u && before.card_id != 201u) {
            saw_non_status = true;
            PGMP_ASSERT_EQ(after.card_id, 1u);
            PGMP_ASSERT_EQ(after.rank, static_cast<uint8_t>(1u));
            PGMP_ASSERT(after.face_down);
            PGMP_ASSERT(!after.sealed);
        }
    }
    PGMP_ASSERT(saw_non_status);

    uint32_t key = 0x9000u;
    auto respond_pending = [&](uint32_t option_id,
                               std::vector<OutboundMsgV3>* captured) {
        const DuelState& st = authority.state();
        PGMP_ASSERT(st.pending_decision.active);
        DecisionResponseV3 resp = make_response(
            authority, static_cast<uint32_t>(st.revision),
            st.pending_decision.decision_id, option_id, ++key);
        TransitionResult result =
            authority.handle_decision_response(st.pending_decision.seat, resp);
        if (!result.accepted) {
            return result;
        }
        std::vector<OutboundMsgV3> out;
        authority.drain_outbound(out);
        if (captured != nullptr) {
            *captured = out;
        }
        for (const OutboundMsgV3& msg : out) {
            PGMP_ASSERT(feed_message(mirror, msg));
        }
        std::vector<MirrorOutboundMsgV3> ack_out;
        mirror.drain_outbound(ack_out);
        PGMP_ASSERT_EQ(mirror.state_hash(), authority.client_view_hash());
        return result;
    };

    PGMP_ASSERT(respond_pending(0u, nullptr).accepted);
    PGMP_ASSERT(respond_pending(0u, nullptr).accepted);
    PGMP_ASSERT(respond_pending(0u, nullptr).accepted);
    PGMP_ASSERT_EQ(authority.state().phase, DuelPhase::GlassCommitFirst);
    PGMP_ASSERT_EQ(authority.state().pending_decision.seat, SeatId::Host);
    const uint32_t host_glass_option = authority.state().pending_decision.option_ids.front();
    std::vector<OutboundMsgV3> commit_out;
    TransitionResult commit_result = respond_pending(host_glass_option, &commit_out);
    PGMP_ASSERT(commit_result.accepted);
    PGMP_ASSERT_EQ(authority.state().phase, DuelPhase::GlassCommitSecond);
    PGMP_ASSERT_EQ(authority.state().glass_commit_seat0,
                   static_cast<int8_t>(host_glass_option));
    PGMP_ASSERT_EQ(mirror.state().phase, DuelPhase::GlassCommitSecond);
    PGMP_ASSERT_EQ(mirror.state().glass_commit_seat0, static_cast<int8_t>(-1));
    for (size_t i = 0; i < mirror.state().board.size(); ++i) {
        PGMP_ASSERT_EQ(authority.state().board[i].drink_id != 0u, true);
        PGMP_ASSERT_EQ(mirror.state().board[i].drink_id, 0u);
    }
    bool saw_redacted_delta = false;
    for (const OutboundMsgV3& msg : commit_out) {
        if (msg.type != MsgTypeV3::DuelDelta) continue;
        DuelDeltaV3 delta;
        PGMP_ASSERT(decode_payload(msg.payload.data(), msg.payload.size(), delta));
        PGMP_ASSERT_EQ(delta.new_hash, wire_state_hash(authority.client_view_hash()));
        DuelState wire_state;
        PGMP_ASSERT(deserialize_state(delta.payload_bytes.data(),
                                      delta.payload_bytes.size(), wire_state));
        PGMP_ASSERT(validate_invariants(wire_state));
        PGMP_ASSERT_EQ(wire_state.glass_commit_seat0, static_cast<int8_t>(-1));
        saw_redacted_delta = true;
    }
    PGMP_ASSERT(saw_redacted_delta);

    const uint32_t client_glass_option = authority.state().pending_decision.option_ids.front();
    PGMP_ASSERT(respond_pending(client_glass_option, nullptr).accepted);
    PGMP_ASSERT_EQ(mirror.state().phase, authority.state().phase);
    PGMP_ASSERT_EQ(mirror.state().round_number, authority.state().round_number);
    PGMP_ASSERT_EQ(mirror.state().glass_commit_seat0,
                   authority.state().glass_commit_seat0);
    PGMP_ASSERT_EQ(mirror.state_hash(), authority.client_view_hash());
}

void test_remote_client_targeted_cards_over_wire() {
    FairProfile profile = make_default_fair_profile();
    profile.alcohol_max = 99;
    profile.starting_coins = 500;
    profile.fam_starting_coins = 500;
    profile.unlocked_drink_ids = {50u};
    profile.unlocked_card_ids = {1u, 2u, 3u};
    profile.base_hand_limit = 10;
    profile.initial_hand_count = 5;

    MatchAuthority authority;
    PGMP_ASSERT(authority.start_match(1201u, 0x123456789ull, PvpMode::ModeA_Symmetric,
                                      profile));
    std::vector<OutboundMsgV3> initial;
    authority.drain_outbound(initial);
    MatchMirror mirror(SeatId::Client);
    for (const OutboundMsgV3& msg : initial) {
        PGMP_ASSERT(feed_message(mirror, msg));
    }
    std::vector<MirrorOutboundMsgV3> mirror_out;
    mirror.drain_outbound(mirror_out);
    PGMP_ASSERT_EQ(mirror.state_hash(), authority.client_view_hash());

    uint32_t key = 0xA000u;
    auto deliver = [&]() {
        std::vector<OutboundMsgV3> out;
        authority.drain_outbound(out);
        for (const OutboundMsgV3& msg : out) {
            PGMP_ASSERT(feed_message(mirror, msg));
        }
        std::vector<MirrorOutboundMsgV3> ack_out;
        mirror.drain_outbound(ack_out);
        PGMP_ASSERT_EQ(mirror.state_hash(), authority.client_view_hash());
    };
    auto respond_pending = [&](uint32_t option_id, int32_t param1, int32_t param2) {
        const DuelState& st = authority.state();
        PGMP_ASSERT(st.pending_decision.active);
        DecisionResponseV3 resp = make_response(
            authority, static_cast<uint32_t>(st.revision),
            st.pending_decision.decision_id, option_id, ++key);
        resp.param0 = 0;
        resp.param1 = param1;
        resp.param2 = param2;
        const std::vector<uint8_t> bytes = encode_payload(resp);
        PGMP_ASSERT(!bytes.empty());
        DecisionResponseV3 wire;
        PGMP_ASSERT(decode_payload(bytes.data(), bytes.size(), wire));
        TransitionResult result =
            authority.handle_decision_response(st.pending_decision.seat, wire);
        if (result.accepted) {
            deliver();
        }
        return result;
    };

    bool reached = false;
    for (int step = 0; step < 200; ++step) {
        const DuelState& st = authority.state();
        PGMP_ASSERT_EQ(st.outcome, MatchOutcome::Ongoing);
        if (st.round_number >= 3u &&
            (st.phase == DuelPhase::CardPhaseFirst ||
             st.phase == DuelPhase::CardPhaseSecond) &&
            st.pending_decision.active && st.pending_decision.seat == SeatId::Client) {
            bool has_check = false;
            bool has_heaven = false;
            for (const CardInstance& card : st.seats[1].hand) {
                if (card.sealed) continue;
                if (card.card_id == 1u) has_check = true;
                if (card.card_id == 8u) has_heaven = true;
            }
            if (has_check && has_heaven && st.seats[1].drinker.alcohol_current >= 2) {
                reached = true;
                break;
            }
        }
        PGMP_ASSERT(st.pending_decision.active);
        uint32_t option = 0u;
        if (st.pending_decision.kind == 3u &&
            !st.pending_decision.option_ids.empty()) {
            option = st.pending_decision.option_ids.front();
        }
        PGMP_ASSERT(respond_pending(option, -1, 0).accepted);
    }
    PGMP_ASSERT(reached);

    const DuelState& target_state = authority.state();
    uint32_t check_instance = 0u;
    uint32_t heaven_instance = 0u;
    for (const CardInstance& card : target_state.seats[1].hand) {
        if (card.sealed) continue;
        if (card.card_id == 1u && check_instance == 0u) check_instance = card.instance_id;
        if (card.card_id == 8u && heaven_instance == 0u) heaven_instance = card.instance_id;
    }
    PGMP_ASSERT(check_instance != 0u);
    PGMP_ASSERT(heaven_instance != 0u);

    int check_target = -1;
    for (size_t i = 0; i < target_state.board.size(); ++i) {
        const GlassState& glass = target_state.board[i];
        const uint8_t client_bit = static_cast<uint8_t>(1u << static_cast<unsigned>(SeatId::Client));
        if (glass.drink_id != 0u && !glass.destroyed &&
            (glass.opened_by_mask & client_bit) == 0u) {
            check_target = static_cast<int>(i);
            break;
        }
    }
    PGMP_ASSERT(check_target >= 0);

    TransitionResult check_result = respond_pending(check_instance, check_target, 0);
    PGMP_ASSERT(check_result.accepted);
    const uint8_t client_bit = static_cast<uint8_t>(1u << static_cast<unsigned>(SeatId::Client));
    PGMP_ASSERT((authority.state().board[static_cast<size_t>(check_target)].opened_by_mask &
                 client_bit) != 0u);
    const uint32_t opened_drink =
        authority.state().board[static_cast<size_t>(check_target)].drink_id;
    PGMP_ASSERT(opened_drink != 0u);
    PGMP_ASSERT_EQ(mirror.state().board[static_cast<size_t>(check_target)].drink_id,
                   opened_drink);
    for (size_t i = 0; i < authority.state().board.size(); ++i) {
        if (static_cast<int>(i) == check_target) continue;
        PGMP_ASSERT_EQ(authority.state().board[i].opened_by_mask & client_bit, 0u);
        PGMP_ASSERT_EQ(mirror.state().board[i].drink_id, 0u);
    }

    int hell_target = -1;
    for (size_t i = 0; i < authority.state().board.size(); ++i) {
        const GlassState& glass = authority.state().board[i];
        if (static_cast<int>(i) == check_target) continue;
        if (glass.drink_id != 0u && !glass.destroyed) {
            hell_target = static_cast<int>(i);
            break;
        }
    }
    PGMP_ASSERT(hell_target >= 0);
    PGMP_ASSERT_EQ(authority.state().pending_decision.seat, SeatId::Client);
    TransitionResult hell_result = respond_pending(heaven_instance, hell_target, 1);
    PGMP_ASSERT(hell_result.accepted);
    PGMP_ASSERT_EQ(authority.state().board[static_cast<size_t>(hell_target)].drink_id, 40u);
    PGMP_ASSERT_EQ(authority.state().board[static_cast<size_t>(hell_target)].base_alcohol,
                   static_cast<int16_t>(9));
    PGMP_ASSERT_EQ(authority.state().board[static_cast<size_t>(hell_target)].final_alcohol,
                   static_cast<int16_t>(9));
    PGMP_ASSERT_EQ(mirror.state().board[static_cast<size_t>(hell_target)].drink_id, 0u);
    PGMP_ASSERT_EQ(mirror.state().board[static_cast<size_t>(hell_target)].base_alcohol,
                   static_cast<int16_t>(0));
    PGMP_ASSERT_EQ(mirror.state().board[static_cast<size_t>(hell_target)].final_alcohol,
                   static_cast<int16_t>(0));
    PGMP_ASSERT_EQ(mirror.state_hash(), authority.client_view_hash());
}

void test_mode_b_policy_and_paid_fam_rule_wire() {
    MatchAuthority authority;
    FairProfile profile = test_profile(60);
    bool found = false;
    for (uint64_t seed = 1ull; seed < 200ull; ++seed) {
        if (!authority.start_match(1301u, seed, PvpMode::ModeB_ClientFam, profile)) {
            continue;
        }
        std::vector<OutboundMsgV3> out;
        authority.drain_outbound(out);
        if (authority.state().first_seat == SeatId::Client) {
            found = true;
            break;
        }
    }
    PGMP_ASSERT(found);
    PGMP_ASSERT_EQ(authority.state().phase, DuelPhase::DishDecision);
    PGMP_ASSERT_EQ(authority.state().pending_decision.seat, SeatId::Host);
    PGMP_ASSERT_EQ(authority.state().pending_decision.kind, 1u);

    {
        DuelIntent intent;
        intent.seat = SeatId::Client;
        intent.expected_revision = authority.state().revision;
        intent.decision_id = authority.state().pending_decision.decision_id;
        intent.idempotency_key = 0xB001u;
        intent.kind = DuelIntentKind::RerollDish;
        const uint64_t hash_before = authority.state_hash();
        TransitionResult result = authority.handle_intent(intent);
        PGMP_ASSERT(!result.accepted);
        PGMP_ASSERT(result.reject_reason.find("Mode B") != std::string::npos);
        PGMP_ASSERT_EQ(authority.state_hash(), hash_before);
    }

    const int32_t client_coins_before = authority.state().seats[1].coins;
    CastPaidFamRuleV3 cast_msg;
    cast_msg.env.match_id = authority.match_id();
    cast_msg.env.epoch = authority.epoch();
    cast_msg.env.revision = static_cast<uint32_t>(authority.state().revision);
    cast_msg.env.request_id = 77;
    cast_msg.rule_id = 3u;
    cast_msg.idempotency_key = 0xB002ull;
    const std::vector<uint8_t> cast_bytes = encode_payload(cast_msg);
    PGMP_ASSERT(!cast_bytes.empty());
    CastPaidFamRuleV3 wire_cast;
    PGMP_ASSERT(decode_payload(cast_bytes.data(), cast_bytes.size(), wire_cast));
    TransitionResult cast =
        authority.handle_cast_paid_fam_rule(SeatId::Client, wire_cast);
    PGMP_ASSERT(cast.accepted);
    PGMP_ASSERT_EQ(authority.state().seats[1].coins, client_coins_before - 50);
    PGMP_ASSERT(std::find(authority.state().queued_rule_proposals.begin(),
                          authority.state().queued_rule_proposals.end(),
                          3u) != authority.state().queued_rule_proposals.end());

    TransitionResult duplicate =
        authority.handle_cast_paid_fam_rule(SeatId::Client, wire_cast);
    PGMP_ASSERT(duplicate.accepted);
    PGMP_ASSERT_EQ(duplicate.new_revision, cast.new_revision);
    PGMP_ASSERT_EQ(authority.state().seats[1].coins, client_coins_before - 50);

    const int32_t host_coins_before = authority.state().seats[0].coins;
    CastPaidFamRuleV3 host_cast = cast_msg;
    host_cast.env.revision = static_cast<uint32_t>(authority.state().revision);
    host_cast.rule_id = 4u;
    host_cast.idempotency_key = 0xB003ull;
    TransitionResult host_result =
        authority.handle_cast_paid_fam_rule(SeatId::Host, host_cast);
    PGMP_ASSERT(!host_result.accepted);
    PGMP_ASSERT(host_result.reject_reason.find("Mode B") != std::string::npos);
    PGMP_ASSERT_EQ(authority.state().seats[0].coins, host_coins_before);

    {
        CastPaidFamRuleV3 wrong_match = cast_msg;
        wrong_match.env.match_id += 1u;
        wrong_match.env.revision = static_cast<uint32_t>(authority.state().revision);
        wrong_match.idempotency_key = 0xB004ull;
        PGMP_ASSERT(!authority.handle_cast_paid_fam_rule(SeatId::Client, wrong_match).accepted);
        CastPaidFamRuleV3 wrong_epoch = cast_msg;
        wrong_epoch.env.epoch += 1u;
        wrong_epoch.env.revision = static_cast<uint32_t>(authority.state().revision);
        wrong_epoch.idempotency_key = 0xB005ull;
        PGMP_ASSERT(!authority.handle_cast_paid_fam_rule(SeatId::Client, wrong_epoch).accepted);
        CastPaidFamRuleV3 stale = cast_msg;
        stale.env.revision = static_cast<uint32_t>(authority.state().revision - 1u);
        stale.idempotency_key = 0xB006ull;
        PGMP_ASSERT(!authority.handle_cast_paid_fam_rule(SeatId::Client, stale).accepted);
    }

    TransitionResult dish = authority.handle_decision_response(
        SeatId::Host,
        make_response(authority, static_cast<uint32_t>(authority.state().revision),
                      authority.state().pending_decision.decision_id, 0u, 0xB010u));
    PGMP_ASSERT(dish.accepted);
    PGMP_ASSERT_EQ(authority.state().phase, DuelPhase::CardPhaseSecond);
    PGMP_ASSERT_EQ(authority.state().pending_decision.seat, SeatId::Host);
    TransitionResult pass = authority.handle_decision_response(
        SeatId::Host,
        make_response(authority, static_cast<uint32_t>(authority.state().revision),
                      authority.state().pending_decision.decision_id, 0u, 0xB011u));
    PGMP_ASSERT(pass.accepted);
    PGMP_ASSERT_EQ(authority.state().phase, DuelPhase::GlassCommitFirst);
    PGMP_ASSERT_EQ(authority.state().pending_decision.seat, SeatId::Client);

    DuelIntent host_pick;
    host_pick.seat = SeatId::Host;
    host_pick.expected_revision = authority.state().revision;
    host_pick.idempotency_key = 0xB012u;
    host_pick.decision_id = authority.state().pending_decision.decision_id;
    host_pick.kind = DuelIntentKind::CommitGlassPick;
    host_pick.arg0 = static_cast<int32_t>(
        authority.state().pending_decision.option_ids.empty()
            ? 0u
            : authority.state().pending_decision.option_ids.front());
    const uint64_t pick_hash_before = authority.state_hash();
    TransitionResult pick_result = authority.handle_intent(host_pick);
    PGMP_ASSERT(!pick_result.accepted);
    PGMP_ASSERT(pick_result.reject_reason.find("Mode B") != std::string::npos);
    PGMP_ASSERT_EQ(authority.state_hash(), pick_hash_before);
}

} // namespace

void run_match_authority_tests() {
    test_transition_journal_bounds();
    test_full_round_over_session();
    test_authority_validation_and_idempotency();
    test_mirror_resync_and_snapshot_integrity();
    test_snapshot_corruption_and_chunk_order();
    test_lost_event_triggers_resync();
    test_redact_state_for_seat_direct();
    test_wire_redaction_and_secret_glass_commit();
    test_remote_client_targeted_cards_over_wire();
    test_mode_b_policy_and_paid_fam_rule_wire();
    std::printf("match_authority: PASS\n");
}
