// allow: SIZE_OK — deterministic T11a reconnect/recovery integration matrix
#include "avatar_invite_fakes.hpp"
#include "lobby_world_fakes.hpp"
#include "test_support.hpp"

#include "../src/pgmpx/messages.hpp"
#include "../src/pgmpx/session.hpp"
#include "../src/pvp/duel_engine.hpp"
#include "../src/pvp/fair_profile.hpp"
#include "../src/pvp/match_authority.hpp"
#include "../src/pvp/match_mirror.hpp"
#include "../src/pvp/room_model.hpp"
#include "../src/pvp/session_recovery.hpp"
#include "../src/pvp/transition_journal.hpp"
#include "../src/pvp/world_link.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <string>
#include <vector>

namespace {

using namespace pgmp::v3;
using namespace pgmp::pvp;
using pgmp::pvp::test::FakeAvatarBridge;
using pgmp::pvp::test::FakeWorldBridge;

enum class GlassStrategy { HostLowClientHigh, BothHigh, HostHighClientLow };

struct TestProfileOptions {
    int32_t alcohol_max = 60;
    int32_t starting_coins = 500;
};

FairProfile make_profile(TestProfileOptions options = {}) {
    FairProfile profile = make_default_fair_profile();
    profile.alcohol_max = options.alcohol_max;
    profile.starting_coins = options.starting_coins;
    profile.fam_starting_coins = options.starting_coins;
    return profile;
}

WorldLinkConfig world_config(WorldRole role, uint8_t seat) {
    return pgmp::pvp::test::make_config(role, seat);
}

struct TokenPipeChannel {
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
};

class TokenPipeEndpoint : public IByteTransport {
public:
    TokenPipeEndpoint(TokenPipeChannel* out, TokenPipeChannel* in) : out_(out), in_(in) {}

    int send_bytes(const uint8_t* data, size_t len) override {
        if (len == 0) return 0;
        out_->push(data, len);
        return static_cast<int>(len);
    }

    int recv_bytes(uint8_t* data, size_t len) override {
        return static_cast<int>(in_->pop(data, len));
    }

private:
    TokenPipeChannel* out_;
    TokenPipeChannel* in_;
};

class TokenBytePipe {
public:
    TokenBytePipe() : endpoint_a(&a_to_b, &b_to_a), endpoint_b(&b_to_a, &a_to_b) {}

    TokenPipeChannel a_to_b;
    TokenPipeChannel b_to_a;
    TokenPipeEndpoint endpoint_a;
    TokenPipeEndpoint endpoint_b;
};

DecisionResponseV3 make_response(const MatchAuthority& auth,
                                 uint32_t revision,
                                 uint32_t decision_id,
                                 uint32_t option_id,
                                 uint32_t key) {
    DecisionResponseV3 resp;
    resp.env.match_id = auth.match_id();
    resp.env.epoch = auth.epoch();
    resp.env.revision = revision;
    resp.decision_id = decision_id;
    resp.selected_option_id = option_id;
    resp.idempotency_key = key;
    return resp;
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

void drain_to_mirror(MatchAuthority& auth, MatchMirror& mirror) {
    std::vector<OutboundMsgV3> out;
    auth.drain_outbound(out);
    for (const OutboundMsgV3& msg : out) {
        PGMP_ASSERT(feed_message(mirror, msg));
    }
    std::vector<MirrorOutboundMsgV3> mirror_out;
    mirror.drain_outbound(mirror_out);
}

bool find_outbound(const std::vector<OutboundMsgV3>& msgs,
                   MsgTypeV3 type,
                   OutboundMsgV3* found = nullptr) {
    for (const OutboundMsgV3& msg : msgs) {
        if (msg.type == type) {
            if (found != nullptr) *found = msg;
            return true;
        }
    }
    return false;
}

bool drain_mirror_ack(MatchMirror& mirror, StateAckV3& out_ack) {
    std::vector<MirrorOutboundMsgV3> out;
    mirror.drain_outbound(out);
    bool found = false;
    for (const MirrorOutboundMsgV3& msg : out) {
        if (msg.type == MsgTypeV3::StateAck &&
            decode_payload(msg.payload.data(), msg.payload.size(), out_ack)) {
            found = true;
        }
    }
    return found;
}

uint32_t option_for_pending(const DuelState& state, uint32_t kind_value) {
    if (kind_value == 3u && !state.pending_decision.option_ids.empty()) {
        return state.pending_decision.option_ids.front();
    }
    return 0u;
}

uint32_t choose_glass_option(const MatchAuthority& auth,
                             const PendingDecision& pending,
                             GlassStrategy strategy) {
    PGMP_ASSERT(!pending.option_ids.empty());
    const bool want_high = (strategy == GlassStrategy::BothHigh) ||
                           (strategy == GlassStrategy::HostLowClientHigh &&
                            pending.seat == SeatId::Client) ||
                           (strategy == GlassStrategy::HostHighClientLow &&
                            pending.seat == SeatId::Host);
    uint32_t chosen = pending.option_ids.front();
    int32_t chosen_alcohol =
        auth.state().board[static_cast<size_t>(chosen)].final_alcohol;
    for (uint32_t slot : pending.option_ids) {
        if (slot > 2u) continue;
        const int32_t value = auth.state().board[static_cast<size_t>(slot)].final_alcohol;
        if ((want_high && value > chosen_alcohol) ||
            (!want_high && value < chosen_alcohol)) {
            chosen = slot;
            chosen_alcohol = value;
        }
    }
    return chosen;
}

void drive_until(MatchAuthority& auth,
                 MatchMirror& mirror,
                 DuelPhase target_phase,
                 uint32_t target_round,
                 GlassStrategy strategy,
                 uint32_t& next_key) {
    for (int step = 0; step < 600; ++step) {
        if (auth.state().phase == target_phase &&
            auth.state().round_number >= target_round) {
            return;
        }
        PGMP_ASSERT_EQ(auth.state().outcome, MatchOutcome::Ongoing);
        const PendingDecision pending = auth.state().pending_decision;
        PGMP_ASSERT(pending.active);
        uint32_t option = option_for_pending(auth.state(), pending.kind);
        if (pending.kind == 3u) {
            option = choose_glass_option(auth, pending, strategy);
        }
        const DecisionResponseV3 resp = make_response(
            auth, static_cast<uint32_t>(auth.state().revision), pending.decision_id,
            option, ++next_key);
        const TransitionResult result = auth.handle_decision_response(pending.seat, resp);
        PGMP_ASSERT(result.accepted);
        drain_to_mirror(auth, mirror);
        PGMP_ASSERT_EQ(mirror.state_hash(), auth.client_view_hash());
        PGMP_ASSERT_EQ(mirror.revision(), auth.state().revision);
    }
    PGMP_ASSERT(false);
}

MatchOutcome drive_to_outcome(MatchAuthority& auth,
                              MatchMirror& mirror,
                              GlassStrategy strategy,
                              uint32_t& next_key) {
    for (int step = 0; step < 600; ++step) {
        if (auth.state().outcome != MatchOutcome::Ongoing) {
            return auth.state().outcome;
        }
        const PendingDecision pending = auth.state().pending_decision;
        PGMP_ASSERT(pending.active);
        uint32_t option = option_for_pending(auth.state(), pending.kind);
        if (pending.kind == 3u) {
            option = choose_glass_option(auth, pending, strategy);
        }
        const DecisionResponseV3 resp = make_response(
            auth, static_cast<uint32_t>(auth.state().revision), pending.decision_id,
            option, ++next_key);
        const TransitionResult result = auth.handle_decision_response(pending.seat, resp);
        PGMP_ASSERT(result.accepted);
        drain_to_mirror(auth, mirror);
        PGMP_ASSERT_EQ(mirror.state_hash(), auth.client_view_hash());
    }
    PGMP_ASSERT(false);
    return MatchOutcome::Ongoing;
}

bool find_outcome_seed(GlassStrategy strategy,
                       int32_t alcohol_max,
                       MatchOutcome desired,
                       uint64_t& out_seed) {
    for (uint64_t seed = 0x1000ull; seed < 0x1080ull; ++seed) {
        MatchAuthority authority;
        MatchMirror mirror(SeatId::Client);
        if (!authority.start_match(7777u + static_cast<uint32_t>(seed - 0x1000ull), seed,
                                   PvpMode::ModeA_Symmetric, make_profile({alcohol_max, 500}))) {
            continue;
        }
        std::vector<OutboundMsgV3> initial;
        authority.drain_outbound(initial);
        for (const OutboundMsgV3& msg : initial) {
            (void)feed_message(mirror, msg);
        }
        std::vector<MirrorOutboundMsgV3> mirror_out;
        mirror.drain_outbound(mirror_out);
        uint32_t key = 0x5000u;
        const MatchOutcome outcome = drive_to_outcome(authority, mirror, strategy, key);
        if (outcome == desired) {
            out_seed = seed;
            return true;
        }
    }
    return false;
}

void start_paused_ready_host(MatchAuthority& authority,
                             MatchMirror& mirror,
                             HostRecoveryCoordinator& host,
                             uint32_t match_id,
                             uint64_t seed,
                             const FairProfile& profile) {
    PGMP_ASSERT(authority.start_match(match_id, seed, PvpMode::ModeA_Symmetric, profile));
    std::vector<OutboundMsgV3> initial;
    authority.drain_outbound(initial);
    for (const OutboundMsgV3& msg : initial) {
        PGMP_ASSERT(feed_message(mirror, msg));
    }
    std::vector<MirrorOutboundMsgV3> mirror_out;
    mirror.drain_outbound(mirror_out);
    host.on_match_started(match_id, authority.epoch(), 1000, 0xABCDEF01ull);
}

void test_disconnect_every_phase_and_heartbeat() {
    const DuelPhase phases[] = {
        DuelPhase::DishDecision,
        DuelPhase::CardPhaseFirst,
        DuelPhase::GlassCommitFirst,
        DuelPhase::RuleProposal,
    };
    for (DuelPhase target : phases) {
        FakeWorldBridge world;
        FakeAvatarBridge avatar_bridge;
        WorldLink world_link(world_config(WorldRole::Host, 0), world, avatar_bridge);
        RoomModel room;
        MatchAuthority authority;
        MatchMirror mirror(SeatId::Client);
        HostRecoveryCoordinator host(authority, world_link, room);
        uint32_t key = 0x1000u;
        start_paused_ready_host(authority, mirror, host, 101u, 0x1111ull,
                                make_profile({99, 500}));
        drive_until(authority, mirror, target, 1, GlassStrategy::HostLowClientHigh, key);
        PGMP_ASSERT_EQ(room.lock_state(), RoomLockState::LockedByMatch);

        const DuelState before_pause = authority.state();
        const uint64_t revision_before = before_pause.revision;
        const PauseReason expected_reason =
            target == DuelPhase::RuleProposal ? PauseReason::HeartbeatTimeout
                                              : PauseReason::PeerTransportLost;
        if (target == DuelPhase::RuleProposal) {
            host.tick(2500);
            PGMP_ASSERT_EQ(host.phase(), RecoveryPhase::MatchActive);
            host.on_peer_heartbeat(2500);
            host.tick(4000);
            PGMP_ASSERT_EQ(host.phase(), RecoveryPhase::MatchActive);
            host.tick(4001);
        } else {
            host.on_peer_disconnected(PauseReason::PeerTransportLost);
        }
        PGMP_ASSERT_EQ(host.phase(), RecoveryPhase::PausedForReconnect);
        PGMP_ASSERT(host.has_last_pause_reason());
        PGMP_ASSERT_EQ(host.last_pause_reason(), expected_reason);
        PGMP_ASSERT(authority.paused());
        PGMP_ASSERT_EQ(authority.state().revision, revision_before);
        PGMP_ASSERT_EQ(authority.state().rng.cursor(RngStreamId::Coin),
                       before_pause.rng.cursor(RngStreamId::Coin));
        PGMP_ASSERT_EQ(authority.state().seats[0].coins, before_pause.seats[0].coins);
        const uint64_t paused_hash = authority.state_hash();

        std::vector<OutboundMsgV3> pause_out;
        authority.drain_outbound(pause_out);
        OutboundMsgV3 pause_msg;
        PGMP_ASSERT(find_outbound(pause_out, MsgTypeV3::Pause, &pause_msg));
        PauseV3 pause;
        PGMP_ASSERT(decode_payload(pause_msg.payload.data(), pause_msg.payload.size(), pause));
        PGMP_ASSERT_EQ(pause.reason, static_cast<uint32_t>(expected_reason));
        mirror.ingest_pause(pause);
        PGMP_ASSERT(mirror.paused());
        PGMP_ASSERT(!mirror.input_enabled());
        PGMP_ASSERT_EQ(mirror.state_hash(), authority.client_view_hash());
        PGMP_ASSERT_EQ(mirror.revision(), revision_before);

        const PendingDecision pending = authority.state().pending_decision;
        const uint64_t stale_before = host.stale_inputs_discarded();
        for (uint64_t i = 0; i < 3u; ++i) {
            PGMP_ASSERT(!host.on_client_input_while_paused(900u + i));
        }
        PGMP_ASSERT_EQ(host.stale_inputs_discarded(), stale_before + 3u);
        PGMP_ASSERT_EQ(host.stale_input_buffer_size(), static_cast<size_t>(3));

        const DecisionResponseV3 while_paused = make_response(
            authority, static_cast<uint32_t>(revision_before), pending.decision_id,
            option_for_pending(authority.state(), pending.kind), ++key);
        PGMP_ASSERT(!authority.handle_decision_response(pending.seat, while_paused).accepted);
        PGMP_ASSERT_EQ(authority.state_hash(), paused_hash);
        PGMP_ASSERT_EQ(mirror.state_hash(), authority.client_view_hash());
        PGMP_ASSERT(!mirror.input_enabled());
    }

    // on_peer_heartbeat itself must trigger timeout when the peer has gone silent.
    FakeWorldBridge world;
    FakeAvatarBridge avatar_bridge;
    WorldLink world_link(world_config(WorldRole::Host, 0), world, avatar_bridge);
    RoomModel room;
    MatchAuthority authority;
    MatchMirror mirror(SeatId::Client);
    HostRecoveryCoordinator host(authority, world_link, room);
    start_paused_ready_host(authority, mirror, host, 102u, 0x2222ull,
                            make_profile({60, 500}));
    host.on_peer_heartbeat(2501);
    PGMP_ASSERT_EQ(host.phase(), RecoveryPhase::PausedForReconnect);
    PGMP_ASSERT_EQ(host.last_pause_reason(), PauseReason::HeartbeatTimeout);
    PGMP_ASSERT(authority.paused());
}

void test_resume_token_validation_and_duplicates() {
    const ResumeToken base = generate_resume_token(9u, 3u, SeatId::Client, 0xDEADBEEFull);
    PGMP_ASSERT(!is_zero_resume_token(base));
    PGMP_ASSERT_EQ(generate_resume_token(9u, 3u, SeatId::Client, 0xDEADBEEFull), base);
    PGMP_ASSERT(generate_resume_token(10u, 3u, SeatId::Client, 0xDEADBEEFull) != base);
    PGMP_ASSERT(generate_resume_token(9u, 4u, SeatId::Client, 0xDEADBEEFull) != base);
    PGMP_ASSERT(generate_resume_token(9u, 3u, SeatId::Host, 0xDEADBEEFull) != base);
    PGMP_ASSERT(generate_resume_token(9u, 3u, SeatId::Client, 0xCAFEBABEull) != base);

    FakeWorldBridge world;
    FakeAvatarBridge avatar_bridge;
    WorldLink world_link(world_config(WorldRole::Host, 0), world, avatar_bridge);
    RoomModel room;
    MatchAuthority authority;
    MatchMirror mirror(SeatId::Client);
    HostRecoveryCoordinator host(authority, world_link, room);
    start_paused_ready_host(authority, mirror, host, 201u, 0x3333ull,
                            make_profile({60, 500}));

    HelloV3 good;
    good.resume_token = host.client_resume_token();
    RejectReasonV3 reject = RejectReasonV3::InvalidResumeToken;
    PGMP_ASSERT(!host.authenticate_reconnect(good, 7, &reject));
    PGMP_ASSERT_EQ(reject, RejectReasonV3::RoomFull);

    host.on_peer_disconnected(PauseReason::PeerTransportLost);
    PGMP_ASSERT_EQ(host.connection_id(), 1u);

    HelloV3 wrong = good;
    wrong.resume_token[15] ^= 0x5Au;
    PGMP_ASSERT(!host.authenticate_reconnect(wrong, 8, &reject));
    PGMP_ASSERT_EQ(reject, RejectReasonV3::InvalidResumeToken);
    PGMP_ASSERT_EQ(host.phase(), RecoveryPhase::PausedForReconnect);
    PGMP_ASSERT_EQ(host.active_connection_id(), 0u);

    HelloV3 zero;
    PGMP_ASSERT(is_zero_resume_token(zero.resume_token));
    PGMP_ASSERT(!host.authenticate_reconnect(zero, 8, &reject));
    PGMP_ASSERT_EQ(reject, RejectReasonV3::InvalidResumeToken);
    PGMP_ASSERT_EQ(host.phase(), RecoveryPhase::PausedForReconnect);

    PGMP_ASSERT(host.authenticate_reconnect(good, 8, &reject));
    PGMP_ASSERT_EQ(reject, RejectReasonV3::None);
    PGMP_ASSERT_EQ(host.phase(), RecoveryPhase::AwaitingReconnectAck);
    PGMP_ASSERT_EQ(host.active_connection_id(), 8u);
    PGMP_ASSERT(authority.paused());

    PGMP_ASSERT(!host.authenticate_reconnect(good, 9, &reject));
    PGMP_ASSERT_EQ(reject, RejectReasonV3::RoomFull);
    PGMP_ASSERT_EQ(host.phase(), RecoveryPhase::AwaitingReconnectAck);
    PGMP_ASSERT_EQ(host.active_connection_id(), 8u);
}

void test_resync_ack_gating_and_exact_state_preservation() {
    FakeWorldBridge world;
    FakeAvatarBridge avatar_bridge;
    WorldLink world_link(world_config(WorldRole::Host, 0), world, avatar_bridge);
    RoomModel room;
    MatchAuthority authority;
    MatchMirror mirror(SeatId::Client);
    HostRecoveryCoordinator host(authority, world_link, room);
    uint32_t key = 0x2000u;
    start_paused_ready_host(authority, mirror, host, 301u, 0x4444ull,
                            make_profile({99, 500}));
    drive_until(authority, mirror, DuelPhase::DishDecision, 2,
                GlassStrategy::HostLowClientHigh, key);
    PGMP_ASSERT(authority.state().round_number >= 2u);

    const DuelState before = authority.state();
    std::array<uint64_t, kRngStreamCount> rng_before{};
    for (size_t i = 0; i < kRngStreamCount; ++i) {
        rng_before[i] = before.rng.cursor(static_cast<RngStreamId>(i));
    }
    const size_t journal_before = authority.journal().size();

    host.on_peer_disconnected(PauseReason::PeerTransportLost);
    std::vector<OutboundMsgV3> pause_out;
    authority.drain_outbound(pause_out);
    PGMP_ASSERT(find_outbound(pause_out, MsgTypeV3::Pause));
    PGMP_ASSERT_EQ(host.stale_inputs_discarded(), 0u);

    HelloV3 hello;
    hello.player_name = "Drinker";
    hello.resume_token = host.client_resume_token();
    RejectReasonV3 reject = RejectReasonV3::InvalidResumeToken;
    PGMP_ASSERT(host.authenticate_reconnect(hello, 0x44u, &reject));
    PGMP_ASSERT_EQ(reject, RejectReasonV3::None);
    PGMP_ASSERT_EQ(host.phase(), RecoveryPhase::AwaitingReconnectAck);
    PGMP_ASSERT_EQ(host.active_connection_id(), 0x44u);

    std::vector<OutboundMsgV3> resync;
    authority.drain_outbound(resync);
    OutboundMsgV3 begin_msg;
    OutboundMsgV3 end_msg;
    OutboundMsgV3 decision_msg;
    PGMP_ASSERT(find_outbound(resync, MsgTypeV3::SnapshotBegin, &begin_msg));
    PGMP_ASSERT(find_outbound(resync, MsgTypeV3::SnapshotEnd, &end_msg));
    PGMP_ASSERT(find_outbound(resync, MsgTypeV3::DecisionRequest, &decision_msg));
    SnapshotBeginV3 begin;
    SnapshotEndV3 end;
    DecisionRequestV3 request;
    PGMP_ASSERT(decode_payload(begin_msg.payload.data(), begin_msg.payload.size(), begin));
    PGMP_ASSERT(decode_payload(end_msg.payload.data(), end_msg.payload.size(), end));
    PGMP_ASSERT(decode_payload(decision_msg.payload.data(), decision_msg.payload.size(), request));
    PGMP_ASSERT(begin.chunk_count >= 2u);
    size_t chunk_count = 0;
    for (const OutboundMsgV3& msg : resync) {
        if (msg.type == MsgTypeV3::SnapshotChunk) ++chunk_count;
        PGMP_ASSERT(feed_message(mirror, msg));
    }
    PGMP_ASSERT_EQ(chunk_count, static_cast<size_t>(begin.chunk_count));
    PGMP_ASSERT_EQ(end.snapshot_id, begin.snapshot_id);
    PGMP_ASSERT_EQ(request.decision_id, before.pending_decision.decision_id);
    PGMP_ASSERT_EQ(request.seat, static_cast<uint8_t>(before.pending_decision.seat));
    PGMP_ASSERT_EQ(request.kind, before.pending_decision.kind);
    PGMP_ASSERT_EQ(request.context_hash,
                   static_cast<uint32_t>(before.pending_decision.context_hash));
    PGMP_ASSERT_EQ(mirror.state_hash(), authority.client_view_hash());
    PGMP_ASSERT_EQ(mirror.revision(), before.revision);
    PGMP_ASSERT_EQ(mirror.pending_decision_id(), before.pending_decision.decision_id);
    PGMP_ASSERT(mirror.paused());

    StateAckV3 ack;
    PGMP_ASSERT(drain_mirror_ack(mirror, ack));
    PGMP_ASSERT_EQ(ack.acked_revision, static_cast<uint32_t>(before.revision));
    PGMP_ASSERT_EQ(ack.acked_decision_id, before.pending_decision.decision_id);
    PGMP_ASSERT_EQ(ack.state_hash,
                   static_cast<uint32_t>(authority.client_view_hash() & 0xFFFFFFFFu));

    auto reject_ack = [&](const StateAckV3& bad, uint32_t conn) {
        PGMP_ASSERT(!host.on_state_ack(bad, conn));
        PGMP_ASSERT_EQ(host.phase(), RecoveryPhase::AwaitingReconnectAck);
        PGMP_ASSERT(authority.paused());
        std::vector<OutboundMsgV3> none;
        authority.drain_outbound(none);
        PGMP_ASSERT(!find_outbound(none, MsgTypeV3::Resume));
    };
    StateAckV3 bad_hash = ack;
    bad_hash.state_hash ^= 1u;
    reject_ack(bad_hash, 0x44u);
    StateAckV3 bad_revision = ack;
    bad_revision.acked_revision += 1u;
    reject_ack(bad_revision, 0x44u);
    StateAckV3 bad_decision = ack;
    bad_decision.acked_decision_id += 1u;
    reject_ack(bad_decision, 0x44u);
    reject_ack(ack, 0x45u);

    PGMP_ASSERT(!host.on_client_input_while_paused(7u));
    PGMP_ASSERT(!host.on_client_input_while_paused(8u));
    PGMP_ASSERT_EQ(host.stale_input_buffer_size(), static_cast<size_t>(2));
    const uint64_t stale_count = host.stale_inputs_discarded();
    PGMP_ASSERT_EQ(stale_count, 2u);

    PGMP_ASSERT(host.on_state_ack(ack, 0x44u));
    PGMP_ASSERT_EQ(host.phase(), RecoveryPhase::MatchActive);
    PGMP_ASSERT(!authority.paused());
    PGMP_ASSERT_EQ(host.stale_input_buffer_size(), static_cast<size_t>(0));
    PGMP_ASSERT_EQ(host.stale_inputs_discarded(), stale_count);

    std::vector<OutboundMsgV3> resume_out;
    authority.drain_outbound(resume_out);
    OutboundMsgV3 resume_msg;
    PGMP_ASSERT(find_outbound(resume_out, MsgTypeV3::Resume, &resume_msg));
    ResumeV3 resume;
    PGMP_ASSERT(decode_payload(resume_msg.payload.data(), resume_msg.payload.size(), resume));
    PGMP_ASSERT_EQ(resume.resumed_revision, static_cast<uint32_t>(before.revision));
    PGMP_ASSERT_EQ(resume.pending_decision_id, before.pending_decision.decision_id);
    mirror.ingest_resume(resume);
    PGMP_ASSERT(!mirror.paused());
    PGMP_ASSERT_EQ(mirror.state_hash(), authority.client_view_hash());

    const DuelState& after = authority.state();
    PGMP_ASSERT_EQ(authority.state_hash(), compute_duel_hash(before));
    PGMP_ASSERT_EQ(after.revision, before.revision);
    PGMP_ASSERT_EQ(after.last_event_id, before.last_event_id);
    for (size_t i = 0; i < kRngStreamCount; ++i) {
        PGMP_ASSERT_EQ(after.rng.cursor(static_cast<RngStreamId>(i)), rng_before[i]);
    }
    for (size_t seat = 0; seat < 2; ++seat) {
        PGMP_ASSERT_EQ(after.seats[seat].coins, before.seats[seat].coins);
        PGMP_ASSERT_EQ(after.seats[seat].drinker.alcohol_current,
                       before.seats[seat].drinker.alcohol_current);
        PGMP_ASSERT_EQ(after.seats[seat].drinker.alcohol_previous,
                       before.seats[seat].drinker.alcohol_previous);
        PGMP_ASSERT_EQ(after.seats[seat].hand.size(), before.seats[seat].hand.size());
        for (size_t card = 0; card < before.seats[seat].hand.size(); ++card) {
            PGMP_ASSERT_EQ(after.seats[seat].hand[card].instance_id,
                           before.seats[seat].hand[card].instance_id);
            PGMP_ASSERT_EQ(after.seats[seat].hand[card].card_id,
                           before.seats[seat].hand[card].card_id);
        }
    }
    PGMP_ASSERT_EQ(after.pending_decision.decision_id, before.pending_decision.decision_id);
    PGMP_ASSERT_EQ(after.pending_decision.kind, before.pending_decision.kind);
    PGMP_ASSERT_EQ(after.pending_decision.seat, before.pending_decision.seat);
    PGMP_ASSERT_EQ(after.pending_decision.option_ids, before.pending_decision.option_ids);
    PGMP_ASSERT_EQ(authority.journal().size(), journal_before);
    PGMP_ASSERT_EQ(mirror.state_hash(), authority.client_view_hash());
}

void test_fresh_process_reconnect_and_round_finish() {
    FakeWorldBridge host_world;
    FakeAvatarBridge host_avatar;
    WorldLink host_link(world_config(WorldRole::Host, 0), host_world, host_avatar);
    RoomModel host_room;
    MatchAuthority authority;
    MatchMirror old_mirror(SeatId::Client);
    HostRecoveryCoordinator host(authority, host_link, host_room);
    host.set_duel_map_path("/Game/Maps/DuelArena");
    uint32_t key = 0x3000u;
    start_paused_ready_host(authority, old_mirror, host, 401u, 0x5555ull,
                            make_profile({60, 500}));
    drive_until(authority, old_mirror, DuelPhase::CardPhaseFirst, 1,
                GlassStrategy::HostLowClientHigh, key);
    host.on_peer_disconnected(PauseReason::PeerTransportLost);
    std::vector<OutboundMsgV3> discarded_pause;
    authority.drain_outbound(discarded_pause);
    PGMP_ASSERT(find_outbound(discarded_pause, MsgTypeV3::Pause));

    FakeWorldBridge client_world;
    FakeAvatarBridge client_avatar;
    WorldLink client_link(world_config(WorldRole::Client, 1), client_world, client_avatar);
    RoomModel client_room;
    MatchMirror fresh_mirror(SeatId::Client);
    ClientRecoveryCoordinator client(fresh_mirror, client_link, client_room);
    HelloAckV3 hello_ack;
    hello_ack.accepted = true;
    hello_ack.assigned_slot = 1;
    hello_ack.resume_token = host.client_resume_token();
    client.on_hello_ack(hello_ack);
    PGMP_ASSERT(client.has_resume_token());
    PGMP_ASSERT(!fresh_mirror.has_state());

    HelloV3 reconnect = client.build_reconnect_hello("FreshDrinker", 0xCAFEBABEull);
    PGMP_ASSERT_EQ(reconnect.resume_token, host.client_resume_token());
    PGMP_ASSERT_EQ(reconnect.client_nonce, 0xCAFEBABEull);
    PGMP_ASSERT_EQ(reconnect.role, RoleV3::Client);
    PGMP_ASSERT_EQ(client.phase(), RecoveryPhase::AwaitingReconnectAck);

    RejectReasonV3 reject = RejectReasonV3::InvalidResumeToken;
    PGMP_ASSERT(host.authenticate_reconnect(reconnect, 0x99u, &reject, true));
    PGMP_ASSERT_EQ(reject, RejectReasonV3::None);
    PGMP_ASSERT_EQ(host.phase(), RecoveryPhase::AwaitingReconnectAck);

    std::vector<OutboundMsgV3> coord_out;
    host.drain_outbound(coord_out);
    OutboundMsgV3 prepare_msg;
    PGMP_ASSERT(find_outbound(coord_out, MsgTypeV3::MatchPrepare, &prepare_msg));
    MatchPrepareV3 prepare;
    PGMP_ASSERT(decode_payload(prepare_msg.payload.data(), prepare_msg.payload.size(), prepare));
    PGMP_ASSERT_EQ(prepare.match_id, authority.match_id());
    PGMP_ASSERT_EQ(prepare.mode, GameModeV3::ModeA);
    PGMP_ASSERT_EQ(prepare.assigned_seat, static_cast<uint8_t>(SeatId::Client));
    PGMP_ASSERT_EQ(prepare.duel_map_path, std::string("/Game/Maps/DuelArena"));
    PGMP_ASSERT_EQ(prepare.profile_hash, host_room.profile_hash());
    client.on_match_prepare(prepare);
    PGMP_ASSERT_EQ(client.match_id(), authority.match_id());

    std::vector<OutboundMsgV3> resync;
    authority.drain_outbound(resync);
    size_t chunks = 0;
    for (const OutboundMsgV3& msg : resync) {
        if (msg.type == MsgTypeV3::SnapshotChunk) ++chunks;
        PGMP_ASSERT(feed_message(fresh_mirror, msg));
    }
    PGMP_ASSERT(chunks >= 2u);
    PGMP_ASSERT(fresh_mirror.has_state());
    PGMP_ASSERT_EQ(fresh_mirror.state_hash(), authority.client_view_hash());
    PGMP_ASSERT_EQ(fresh_mirror.revision(), authority.state().revision);
    PGMP_ASSERT_EQ(fresh_mirror.pending_decision_id(),
                   authority.state().pending_decision.decision_id);

    StateAckV3 ack;
    PGMP_ASSERT(drain_mirror_ack(fresh_mirror, ack));
    PGMP_ASSERT(host.on_state_ack(ack, 0x99u));
    PGMP_ASSERT_EQ(host.phase(), RecoveryPhase::MatchActive);
    PGMP_ASSERT(!authority.paused());
    std::vector<OutboundMsgV3> resume_out;
    authority.drain_outbound(resume_out);
    OutboundMsgV3 resume_msg;
    PGMP_ASSERT(find_outbound(resume_out, MsgTypeV3::Resume, &resume_msg));
    ResumeV3 resume;
    PGMP_ASSERT(decode_payload(resume_msg.payload.data(), resume_msg.payload.size(), resume));
    PGMP_ASSERT(client.on_resume(resume));
    PGMP_ASSERT_EQ(client.phase(), RecoveryPhase::MatchActive);
    PGMP_ASSERT(!fresh_mirror.paused());

    drive_until(authority, fresh_mirror, DuelPhase::DishDecision, 2,
                GlassStrategy::HostLowClientHigh, key);
    host.on_peer_heartbeat(1500);
    PGMP_ASSERT_EQ(host.phase(), RecoveryPhase::MatchActive);
    PGMP_ASSERT_EQ(fresh_mirror.state_hash(), authority.client_view_hash());
    PGMP_ASSERT_EQ(fresh_mirror.revision(), authority.state().revision);
    PGMP_ASSERT(!fresh_mirror.needs_resync());
    PGMP_ASSERT_EQ(fresh_mirror.state().round_number, authority.state().round_number);
}

void test_mid_travel_disconnect_cleanup() {
    const std::string lobby_map = pgmp::pvp::test::lobby_map_path();
    FakeWorldBridge client_world;
    client_world.current_map = "/Game/Maps/Menu";
    client_world.complete_open_immediately = false;
    FakeAvatarBridge client_avatar;
    WorldLink client_link(world_config(WorldRole::Client, 1), client_world, client_avatar);
    RoomModel client_room;
    client_room.lock_for_match();
    MatchMirror client_mirror(SeatId::Client);
    ClientRecoveryCoordinator client(client_mirror, client_link, client_room);
    const ResumeToken token = generate_resume_token(55u, 1u, SeatId::Client, 0x7777ull);
    HelloAckV3 ack;
    ack.accepted = true;
    ack.assigned_slot = 1;
    ack.resume_token = token;
    client.on_hello_ack(ack);

    PGMP_ASSERT(client_link.begin_client_travel(lobby_map, 100));
    client_world.current_map = lobby_map;
    client_world.search_mode = false;
    PGMP_ASSERT(!client_link.tick_travel(150));
    PGMP_ASSERT(client_link.tick_travel(160));
    LobbyReadyV3 ready;
    PGMP_ASSERT(client_link.poll_lobby_ready(ready));
    PGMP_ASSERT_EQ(client_link.travel_generation(), 1u);

    PresenceBatchV3 batch;
    batch.samples.push_back(pgmp::pvp::test::make_presence_sample(
        0, 11.0f, 22.0f, 33.0f, 0.0f, 100));
    const AvatarSpec remote_spec = pgmp::pvp::test::make_avatar_spec(
        0, 11, kHostTintRgba, "HostAmber");
    PGMP_ASSERT(client_link.ingest_presence(batch, 1, remote_spec));
    PGMP_ASSERT_EQ(client_avatar.active_count(), 1u);

    InviteOfferV3 offer;
    offer.invite_id = 42;
    offer.settings_revision = 5;
    offer.profile_hash = 0x12345678u;
    offer.timeout_ms = 10000;
    PGMP_ASSERT(client_link.receive_invite(offer, 200).ok);
    PGMP_ASSERT(client_link.invites().is_incoming());

    PGMP_ASSERT(client_link.begin_client_travel(lobby_map, 300));
    PGMP_ASSERT_EQ(client_link.travel_generation(), 2u);
    PGMP_ASSERT_EQ(client_link.travel().state(), TravelState::TravelRequested);
    PGMP_ASSERT_EQ(client_avatar.active_count(), 1u);

    client.on_transport_lost();
    PGMP_ASSERT_EQ(client.phase(), RecoveryPhase::PausedForReconnect);
    PGMP_ASSERT(client.has_last_pause_reason());
    PGMP_ASSERT_EQ(client.last_pause_reason(), PauseReason::TravelInterrupted);
    PGMP_ASSERT(client_mirror.paused());
    PGMP_ASSERT(!client_mirror.input_enabled());
    PGMP_ASSERT_EQ(client_avatar.active_count(), 0u);
    PGMP_ASSERT(!client_link.remote_avatar().has_proxy());
    PGMP_ASSERT(client_avatar.destroy_calls >= 1u);
    PGMP_ASSERT_EQ(client_link.travel().state(), TravelState::Idle);
    PGMP_ASSERT_EQ(client_link.travel_generation(), 3u);
    PGMP_ASSERT(!client_link.in_idle_lobby());
    PGMP_ASSERT(!client_link.fence().is_active());
    PGMP_ASSERT_EQ(client_link.invites().state(), InviteState::Cancelled);
    PGMP_ASSERT_EQ(client_link.invites().last_cancel_reason(), InviteCancelReason::Disconnected);
    PGMP_ASSERT(client.has_resume_token());
    PGMP_ASSERT_EQ(client.resume_token(), token);
    const HelloV3 hello = client.build_reconnect_hello("Returning", 555);
    PGMP_ASSERT_EQ(hello.resume_token, token);

    FakeWorldBridge host_world;
    host_world.search_mode = true;
    host_world.complete_open_immediately = true;
    FakeAvatarBridge host_avatar;
    WorldLink host_link(world_config(WorldRole::Host, 0), host_world, host_avatar);
    RoomModel host_room;
    MatchAuthority authority;
    MatchMirror mirror(SeatId::Client);
    HostRecoveryCoordinator host(authority, host_link, host_room);
    start_paused_ready_host(authority, mirror, host, 56u, 0x6666ull,
                            make_profile({60, 500}));

    PresenceBatchV3 host_batch;
    host_batch.samples.push_back(pgmp::pvp::test::make_presence_sample(
        1, 44.0f, 5.0f, 6.0f, 30.0f, 150));
    const AvatarSpec guest_spec = pgmp::pvp::test::make_avatar_spec(
        1, 12, kClientTintRgba, "Guest");
    PGMP_ASSERT(host_link.ingest_presence(host_batch, 0, guest_spec));
    PGMP_ASSERT_EQ(host_avatar.active_count(), 1u);

    PGMP_ASSERT(host_link.enter_idle_lobby());
    InviteOfferV3 outgoing;
    PGMP_ASSERT(host_link.send_invite(300, outgoing).ok);
    PGMP_ASSERT(host_link.invites().is_outgoing());
    PGMP_ASSERT(host_link.travel().begin_travel(lobby_map, 350));
    PGMP_ASSERT_EQ(host_link.travel().state(), TravelState::TravelRequested);
    const uint32_t connection_before = host.connection_id();
    const uint32_t generation_before = host_link.travel_generation();

    host.on_peer_disconnected(PauseReason::TravelInterrupted);
    PGMP_ASSERT_EQ(host.phase(), RecoveryPhase::PausedForReconnect);
    PGMP_ASSERT_EQ(host.last_pause_reason(), PauseReason::TravelInterrupted);
    PGMP_ASSERT(authority.paused());
    PGMP_ASSERT_EQ(host.connection_id(), connection_before + 1u);
    PGMP_ASSERT_EQ(host_avatar.active_count(), 0u);
    PGMP_ASSERT(!host_link.remote_avatar().has_proxy());
    PGMP_ASSERT_EQ(host_link.invites().state(), InviteState::Cancelled);
    PGMP_ASSERT_EQ(host_link.invites().last_cancel_reason(), InviteCancelReason::Disconnected);
    PGMP_ASSERT_EQ(host_link.travel().state(), TravelState::Idle);
    PGMP_ASSERT(host_link.travel_generation() > generation_before);
    PGMP_ASSERT(!host_link.in_idle_lobby());
    PGMP_ASSERT(!host_link.fence().is_active());
}

void test_host_drop_abort_returns_client_to_menu() {
    FakeWorldBridge host_world;
    host_world.search_mode = true;
    FakeAvatarBridge host_avatar;
    WorldLink host_link(world_config(WorldRole::Host, 0), host_world, host_avatar);
    RoomModel host_room;
    MatchAuthority authority;
    MatchMirror mirror(SeatId::Client);
    HostRecoveryCoordinator host(authority, host_link, host_room);
    start_paused_ready_host(authority, mirror, host, 601u, 0x8888ull,
                            make_profile({60, 500}));
    host.on_peer_disconnected(PauseReason::PeerTransportLost);
    PGMP_ASSERT(!host.on_client_input_while_paused(1u));
    host.abort_match(AbortReason::HostAbandonedPaused, pgmp::pvp::test::lobby_map_path());
    PGMP_ASSERT_EQ(authority.state().outcome, MatchOutcome::Aborted);
    PGMP_ASSERT_EQ(authority.state().phase, DuelPhase::MatchEnd);
    PGMP_ASSERT_EQ(host.last_abort_reason(), AbortReason::HostAbandonedPaused);
    PGMP_ASSERT_EQ(host.phase(), RecoveryPhase::ReturningToLobby);
    PGMP_ASSERT(host_room.is_editable());
    PGMP_ASSERT(host_link.in_idle_lobby());
    PGMP_ASSERT_EQ(host.stale_input_buffer_size(), static_cast<size_t>(0));
    PGMP_ASSERT(is_zero_resume_token(host.client_resume_token()));

    std::vector<OutboundMsgV3> host_out;
    host.drain_outbound(host_out);
    OutboundMsgV3 abort_msg;
    OutboundMsgV3 lobby_msg;
    PGMP_ASSERT(find_outbound(host_out, MsgTypeV3::MatchAbort, &abort_msg));
    PGMP_ASSERT(find_outbound(host_out, MsgTypeV3::ReturnToLobby, &lobby_msg));
    MatchAbortV3 abort;
    ReturnToLobbyV3 lobby;
    PGMP_ASSERT(decode_payload(abort_msg.payload.data(), abort_msg.payload.size(), abort));
    PGMP_ASSERT(decode_payload(lobby_msg.payload.data(), lobby_msg.payload.size(), lobby));
    PGMP_ASSERT_EQ(abort.reason, static_cast<uint32_t>(AbortReason::HostAbandonedPaused));
    PGMP_ASSERT_EQ(lobby.lobby_map_path, pgmp::pvp::test::lobby_map_path());

    const std::string lobby_map = pgmp::pvp::test::lobby_map_path();
    FakeWorldBridge feed_world;
    FakeAvatarBridge feed_avatar;
    WorldLink feed_link(world_config(WorldRole::Host, 0), feed_world, feed_avatar);
    MatchAuthority feed_auth;
    MatchMirror seed_mirror(SeatId::Client);
    PGMP_ASSERT(feed_auth.start_match(602u, 0x9999ull, PvpMode::ModeA_Symmetric,
                                       make_profile({60, 500})));
    std::vector<OutboundMsgV3> seed_out;
    feed_auth.drain_outbound(seed_out);
    for (const OutboundMsgV3& msg : seed_out) {
        PGMP_ASSERT(feed_message(seed_mirror, msg));
    }
    std::vector<MirrorOutboundMsgV3> seed_mirror_out;
    seed_mirror.drain_outbound(seed_mirror_out);

    FakeWorldBridge client_world;
    client_world.current_map = "/Game/Maps/Menu";
    client_world.complete_open_immediately = false;
    FakeAvatarBridge client_avatar;
    WorldLink client_link(world_config(WorldRole::Client, 1), client_world, client_avatar);
    RoomModel client_room;
    client_room.lock_for_match();
    MatchMirror client_mirror(SeatId::Client);
    for (const OutboundMsgV3& msg : seed_out) {
        PGMP_ASSERT(feed_message(client_mirror, msg));
    }
    std::vector<MirrorOutboundMsgV3> client_mirror_out;
    client_mirror.drain_outbound(client_mirror_out);
    PGMP_ASSERT(client_mirror.has_state());
    ClientRecoveryCoordinator client(client_mirror, client_link, client_room);
    HelloAckV3 hello_ack;
    hello_ack.accepted = true;
    hello_ack.assigned_slot = 1;
    hello_ack.resume_token = generate_resume_token(602u, 1u, SeatId::Client, 1u);
    client.on_hello_ack(hello_ack);

    PGMP_ASSERT(client_link.begin_client_travel(lobby_map, 100));
    client_world.current_map = lobby_map;
    client_world.search_mode = false;
    PGMP_ASSERT(!client_link.tick_travel(150));
    PGMP_ASSERT(client_link.tick_travel(160));
    LobbyReadyV3 ready;
    PGMP_ASSERT(client_link.poll_lobby_ready(ready));
    PresenceBatchV3 batch;
    batch.samples.push_back(pgmp::pvp::test::make_presence_sample(
        0, 1.0f, 2.0f, 3.0f, 0.0f, 120));
    const AvatarSpec remote_spec = pgmp::pvp::test::make_avatar_spec(
        0, 11, kHostTintRgba, "Host");
    PGMP_ASSERT(client_link.ingest_presence(batch, 1, remote_spec));
    PGMP_ASSERT_EQ(client_avatar.active_count(), 1u);
    InviteOfferV3 pending_offer;
    pending_offer.invite_id = 8;
    pending_offer.settings_revision = 5;
    pending_offer.profile_hash = 0x12345678u;
    pending_offer.timeout_ms = 10000;
    PGMP_ASSERT(client_link.receive_invite(pending_offer, 200).ok);
    PGMP_ASSERT(client_link.invites().is_incoming());
    PGMP_ASSERT(client_mirror.has_state());

    int restore_calls = 0;
    client.set_restore_pre_session_sandbox_cb([&]() { ++restore_calls; });
    client.on_host_dropped_or_aborted("HostAbandonedPaused");
    PGMP_ASSERT_EQ(restore_calls, 1);
    PGMP_ASSERT_EQ(client.phase(), RecoveryPhase::ClientReturnedToMenu);
    PGMP_ASSERT(!client_mirror.has_state());
    PGMP_ASSERT_EQ(client_mirror.revision(), 0u);
    PGMP_ASSERT_EQ(client_mirror.pending_decision_id(), 0u);
    PGMP_ASSERT(!client_mirror.input_enabled());
    PGMP_ASSERT_EQ(client_avatar.active_count(), 0u);
    PGMP_ASSERT(!client_link.remote_avatar().has_proxy());
    PGMP_ASSERT_EQ(client_link.invites().state(), InviteState::Cancelled);
    PGMP_ASSERT_EQ(client_link.invites().last_cancel_reason(), InviteCancelReason::Disconnected);
    PGMP_ASSERT(client_room.is_editable());
    PGMP_ASSERT(!client_link.in_idle_lobby());
    PGMP_ASSERT(!client_link.fence().is_active());
    PGMP_ASSERT_EQ(client_link.travel().state(), TravelState::Idle);
    PGMP_ASSERT(!client.has_resume_token());
    PGMP_ASSERT(is_zero_resume_token(client.resume_token()));
    PGMP_ASSERT_EQ(client.last_host_abort_reason(), std::string("HostAbandonedPaused"));

    FakeWorldBridge abort_world;
    FakeAvatarBridge abort_avatar;
    WorldLink abort_link(world_config(WorldRole::Client, 1), abort_world, abort_avatar);
    RoomModel abort_room;
    MatchMirror abort_mirror(SeatId::Client);
    ClientRecoveryCoordinator abort_client(abort_mirror, abort_link, abort_room);
    int abort_restore = 0;
    abort_client.set_restore_pre_session_sandbox_cb([&]() { ++abort_restore; });
    MatchAbortV3 abort_packet;
    abort_packet.reason = static_cast<uint32_t>(AbortReason::TokenRejected);
    abort_client.on_match_abort(abort_packet);
    PGMP_ASSERT_EQ(abort_restore, 1);
    PGMP_ASSERT_EQ(abort_client.phase(), RecoveryPhase::ClientReturnedToMenu);
    PGMP_ASSERT(!abort_client.has_resume_token());
}

void test_unified_session_recovery_resume_token_binding() {
    FakeWorldBridge world;
    FakeAvatarBridge avatar_bridge;
    WorldLink world_link(world_config(WorldRole::Host, 0), world, avatar_bridge);
    RoomModel room;
    MatchAuthority authority;
    MatchMirror mirror(SeatId::Client);
    HostRecoveryCoordinator host(authority, world_link, room);
    start_paused_ready_host(authority, mirror, host, 901u, 0x7777ull,
                            make_profile({60, 500}));
    const ResumeToken token = host.client_resume_token();
    PGMP_ASSERT(!is_zero_resume_token(token));

    SessionConfigV3 host_cfg;
    host_cfg.role = RoleV3::Host;
    host_cfg.player_name = "Hostess";
    host_cfg.capabilities = kCapRequiredAll;
    host_cfg.required_capabilities = kCapRequiredAll;
    host_cfg.host_epoch = authority.epoch();
    host.bind_session_config(host_cfg);
    PGMP_ASSERT_EQ(host_cfg.host_issued_resume_token, token);
    PGMP_ASSERT_EQ(host_cfg.expected_resume_token, token);

    SessionConfigV3 client_cfg;
    client_cfg.role = RoleV3::Client;
    client_cfg.player_name = "Drinker";
    client_cfg.capabilities = kCapRequiredAll;
    client_cfg.game_build = kGameBuildSig;
    client_cfg.client_nonce = 0x123456789ull;

    auto run_handshake = [](SessionV3& host_session, SessionV3& client_session) {
        PGMP_ASSERT(host_session.begin());
        PGMP_ASSERT(client_session.begin());
        for (int i = 0; i < 20; ++i) {
            host_session.pump();
            client_session.pump();
            if (host_session.state() != SessionStateV3::Handshaking &&
                client_session.state() != SessionStateV3::Handshaking) {
                break;
            }
        }
    };

    {
        TokenBytePipe pipe;
        SessionV3 host_session(host_cfg, &pipe.endpoint_a);
        SessionV3 client_session(client_cfg, &pipe.endpoint_b);
        run_handshake(host_session, client_session);
        PGMP_ASSERT_EQ(host_session.state(), SessionStateV3::Active);
        PGMP_ASSERT_EQ(client_session.state(), SessionStateV3::Active);
        PGMP_ASSERT(host_session.resume_token() == token);
        PGMP_ASSERT(client_session.resume_token() == token);
        PGMP_ASSERT_EQ(client_session.assigned_slot(), 1u);
    }

    {
        TokenBytePipe pipe;
        SessionConfigV3 reconnect_cfg = client_cfg;
        reconnect_cfg.resume_token = token;
        SessionV3 host_session(host_cfg, &pipe.endpoint_a);
        SessionV3 client_session(reconnect_cfg, &pipe.endpoint_b);
        run_handshake(host_session, client_session);
        PGMP_ASSERT_EQ(host_session.state(), SessionStateV3::Active);
        PGMP_ASSERT_EQ(client_session.state(), SessionStateV3::Active);
        PGMP_ASSERT(host_session.resume_token() == token);
        PGMP_ASSERT(client_session.resume_token() == token);
    }

    {
        TokenBytePipe pipe;
        SessionConfigV3 bad_cfg = client_cfg;
        bad_cfg.resume_token = token;
        bad_cfg.resume_token[15] ^= 0x5Au;
        SessionV3 host_session(host_cfg, &pipe.endpoint_a);
        SessionV3 client_session(bad_cfg, &pipe.endpoint_b);
        run_handshake(host_session, client_session);
        PGMP_ASSERT_EQ(host_session.state(), SessionStateV3::Rejected);
        PGMP_ASSERT_EQ(client_session.state(), SessionStateV3::Rejected);
        PGMP_ASSERT_EQ(host_session.reject_reason(), RejectReasonV3::InvalidResumeToken);
        PGMP_ASSERT_EQ(client_session.reject_reason(), RejectReasonV3::InvalidResumeToken);
    }
}

void test_match_completion_and_lobby_reinvite_gate() {
    const std::string lobby_map = pgmp::pvp::test::lobby_map_path();
    auto run_scenario = [&](GlassStrategy strategy, int32_t alcohol_max, MatchOutcome desired) {
        uint64_t chosen_seed = 0;
        PGMP_ASSERT(find_outcome_seed(strategy, alcohol_max, desired, chosen_seed));

    FakeWorldBridge host_world;
    host_world.search_mode = true;
    FakeAvatarBridge host_avatar;
    WorldLink host_link(world_config(WorldRole::Host, 0), host_world, host_avatar);
    RoomModel host_room;
    MatchAuthority authority;
    MatchMirror host_mirror(SeatId::Client);
    HostRecoveryCoordinator host(authority, host_link, host_room);
    PGMP_ASSERT(authority.start_match(701u, chosen_seed, PvpMode::ModeA_Symmetric,
                                       make_profile({alcohol_max, 500})));
    std::vector<OutboundMsgV3> initial;
    authority.drain_outbound(initial);
    for (const OutboundMsgV3& msg : initial) {
        PGMP_ASSERT(feed_message(host_mirror, msg));
    }
    std::vector<MirrorOutboundMsgV3> mirror_out;
    host_mirror.drain_outbound(mirror_out);
    host.on_match_started(701u, authority.epoch(), 1000, 0xCAFE1234ull);

    FakeWorldBridge client_world;
    client_world.current_map = "/Game/Maps/Menu";
    client_world.complete_open_immediately = false;
    FakeAvatarBridge client_avatar;
    WorldLink client_link(world_config(WorldRole::Client, 1), client_world, client_avatar);
    RoomModel client_room;
    MatchMirror client_mirror(SeatId::Client);
    ClientRecoveryCoordinator client(client_mirror, client_link, client_room);
    HelloAckV3 hello_ack;
    hello_ack.accepted = true;
    hello_ack.assigned_slot = 1;
    hello_ack.resume_token = host.client_resume_token();
    client.on_hello_ack(hello_ack);

    uint32_t key = 0x6000u;
    const MatchOutcome outcome = drive_to_outcome(authority, host_mirror, strategy, key);
    PGMP_ASSERT_EQ(outcome, desired);
    PGMP_ASSERT(outcome != MatchOutcome::Ongoing);
    PGMP_ASSERT(outcome != MatchOutcome::Aborted);
    client_mirror = host_mirror;
    client_mirror.drain_outbound(mirror_out);

    host.on_match_completed(lobby_map);
    PGMP_ASSERT_EQ(host.phase(), RecoveryPhase::ReturningToLobby);
    PGMP_ASSERT(host_room.is_editable());
    PGMP_ASSERT(host_link.in_idle_lobby());
    PGMP_ASSERT(is_zero_resume_token(host.client_resume_token()));

    std::vector<OutboundMsgV3> coord_out;
    host.drain_outbound(coord_out);
    OutboundMsgV3 lobby_msg;
    PGMP_ASSERT(find_outbound(coord_out, MsgTypeV3::ReturnToLobby, &lobby_msg));
    ReturnToLobbyV3 return_msg;
    PGMP_ASSERT(decode_payload(lobby_msg.payload.data(), lobby_msg.payload.size(), return_msg));
    PGMP_ASSERT_EQ(return_msg.lobby_map_path, lobby_map);

    InviteOfferV3 blocked_offer;
    const InviteResult early_host_invite = host_link.send_invite(2000, blocked_offer);
    PGMP_ASSERT(!early_host_invite.ok);
    PGMP_ASSERT_EQ(early_host_invite.error, InviteError::PeerNotReady);

    const uint32_t generation_before_return = client_link.travel_generation();
    client.on_return_to_lobby(return_msg, 3000);
    PGMP_ASSERT_EQ(client.phase(), RecoveryPhase::ReturningToLobby);
    PGMP_ASSERT(client_room.is_editable());
    PGMP_ASSERT(!client_mirror.has_state());
    PGMP_ASSERT(!client.has_resume_token());
    PGMP_ASSERT_EQ(client_link.travel().state(), TravelState::TravelRequested);
    PGMP_ASSERT_EQ(client_link.travel_generation(), generation_before_return + 1u);
    PGMP_ASSERT(client_link.fence().is_active());

    const InviteResult still_early = host_link.send_invite(3100, blocked_offer);
    PGMP_ASSERT(!still_early.ok);
    PGMP_ASSERT_EQ(still_early.error, InviteError::PeerNotReady);
    InviteOfferV3 premature_offer;
    premature_offer.invite_id = 99;
    premature_offer.settings_revision = 5;
    premature_offer.profile_hash = 0x12345678u;
    premature_offer.timeout_ms = 10000;
    const InviteResult premature_client = client_link.receive_invite(premature_offer, 3100);
    PGMP_ASSERT(!premature_client.ok);
    PGMP_ASSERT_EQ(premature_client.error, InviteError::NotInLobby);

    client_world.current_map = lobby_map;
    client_world.search_mode = false;
    PGMP_ASSERT(!client_link.tick_travel(3200));
    PGMP_ASSERT(client_link.tick_travel(3300));
    LobbyReadyV3 ready;
    PGMP_ASSERT(client.poll_lobby_ready(ready));
    PGMP_ASSERT_EQ(ready.map_path, lobby_map);
    PGMP_ASSERT_EQ(ready.travel_generation, client_link.travel_generation());
    PGMP_ASSERT_EQ(client.phase(), RecoveryPhase::LobbyIdle);
    PGMP_ASSERT(client_link.in_idle_lobby());

    const InviteResult before_host_ready = host_link.send_invite(3400, blocked_offer);
    PGMP_ASSERT(!before_host_ready.ok);
    PGMP_ASSERT_EQ(before_host_ready.error, InviteError::PeerNotReady);
    host.on_lobby_ready(ready);
    PGMP_ASSERT_EQ(host.phase(), RecoveryPhase::LobbyIdle);

    InviteOfferV3 offer;
    PGMP_ASSERT(host_link.send_invite(3500, offer).ok);
    PGMP_ASSERT(offer.invite_id != 0);
    PGMP_ASSERT_EQ(offer.settings_revision, 5u);
    PGMP_ASSERT_EQ(offer.profile_hash, 0x12345678u);
    PGMP_ASSERT(client_link.receive_invite(offer, 3510).ok);
    PGMP_ASSERT(client_link.invites().is_incoming());
    InviteResponseV3 response;
    PGMP_ASSERT(client_link.accept_invite(3520, response).ok);
    PGMP_ASSERT(response.accepted);
    PGMP_ASSERT_EQ(response.invite_id, offer.invite_id);
    PGMP_ASSERT(host_link.receive_invite_response(response, 3530).ok);
    PGMP_ASSERT_EQ(host_link.invites().state(), InviteState::Accepted);
    PGMP_ASSERT_EQ(client_link.invites().state(), InviteState::Accepted);
    };
    run_scenario(GlassStrategy::HostLowClientHigh, 6, MatchOutcome::HostWin);
    run_scenario(GlassStrategy::BothHigh, 6, MatchOutcome::Draw);
}

void test_travel_same_map_skips_reload_and_accepts_short_names() {
    {
        FakeWorldBridge world;
        world.current_map = "/Game/Bacchus/Maps/Sandbox/MainGame/LV_Sandbox_MainGame";
        world.search_mode = false;
        TravelCoordinator travel(world);
        travel.set_timeout_ms(5000);
        PGMP_ASSERT(travel.begin_travel(world.current_map, 1000));
        PGMP_ASSERT_EQ(world.open_calls, uint64_t{0});
        PGMP_ASSERT_EQ(travel.state(), TravelState::TravelRequested);
        PGMP_ASSERT(!travel.tick(1100));
        PGMP_ASSERT_EQ(world.open_calls, uint64_t{0});
        PGMP_ASSERT_EQ(world.start_search_calls, uint64_t{1});
        PGMP_ASSERT_EQ(travel.state(), TravelState::AwaitingWorldReady);
        PGMP_ASSERT(travel.tick(1200));
        PGMP_ASSERT_EQ(travel.state(), TravelState::Ready);
        LobbyReadyV3 ready;
        PGMP_ASSERT(travel.poll_ready(ready));
        PGMP_ASSERT_EQ(ready.map_path,
                       std::string("/Game/Bacchus/Maps/Sandbox/MainGame/LV_Sandbox_MainGame"));
    }
    {
        FakeWorldBridge world;
        world.current_map = "LV_Sandbox_MainGame";
        world.search_mode = true;
        TravelCoordinator travel(world);
        PGMP_ASSERT(travel.begin_travel(
            "/Game/Bacchus/Maps/Sandbox/MainGame/LV_Sandbox_MainGame", 1000));
        PGMP_ASSERT_EQ(world.open_calls, uint64_t{0});
        PGMP_ASSERT(travel.tick(1100));
        PGMP_ASSERT_EQ(travel.state(), TravelState::Ready);
        PGMP_ASSERT_EQ(world.start_search_calls, uint64_t{0});
    }
    {
        FakeWorldBridge world;
        world.current_map = "/Game/Bacchus/Maps/Sandbox/MainGame/LV_Sandbox_MainGame";
        world.main_game = true;
        TravelCoordinator travel(world);
        PGMP_ASSERT(travel.begin_travel(world.current_map, 1000));
        PGMP_ASSERT_EQ(world.open_calls, uint64_t{1});
        PGMP_ASSERT_EQ(travel.state(), TravelState::TravelRequested);
    }
    {
        FakeWorldBridge world;
        world.current_map = "Menu";
        TravelCoordinator travel(world);
        PGMP_ASSERT(travel.begin_travel(
            "/Game/Bacchus/Maps/Sandbox/MainGame/LV_Sandbox_MainGame", 1000));
        PGMP_ASSERT_EQ(world.open_calls, uint64_t{1});
        PGMP_ASSERT_EQ(travel.state(), TravelState::TravelRequested);
    }
}

} // namespace

void run_reconnect_tests() {
    test_disconnect_every_phase_and_heartbeat();
    test_resume_token_validation_and_duplicates();
    test_resync_ack_gating_and_exact_state_preservation();
    test_fresh_process_reconnect_and_round_finish();
    test_mid_travel_disconnect_cleanup();
    test_host_drop_abort_returns_client_to_menu();
    test_unified_session_recovery_resume_token_binding();
    test_match_completion_and_lobby_reinvite_gate();
    test_travel_same_map_skips_reload_and_accepts_short_names();
    std::printf("[PASS] reconnect recovery tests\n");
}

#ifdef PGMP_RECONNECT_TEST_MAIN
int main() {
    try {
        run_reconnect_tests();
        return 0;
    } catch (const std::exception& exc) {
        std::fprintf(stderr, "reconnect: FAIL: %s\n", exc.what());
        return 1;
    }
}
#endif
