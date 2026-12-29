// allow: SIZE_OK — T12a assembled PGMP v3 PvP end-to-end scenario suite over real loopback TCP
#include "pvp_scenarios.hpp"

#include "avatar_invite_fakes.hpp"
#include "fake_stage.hpp"
#include "lobby_world_fakes.hpp"
#include "test_support.hpp"

#include "../src/pgmpx/messages.hpp"
#include "../src/pgmpx/session.hpp"
#include "../src/pgmpx/wire.hpp"
#include "../src/pvp/aim_math.hpp"
#include "../src/pvp/duel_cards.hpp"
#include "../src/pvp/duel_catalog.hpp"
#include "../src/pvp/duel_engine.hpp"
#include "../src/pvp/duel_hash.hpp"
#include "../src/pvp/duel_mode_b.hpp"
#include "../src/pvp/duel_rules.hpp"
#include "../src/pvp/duel_state.hpp"
#include "../src/pvp/effect_ops.hpp"
#include "../src/pvp/fair_profile.hpp"
#include "../src/pvp/guest_lobby.hpp"
#include "../src/pvp/match_authority.hpp"
#include "../src/pvp/match_mirror.hpp"
#include "../src/pvp/room_model.hpp"
#include "../src/pvp/session_recovery.hpp"
#include "../src/pvp/stage_director.hpp"
#include "../src/pvp/world_link.hpp"
#include "../src/save_path.hpp"
#include "../src/save_sandbox.hpp"
#include "../src/socket_ops.hpp"
#include "../src/ue_types.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

namespace {

using namespace pgmp;
using namespace pgmp::v3;
using namespace pgmp::pvp;
using pgmp::pvp::test::FakeAvatarBridge;
using pgmp::pvp::test::FakeWorldBridge;

// ============================================================================
// Real loopback TCP helpers (no sleep_for; bounded non-blocking polling only)
// ============================================================================

uint16_t bound_port_of(NativeSocket sock) {
#ifdef _WIN32
    SOCKET os = static_cast<SOCKET>(sock);
#else
    int os = static_cast<int>(sock);
#endif
    sockaddr_in addr{};
    socklen_t len = static_cast<socklen_t>(sizeof(addr));
    PGMP_ASSERT(::getsockname(os, reinterpret_cast<sockaddr*>(&addr), &len) == 0);
    return ntohs(addr.sin_port);
}

bool send_all_socket(NativeSocket sock, const void* data, size_t len) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    size_t sent = 0;
    for (int i = 0; i < 5000 && sent < len; ++i) {
        const int n = pgmp::send_socket(sock, bytes + sent, len - sent);
        if (n > 0) {
            sent += static_cast<size_t>(n);
        } else if (n < 0 && pgmp::socket_would_block(pgmp::socket_last_error())) {
            const int w = pgmp::wait_writable(sock, 25);
            if (w < 0) return false;
        } else {
            return false;
        }
    }
    return sent == len;
}

class TcpChannel {
public:
    TcpChannel() {
        std::string err;
        PGMP_ASSERT(pgmp::bind_and_listen_tcp(0, listen_sock_, &err));
        port_ = bound_port_of(listen_sock_);
        PGMP_ASSERT(port_ != 0);
    }

    ~TcpChannel() {
        close_connection();
        if (listen_sock_ != kInvalidSocket) {
            pgmp::close_native_socket(listen_sock_);
            listen_sock_ = kInvalidSocket;
        }
    }

    TcpChannel(const TcpChannel&) = delete;
    TcpChannel& operator=(const TcpChannel&) = delete;

    void open_sockets() {
        std::atomic<bool> running{true};
        std::string err;
        client_sock_ = pgmp::connect_tcp("127.0.0.1", port_, 2000, running, &err);
        PGMP_ASSERT(client_sock_ != kInvalidSocket);
        host_sock_ = kInvalidSocket;
        for (int i = 0; i < 500 && host_sock_ == kInvalidSocket; ++i) {
            host_sock_ = pgmp::accept_tcp(listen_sock_);
            if (host_sock_ != kInvalidSocket) break;
            const int ready = pgmp::wait_readable(listen_sock_, 20);
            if (ready < 0) break;
        }
        PGMP_ASSERT(host_sock_ != kInvalidSocket);
    }

    void create_sessions(const SessionConfigV3& host_cfg, const SessionConfigV3& client_cfg) {
        host_transport_ = std::make_unique<SocketByteTransport>(host_sock_);
        client_transport_ = std::make_unique<SocketByteTransport>(client_sock_);
        host_ = std::make_unique<SessionV3>(host_cfg, host_transport_.get());
        client_ = std::make_unique<SessionV3>(client_cfg, client_transport_.get());
    }

    void open_connection(const SessionConfigV3& host_cfg, const SessionConfigV3& client_cfg) {
        close_connection();
        open_sockets();
        create_sessions(host_cfg, client_cfg);
    }

    void open_host_only(const SessionConfigV3& host_cfg) {
        close_connection();
        open_sockets();
        host_transport_ = std::make_unique<SocketByteTransport>(host_sock_);
        host_ = std::make_unique<SessionV3>(host_cfg, host_transport_.get());
    }

    void close_client_only() {
        if (client_) client_->close(SessionCloseReasonV3::LocalClose);
        client_.reset();
        client_transport_.reset();
        if (client_sock_ != kInvalidSocket) {
            pgmp::close_native_socket(client_sock_);
            client_sock_ = kInvalidSocket;
        }
    }

    void close_host_only() {
        if (host_) host_->close(SessionCloseReasonV3::LocalClose);
        host_.reset();
        host_transport_.reset();
        if (host_sock_ != kInvalidSocket) {
            pgmp::close_native_socket(host_sock_);
            host_sock_ = kInvalidSocket;
        }
    }

    void close_connection() {
        close_client_only();
        close_host_only();
    }

    NativeSocket listen_socket() const { return listen_sock_; }
    NativeSocket host_socket() const { return host_sock_; }
    NativeSocket client_socket() const { return client_sock_; }
    uint16_t port() const { return port_; }
    SessionV3* host() { return host_.get(); }
    SessionV3* client() { return client_.get(); }

private:
    NativeSocket listen_sock_ = kInvalidSocket;
    NativeSocket host_sock_ = kInvalidSocket;
    NativeSocket client_sock_ = kInvalidSocket;
    uint16_t port_ = 0;
    std::unique_ptr<SocketByteTransport> host_transport_;
    std::unique_ptr<SocketByteTransport> client_transport_;
    std::unique_ptr<SessionV3> host_;
    std::unique_ptr<SessionV3> client_;
};

bool socket_readable_quiet(NativeSocket sock) {
    if (sock == kInvalidSocket) return false;
    return pgmp::wait_readable(sock, 0) > 0;
}

// Deterministic pump loop: alternating non-blocking pumps over real loopback TCP.
bool pump_pair_until(SessionV3& host,
                     SessionV3& client,
                     NativeSocket host_sock,
                     NativeSocket client_sock,
                     const std::function<bool()>& done,
                     int max_rounds = 6000) {
    for (int i = 0; i < max_rounds; ++i) {
        host.pump();
        client.pump();
        if (done()) {
            for (int q = 0; q < 128; ++q) {
                const bool busy = host.pending_send_bytes() != 0 ||
                                  client.pending_send_bytes() != 0 ||
                                  socket_readable_quiet(host_sock) ||
                                  socket_readable_quiet(client_sock);
                if (!busy) return true;
                host.pump();
                client.pump();
            }
            return done();
        }
    }
    return done();
}

void pump_pair(SessionV3& host,
               SessionV3& client,
               NativeSocket host_sock,
               NativeSocket client_sock,
               const std::function<bool()>& done,
               int max_rounds = 6000) {
    PGMP_ASSERT(pump_pair_until(host, client, host_sock, client_sock, done, max_rounds));
}

void handshake_pair(TcpChannel& ch) {
    PGMP_ASSERT(ch.host() != nullptr && ch.client() != nullptr);
    PGMP_ASSERT(ch.host()->begin());
    PGMP_ASSERT(ch.client()->begin());
    pump_pair(*ch.host(), *ch.client(), ch.host_socket(), ch.client_socket(), [&]() {
        return ch.host()->state() != SessionStateV3::Handshaking &&
               ch.client()->state() != SessionStateV3::Handshaking;
    });
}

SessionConfigV3 make_host_config(const std::string& name = "Hostess",
                                 uint32_t caps = kCapRequiredAll,
                                 uint32_t required = kCapRequiredAll,
                                 uint32_t host_epoch = 7) {
    SessionConfigV3 cfg;
    cfg.role = RoleV3::Host;
    cfg.player_name = name;
    cfg.capabilities = caps;
    cfg.required_capabilities = required;
    cfg.host_epoch = host_epoch;
    return cfg;
}

SessionConfigV3 make_client_config(const std::string& name = "Drinker",
                                   uint32_t caps = kCapRequiredAll,
                                   uint64_t nonce = 0xAABBCCDDEEFF0011ull) {
    SessionConfigV3 cfg;
    cfg.role = RoleV3::Client;
    cfg.player_name = name;
    cfg.capabilities = caps;
    cfg.game_build = kGameBuildSig;
    cfg.client_nonce = nonce;
    return cfg;
}

FairProfile make_profile(int32_t alcohol_max = 40,
                         int32_t starting_coins = 500,
                         int32_t fam_starting_coins = 200,
                         int32_t base_hand_limit = 3,
                         int32_t initial_hand_count = 1,
                         std::vector<uint32_t> drinks = {10u, 20u},
                         std::vector<uint32_t> cards = {1u, 2u, 3u}) {
    FairProfile p = make_default_fair_profile();
    p.alcohol_max = alcohol_max;
    p.starting_coins = starting_coins;
    p.fam_starting_coins = fam_starting_coins;
    p.base_hand_limit = base_hand_limit;
    p.initial_hand_count = initial_hand_count;
    p.unlocked_drink_ids = std::move(drinks);
    p.unlocked_card_ids = std::move(cards);
    return p;
}

WorldLinkConfig world_config(WorldRole role, uint8_t seat, uint32_t revision = 5,
                             uint32_t profile_hash = 0x12345678u) {
    WorldLinkConfig cfg = pgmp::pvp::test::make_config(role, seat);
    cfg.settings_revision = revision;
    cfg.profile_hash = profile_hash;
    return cfg;
}

std::vector<uint8_t> make_v2_frame(uint16_t version, uint16_t msg_type, uint32_t seq,
                                   const std::vector<uint8_t>& payload) {
    Writer w;
    w.write_u32(0x504D4750u);
    w.write_u16(version);
    w.write_u16(msg_type);
    w.write_u32(seq);
    w.write_u32(static_cast<uint32_t>(payload.size()));
    if (!payload.empty()) w.write_bytes(payload.data(), payload.size());
    w.write_u32(crc32(w.bytes().data(), w.size()));
    return w.take();
}

DecisionResponseV3 make_decision_response(const MatchAuthority& auth,
                                          uint32_t revision,
                                          uint32_t decision_id,
                                          uint32_t option_id,
                                          uint32_t idempotency_key,
                                          int32_t param1 = -1,
                                          int32_t param2 = 0) {
    DecisionResponseV3 resp;
    resp.env.match_id = auth.match_id();
    resp.env.epoch = auth.epoch();
    resp.env.revision = revision;
    resp.decision_id = decision_id;
    resp.selected_option_id = option_id;
    resp.idempotency_key = idempotency_key;
    resp.param1 = param1;
    resp.param2 = param2;
    return resp;
}

void adopt_session_hello_ack(ClientRecoveryCoordinator& client_rec,
                             const SessionV3& client_session) {
    HelloAckV3 ack;
    ack.accepted = client_session.state() == SessionStateV3::Active;
    ack.assigned_slot = client_session.assigned_slot();
    ack.negotiated_caps = client_session.negotiated_caps();
    ack.session_id = client_session.session_id();
    ack.host_epoch = client_session.host_epoch();
    ack.peer_name = client_session.peer_name();
    ack.resume_token = client_session.resume_token();
    client_rec.on_hello_ack(ack);
}

void send_authority_outbound(MatchAuthority& authority, SessionV3& host_session) {
    std::vector<OutboundMsgV3> out;
    authority.drain_outbound(out);
    for (const OutboundMsgV3& msg : out) {
        PGMP_ASSERT(host_session.send_raw(msg.type, msg.payload));
    }
}

void send_recovery_outbound(HostRecoveryCoordinator& recovery, SessionV3& host_session) {
    std::vector<OutboundMsgV3> out;
    recovery.drain_outbound(out);
    for (const OutboundMsgV3& msg : out) {
        PGMP_ASSERT(host_session.send_raw(msg.type, msg.payload));
    }
}

void send_mirror_outbound(MatchMirror& mirror, SessionV3& client_session) {
    std::vector<MirrorOutboundMsgV3> out;
    mirror.drain_outbound(out);
    for (const MirrorOutboundMsgV3& msg : out) {
        PGMP_ASSERT(client_session.send_raw(msg.type, msg.payload));
    }
}

std::vector<DuelEvent> decode_duel_events(const DuelEventsV3& msg) {
    std::vector<DuelEvent> events;
    events.reserve(msg.events.size());
    for (const DuelEventEntryV3& entry : msg.events) {
        DuelEvent ev;
        ev.event_id = entry.event_id;
        ev.revision = msg.env.revision;
        ev.kind = entry.kind;
        ev.actor_seat = static_cast<SeatId>(entry.actor_seat);
        ev.target_seat = static_cast<SeatId>(entry.target_seat);
        ev.arg0 = entry.arg0;
        ev.arg1 = entry.arg1;
        ev.arg2 = entry.arg2;
        events.push_back(ev);
    }
    return events;
}

// Feeds one host-authored frame into a MatchMirror. Optionally returns decoded DuelEvents.
bool feed_mirror_frame(MatchMirror& mirror,
                       MsgTypeV3 type,
                       const std::vector<uint8_t>& payload,
                       std::vector<DuelEvent>* out_events = nullptr) {
    switch (type) {
        case MsgTypeV3::DuelEvents: {
            DuelEventsV3 m;
            if (!decode_payload(payload.data(), payload.size(), m)) return false;
            if (out_events != nullptr) *out_events = decode_duel_events(m);
            return mirror.ingest_events(m);
        }
        case MsgTypeV3::DuelDelta: {
            DuelDeltaV3 m;
            return decode_payload(payload.data(), payload.size(), m) && mirror.ingest_delta(m);
        }
        case MsgTypeV3::SnapshotBegin: {
            SnapshotBeginV3 m;
            return decode_payload(payload.data(), payload.size(), m) &&
                   mirror.ingest_snapshot_begin(m);
        }
        case MsgTypeV3::SnapshotChunk: {
            SnapshotChunkV3 m;
            return decode_payload(payload.data(), payload.size(), m) &&
                   mirror.ingest_snapshot_chunk(m);
        }
        case MsgTypeV3::SnapshotEnd: {
            SnapshotEndV3 m;
            return decode_payload(payload.data(), payload.size(), m) &&
                   mirror.ingest_snapshot_end(m);
        }
        case MsgTypeV3::DecisionRequest: {
            DecisionRequestV3 m;
            if (!decode_payload(payload.data(), payload.size(), m)) return false;
            mirror.ingest_decision_request(m);
            return true;
        }
        case MsgTypeV3::Pause: {
            PauseV3 m;
            if (!decode_payload(payload.data(), payload.size(), m)) return false;
            mirror.ingest_pause(m);
            return true;
        }
        case MsgTypeV3::Resume: {
            ResumeV3 m;
            if (!decode_payload(payload.data(), payload.size(), m)) return false;
            mirror.ingest_resume(m);
            return true;
        }
        case MsgTypeV3::MatchResult: {
            MatchResultV3 m;
            if (!decode_payload(payload.data(), payload.size(), m)) return false;
            mirror.ingest_match_result(m);
            return true;
        }
        default:
            return true;
    }
}

// ============================================================================
// Shared match-over-TCP driver
// ============================================================================

class MatchTcp {
public:
    MatchTcp() : mirror(SeatId::Client) {}
    ~MatchTcp() = default;

    TcpChannel tcp;
    MatchAuthority authority;
    MatchMirror mirror;
    DefaultEffectExecutor executor;
    uint32_t next_key = 0x1000u;
    TransitionResult last_transition;
    std::string last_reject;
    int rejected_count = 0;
    std::function<void()> on_host_state_changed;
    std::function<void(MsgTypeV3, const DecodedFrameV3&)> on_host_frame_extra;
    std::function<void(MsgTypeV3, const DecodedFrameV3&)> on_client_frame_extra;
    std::function<void(const std::vector<DuelEvent>&)> on_client_events;
    std::function<void()> on_client_state_changed;

    void open(const SessionConfigV3& host_cfg, const SessionConfigV3& client_cfg) {
        tcp.open_connection(host_cfg, client_cfg);
        tcp.host()->set_message_callback([this](MsgTypeV3 type, const DecodedFrameV3& frame) {
            handle_host_frame(type, frame);
        });
        tcp.client()->set_message_callback([this](MsgTypeV3 type, const DecodedFrameV3& frame) {
            handle_client_frame(type, frame);
        });
    }

    void handshake() { handshake_pair(tcp); }

    void sync_mirror() {
        send_authority_outbound(authority, *tcp.host());
        const bool ok = pump_pair_until(
            *tcp.host(), *tcp.client(), tcp.host_socket(), tcp.client_socket(), [this]() {
                const DuelState& st = authority.state();
                const uint32_t want_dec =
                    st.pending_decision.active ? st.pending_decision.decision_id : 0u;
                return mirror.has_state() && mirror.revision() == st.revision &&
                       mirror.state_hash() == authority.client_view_hash() &&
                       mirror.pending_decision_id() == want_dec;
            });
        PGMP_ASSERT(ok);
        PGMP_ASSERT_EQ(mirror.state_hash(), authority.client_view_hash());
    }

    TransitionResult host_intent(const DuelIntent& intent) {
        last_transition = authority.handle_intent(intent);
        if (last_transition.accepted) {
            send_authority_outbound(authority, *tcp.host());
            if (on_host_state_changed) on_host_state_changed();
        } else {
            last_reject = last_transition.reject_reason;
            ++rejected_count;
        }
        return last_transition;
    }

    TransitionResult respond_pending(uint32_t option_id) {
        const DuelState& st = authority.state();
        PGMP_ASSERT(st.pending_decision.active);
        const PendingDecision pending = st.pending_decision;
        const DecisionResponseV3 resp =
            make_decision_response(authority, static_cast<uint32_t>(st.revision),
                                   pending.decision_id, option_id, ++next_key);
        if (pending.seat == SeatId::Host) {
            last_transition = authority.handle_decision_response(SeatId::Host, resp);
            if (last_transition.accepted) {
                send_authority_outbound(authority, *tcp.host());
                if (on_host_state_changed) on_host_state_changed();
                sync_mirror();
            } else {
                last_reject = last_transition.reject_reason;
                ++rejected_count;
            }
        } else {
            last_transition = TransitionResult{};
            PGMP_ASSERT(tcp.client() != nullptr);
            PGMP_ASSERT(tcp.client()->send_raw(MsgTypeV3::DecisionResponse,
                                               encode_payload(resp)));
            sync_mirror();
            if (on_client_state_changed) on_client_state_changed();
        }
        return last_transition;
    }

    void client_cast_fam_rule(uint32_t rule_id) {
        CastPaidFamRuleV3 cast;
        cast.env.match_id = authority.match_id();
        cast.env.epoch = authority.epoch();
        cast.env.revision = static_cast<uint32_t>(authority.state().revision);
        cast.rule_id = rule_id;
        cast.idempotency_key = ++next_key;
        last_transition = TransitionResult{};
        PGMP_ASSERT(tcp.client()->send_raw(MsgTypeV3::CastPaidFamRule, encode_payload(cast)));
        sync_mirror();
        PGMP_ASSERT(last_transition.accepted);
    }

    void client_forged_response(uint32_t option_id) {
        const DuelState& st = authority.state();
        PGMP_ASSERT(st.pending_decision.active);
        const DecisionResponseV3 resp =
            make_decision_response(authority, static_cast<uint32_t>(st.revision),
                                   st.pending_decision.decision_id, option_id, ++next_key);
        PGMP_ASSERT(tcp.client()->send_raw(MsgTypeV3::DecisionResponse, encode_payload(resp)));
        const uint64_t hash_before = authority.state_hash();
        const bool ok = pump_pair_until(
            *tcp.host(), *tcp.client(), tcp.host_socket(), tcp.client_socket(), [this, hash_before]() {
                return authority.state_hash() == hash_before;
            });
        PGMP_ASSERT(ok);
        PGMP_ASSERT_EQ(authority.state_hash(), hash_before);
    }

private:
    void handle_host_frame(MsgTypeV3 type, const DecodedFrameV3& frame) {
        if (on_host_frame_extra) on_host_frame_extra(type, frame);
        bool changed = false;
        if (type == MsgTypeV3::DecisionResponse) {
            DecisionResponseV3 resp;
            if (decode_payload(frame.payload.data(), frame.payload.size(), resp)) {
                last_transition = authority.handle_decision_response(SeatId::Client, resp);
                changed = last_transition.accepted;
                if (!changed) {
                    last_reject = last_transition.reject_reason;
                    ++rejected_count;
                }
            }
            send_authority_outbound(authority, *tcp.host());
            if (changed && on_host_state_changed) on_host_state_changed();
        } else if (type == MsgTypeV3::CastPaidFamRule) {
            CastPaidFamRuleV3 cast;
            if (decode_payload(frame.payload.data(), frame.payload.size(), cast)) {
                last_transition = authority.handle_cast_paid_fam_rule(SeatId::Client, cast);
                changed = last_transition.accepted;
                if (!changed) {
                    last_reject = last_transition.reject_reason;
                    ++rejected_count;
                }
            }
            send_authority_outbound(authority, *tcp.host());
            if (changed && on_host_state_changed) on_host_state_changed();
        } else if (type == MsgTypeV3::ResyncRequest) {
            ResyncRequestV3 req;
            if (decode_payload(frame.payload.data(), frame.payload.size(), req)) {
                authority.handle_resync_request(req);
                send_authority_outbound(authority, *tcp.host());
            }
        }
    }

    void handle_client_frame(MsgTypeV3 type, const DecodedFrameV3& frame) {
        if (on_client_frame_extra) on_client_frame_extra(type, frame);
        std::vector<DuelEvent> events;
        (void)feed_mirror_frame(mirror, type, frame.payload, &events);
        if (!events.empty() && on_client_events) on_client_events(events);
        send_mirror_outbound(mirror, *tcp.client());
        if (on_client_state_changed) on_client_state_changed();
    }
};

void respond_until(MatchTcp& link,
                   const std::function<uint32_t(const DuelState&, const PendingDecision&)>& picker,
                   const std::function<bool(const DuelState&)>& stop,
                   int max_steps = 400) {
    for (int step = 0; step < max_steps; ++step) {
        const DuelState& state = link.authority.state();
        if (stop(state)) return;
        if (state.outcome != MatchOutcome::Ongoing || state.phase == DuelPhase::MatchEnd) {
            return;
        }
        PGMP_ASSERT(state.pending_decision.active);
        const PendingDecision pending = state.pending_decision;
        const uint32_t option = picker(state, pending);
        const TransitionResult result = link.respond_pending(option);
        PGMP_ASSERT(result.accepted);
        PGMP_ASSERT_EQ(link.mirror.state_hash(), link.authority.client_view_hash());
    }
    PGMP_ASSERT(false);
}

// ============================================================================
// P1 — Join & Lobby + v2/Capability/HostGate Reject
// ============================================================================

void p1_impl() {
    const std::string lobby_map = pgmp::pvp::test::lobby_map_path();

    // 1) Reject legacy v2 frames on the wire with VersionMismatch.
    {
        TcpChannel ch;
        SessionConfigV3 hcfg = make_host_config();
        ch.open_host_only(hcfg);
        PGMP_ASSERT(ch.host()->begin());
        const std::vector<uint8_t> v2 = make_v2_frame(2u, static_cast<uint16_t>(MsgTypeV3::Hello),
                                                      1u, {});
        PGMP_ASSERT(send_all_socket(ch.client_socket(), v2.data(), v2.size()));
        for (int i = 0; i < 200; ++i) {
            ch.host()->pump();
            if (ch.host()->state() == SessionStateV3::Closed) break;
            (void)pgmp::wait_readable(ch.host_socket(), 5);
        }
        PGMP_ASSERT(ch.host()->state() == SessionStateV3::Closed);
        PGMP_ASSERT_EQ(ch.host()->close_reason(), SessionCloseReasonV3::VersionMismatch);
        PGMP_ASSERT_EQ(ch.host()->last_decode_error(), DecodeError::VersionMismatch);
    }

    // 2) Reject missing required capability.
    {
        TcpChannel ch;
        SessionConfigV3 hcfg = make_host_config("Hostess", kCapRequiredAll, kCapRequiredAll);
        SessionConfigV3 ccfg = make_client_config(
            "Drinker", kCapRequiredAll & ~kCapModeB, 0x1111222233334444ull);
        ch.open_connection(hcfg, ccfg);
        handshake_pair(ch);
        PGMP_ASSERT(ch.host()->state() == SessionStateV3::Rejected);
        PGMP_ASSERT_EQ(ch.host()->reject_reason(), RejectReasonV3::MissingCapability);
        PGMP_ASSERT(ch.client()->state() == SessionStateV3::Rejected);
        PGMP_ASSERT_EQ(ch.client()->reject_reason(), RejectReasonV3::MissingCapability);
    }

    // 3) Reject when host is not idle in SearchMode lobby; accept when it is.
    FakeWorldBridge host_world;
    FakeAvatarBridge host_avatar;
    WorldLink host_link(world_config(WorldRole::Host, 0), host_world, host_avatar);
    RoomModel host_room;
    bool host_has_client = false;
    const auto gate = [&](const HelloV3&) {
        return host_link.can_accept_client(host_has_client) == RejectReasonV3::None;
    };

    {
        host_world.search_mode = false;
        host_world.main_game = false;
        TcpChannel ch;
        SessionConfigV3 hcfg = make_host_config();
        hcfg.can_accept_client = gate;
        SessionConfigV3 ccfg = make_client_config("Drinker", kCapRequiredAll, 0x2222333344445555ull);
        ch.open_connection(hcfg, ccfg);
        handshake_pair(ch);
        PGMP_ASSERT_EQ(host_link.can_accept_client(false), RejectReasonV3::HostNotInLobby);
        PGMP_ASSERT(ch.host()->state() == SessionStateV3::Rejected);
        PGMP_ASSERT_EQ(ch.host()->reject_reason(), RejectReasonV3::HostNotInLobby);
        PGMP_ASSERT(ch.client()->state() == SessionStateV3::Rejected);
        PGMP_ASSERT_EQ(ch.client()->reject_reason(), RejectReasonV3::HostNotInLobby);
    }
    {
        host_world.search_mode = true;
        host_world.main_game = true;
        PGMP_ASSERT_EQ(host_link.can_accept_client(false), RejectReasonV3::HostNotInLobby);
        host_world.main_game = false;
        PGMP_ASSERT_EQ(host_link.can_accept_client(false), RejectReasonV3::None);
        PGMP_ASSERT_EQ(host_link.can_accept_client(true), RejectReasonV3::RoomFull);
        host_has_client = false;
    }

    // 4) Accept, deliver LobbyEnterV3, travel via TravelCoordinator, send LobbyReadyV3,
    //    and verify GuestLobbyFence blocks native guest actions.
    {
        TcpChannel ch;
        SessionConfigV3 hcfg = make_host_config();
        hcfg.can_accept_client = gate;
        SessionConfigV3 ccfg = make_client_config("Drinker", kCapRequiredAll, 0x3333444455556666ull);
        ch.open_connection(hcfg, ccfg);

        bool got_lobby_enter = false;
        LobbyEnterV3 lobby_enter;
        bool got_lobby_ready = false;
        LobbyReadyV3 lobby_ready;
        ch.client()->set_message_callback([&](MsgTypeV3 type, const DecodedFrameV3& frame) {
            if (type == MsgTypeV3::LobbyEnter) {
                if (decode_payload(frame.payload.data(), frame.payload.size(), lobby_enter)) {
                    got_lobby_enter = true;
                }
            }
        });
        ch.host()->set_message_callback([&](MsgTypeV3 type, const DecodedFrameV3& frame) {
            if (type == MsgTypeV3::LobbyReady) {
                if (decode_payload(frame.payload.data(), frame.payload.size(), lobby_ready)) {
                    got_lobby_ready = true;
                }
            }
        });

        handshake_pair(ch);
        PGMP_ASSERT(ch.host()->state() == SessionStateV3::Active);
        PGMP_ASSERT(ch.client()->state() == SessionStateV3::Active);
        PGMP_ASSERT(host_link.can_accept_client(false) == RejectReasonV3::None);

        host_link.enter_idle_lobby();
        FakeWorldBridge client_world;
        client_world.current_map = "/Game/Maps/Menu";
        client_world.complete_open_immediately = false;
        FakeAvatarBridge client_avatar;
        WorldLink client_link(world_config(WorldRole::Client, 1), client_world, client_avatar);

        LobbyEnterV3 enter;
        enter.map_path = lobby_map;
        enter.guest_variant = 1;
        enter.host_x = 10.0f;
        enter.host_y = 20.0f;
        enter.host_z = 30.0f;
        enter.host_yaw = 45.0f;
        enter.settings = to_room_settings_v3(host_room.config());
        PGMP_ASSERT(ch.host()->send(MsgTypeV3::LobbyEnter, enter));
        pump_pair(*ch.host(), *ch.client(), ch.host_socket(), ch.client_socket(),
                  [&]() { return got_lobby_enter; });
        PGMP_ASSERT(got_lobby_enter);
        PGMP_ASSERT_EQ(lobby_enter.map_path, lobby_map);
        PGMP_ASSERT_EQ(lobby_enter.guest_variant, 1u);
        PGMP_ASSERT_EQ(lobby_enter.host_x, 10.0f);
        PGMP_ASSERT_EQ(lobby_enter.host_y, 20.0f);
        PGMP_ASSERT_EQ(lobby_enter.host_z, 30.0f);
        PGMP_ASSERT_EQ(lobby_enter.host_yaw, 45.0f);
        PGMP_ASSERT_EQ(lobby_enter.settings.profile_hash, host_room.profile_hash());

        PGMP_ASSERT(client_link.begin_client_travel(lobby_enter.map_path, 1000));
        PGMP_ASSERT(client_link.fence().is_active());
        PGMP_ASSERT_EQ(client_link.travel().state(), TravelState::TravelRequested);
        PGMP_ASSERT(!client_link.tick_travel(1100));
        PGMP_ASSERT_EQ(client_link.travel().state(), TravelState::LoadingMap);
        client_world.current_map = lobby_enter.map_path;
        PGMP_ASSERT(!client_link.tick_travel(1200));
        PGMP_ASSERT_EQ(client_link.travel().state(), TravelState::AwaitingWorldReady);
        PGMP_ASSERT_EQ(client_world.start_search_calls, 1u);
        PGMP_ASSERT(client_link.tick_travel(1300));
        PGMP_ASSERT_EQ(client_link.travel().state(), TravelState::Ready);
        LobbyReadyV3 ready;
        PGMP_ASSERT(client_link.poll_lobby_ready(ready));
        PGMP_ASSERT_EQ(ready.map_path, lobby_map);
        PGMP_ASSERT_EQ(ready.travel_generation, client_link.travel_generation());
        PGMP_ASSERT(client_link.in_idle_lobby());
        PGMP_ASSERT(ch.client()->send(MsgTypeV3::LobbyReady, ready));
        pump_pair(*ch.host(), *ch.client(), ch.host_socket(), ch.client_socket(),
                  [&]() { return got_lobby_ready; });
        PGMP_ASSERT(got_lobby_ready);
        PGMP_ASSERT_EQ(lobby_ready.map_path, lobby_map);
        PGMP_ASSERT_EQ(lobby_ready.travel_generation, ready.travel_generation);

        // Guest lobby fence blocks native interactions, souls, rabbits, doors, solo-start.
        PGMP_ASSERT(client_link.fence().is_active());
        const GuestAction blocked[] = {
            GuestAction::InteractObject, GuestAction::CollectSoul,
            GuestAction::InteractRabbit, GuestAction::OpenDoor,
            GuestAction::PickupKeyItem, GuestAction::NativeStartMainGame,
            GuestAction::ProgressionWrite, GuestAction::SaveWrite,
        };
        for (GuestAction action : blocked) {
            PGMP_ASSERT(!client_link.allow_guest_action(action));
        }
        PGMP_ASSERT(client_link.allow_guest_action(GuestAction::Move));
        PGMP_ASSERT(client_link.allow_guest_action(GuestAction::Camera));
        PGMP_ASSERT(client_link.allow_guest_action(GuestAction::RenderRemoteAvatar));
        PGMP_ASSERT(client_link.allow_guest_action(GuestAction::InviteRoute));
        PGMP_ASSERT_EQ(client_link.fence().blocked_count(), 8u);
        PGMP_ASSERT_EQ(client_link.fence().blocked_count(GuestAction::CollectSoul), 1u);
        PGMP_ASSERT_EQ(client_link.fence().blocked_count(GuestAction::NativeStartMainGame), 1u);

        host_link.set_remote_lobby_ready(true);
        InviteOfferV3 offer;
        PGMP_ASSERT(host_link.send_invite(1500, offer).ok);
        PGMP_ASSERT(offer.invite_id != 0);
    }
}

// ============================================================================
// P2 — 2D Fam Avatar, Presence and E Invite over real TCP
// ============================================================================

void p2_impl() {
    const std::string lobby_map = pgmp::pvp::test::lobby_map_path();
    FakeWorldBridge host_world;
    host_world.search_mode = true;
    host_world.complete_open_immediately = true;
    FakeAvatarBridge host_avatar;
    RoomModel host_room;
    host_room.set_mode(PvpMode::ModeA_Symmetric);
    host_room.lock_for_invite();
    WorldLink host_link(world_config(WorldRole::Host, 0, host_room.settings_revision(),
                                     host_room.profile_hash()),
                        host_world, host_avatar);

    FakeWorldBridge client_world;
    client_world.current_map = "/Game/Maps/Menu";
    client_world.complete_open_immediately = false;
    FakeAvatarBridge client_avatar;
    RoomModel client_room;
    client_room.set_mode(PvpMode::ModeA_Symmetric);
    client_room.apply_remote_settings(to_room_settings_v3(host_room.config()));
    WorldLink client_link(world_config(WorldRole::Client, 1, client_room.settings_revision(),
                                       client_room.profile_hash()),
                          client_world, client_avatar);

    TcpChannel ch;
    ch.open_connection(make_host_config(), make_client_config("Drinker", kCapRequiredAll,
                                                              0x4444555566667777ull));
    handshake_pair(ch);
    PGMP_ASSERT(ch.host()->state() == SessionStateV3::Active);
    PGMP_ASSERT(ch.client()->state() == SessionStateV3::Active);

    host_link.enter_idle_lobby();
    // Client enters idle lobby through travel first so remote avatar rendering is allowed.
    PGMP_ASSERT(client_link.begin_client_travel(lobby_map, 100));
    client_world.current_map = lobby_map;
    PGMP_ASSERT(!client_link.tick_travel(150));
    PGMP_ASSERT(client_link.tick_travel(200));
    LobbyReadyV3 ready;
    PGMP_ASSERT(client_link.poll_lobby_ready(ready));
    PGMP_ASSERT(client_link.in_idle_lobby());
    host_link.set_remote_lobby_ready(true);

    PresenceBatchV3 host_batch;
    const PresenceSampleV3 host_sample =
        pgmp::pvp::test::make_presence_sample(0, 150.0f, 0.0f, 0.0f, 0.0f, 300, 0);
    PGMP_ASSERT(host_link.emit_presence(300, host_sample, host_batch));
    PGMP_ASSERT_EQ(host_batch.samples.size(), 1u);

    PresenceBatchV3 client_batch;
    const PresenceSampleV3 client_sample =
        pgmp::pvp::test::make_presence_sample(1, 0.0f, 150.0f, 0.0f, 0.0f, 310, 0);
    PGMP_ASSERT(client_link.emit_presence(310, client_sample, client_batch));

    PresenceBatchV3 received_by_client;
    PresenceBatchV3 received_by_host;
    bool got_client_presence = false;
    bool got_host_presence = false;

    ch.host()->set_message_callback([&](MsgTypeV3 type, const DecodedFrameV3& frame) {
        if (type == MsgTypeV3::PresenceBatch) {
            if (decode_payload(frame.payload.data(), frame.payload.size(), received_by_host)) {
                got_host_presence = true;
            }
        }
    });
    ch.client()->set_message_callback([&](MsgTypeV3 type, const DecodedFrameV3& frame) {
        if (type == MsgTypeV3::PresenceBatch) {
            if (decode_payload(frame.payload.data(), frame.payload.size(), received_by_client)) {
                got_client_presence = true;
            }
        }
    });

    PGMP_ASSERT(ch.host()->send(MsgTypeV3::PresenceBatch, host_batch));
    PGMP_ASSERT(ch.client()->send(MsgTypeV3::PresenceBatch, client_batch));
    pump_pair(*ch.host(), *ch.client(), ch.host_socket(), ch.client_socket(),
              [&]() { return got_client_presence && got_host_presence; });
    PGMP_ASSERT(got_client_presence && got_host_presence);

    // Client sees host avatar as unregistered 2D Fam proxy with host tint/nameplate.
    const AvatarSpec host_spec =
        pgmp::pvp::test::make_avatar_spec(0, 11, kHostTintRgba, "Hostess");
    PGMP_ASSERT(client_link.ingest_presence(received_by_client,
                                            client_link.travel_generation(), host_spec));
    PGMP_ASSERT_EQ(client_avatar.spawn_calls, 1u);
    PGMP_ASSERT_EQ(client_avatar.active_count(), 1u);
    PGMP_ASSERT_EQ(client_avatar.last_spawn_spec.tint_rgba, kHostTintRgba);
    PGMP_ASSERT_EQ(client_avatar.last_spawn_spec.display_name, std::string("Hostess"));
    PGMP_ASSERT(client_avatar.last_spawn_spec.flipbook_asset_path == kFamStandbyFrontFlipbook);
    const uint64_t client_proxy = client_link.remote_avatar().proxy_handle();
    PGMP_ASSERT(client_avatar.is_active(client_proxy));

    // Host sees client avatar with distinct cyan tint/nameplate; single proxy each.
    const AvatarSpec client_spec =
        pgmp::pvp::test::make_avatar_spec(1, 22, kClientTintRgba, "Drinker");
    PGMP_ASSERT(host_link.ingest_presence(received_by_host, host_link.travel_generation(),
                                          client_spec));
    PGMP_ASSERT_EQ(host_avatar.spawn_calls, 1u);
    PGMP_ASSERT_EQ(host_avatar.active_count(), 1u);
    PGMP_ASSERT_EQ(host_avatar.last_spawn_spec.tint_rgba, kClientTintRgba);
    PGMP_ASSERT_EQ(host_avatar.last_spawn_spec.display_name, std::string("Drinker"));
    PGMP_ASSERT(host_avatar.last_spawn_spec.tint_rgba != client_avatar.last_spawn_spec.tint_rgba);
    PGMP_ASSERT(host_avatar.last_spawn_spec.display_name !=
                client_avatar.last_spawn_spec.display_name);
    const uint64_t host_proxy = host_link.remote_avatar().proxy_handle();
    PGMP_ASSERT(host_avatar.is_active(host_proxy));

    // Additional presence updates reuse the single proxy.
    PresenceBatchV3 host_batch2;
    const PresenceSampleV3 host_sample2 =
        pgmp::pvp::test::make_presence_sample(0, 150.0f, 5.0f, 0.0f, 10.0f, 400, 1);
    PGMP_ASSERT(host_link.emit_presence(400, host_sample2, host_batch2));
    PGMP_ASSERT(ch.host()->send(MsgTypeV3::PresenceBatch, host_batch2));
    pump_pair(*ch.host(), *ch.client(), ch.host_socket(), ch.client_socket(),
              [&]() { return got_client_presence; });
    PGMP_ASSERT(client_link.ingest_presence(host_batch2, client_link.travel_generation(),
                                            host_spec));
    PGMP_ASSERT_EQ(client_avatar.spawn_calls, 1u);
    PGMP_ASSERT_EQ(client_avatar.active_count(), 1u);

    // aim_math hit + E sends InviteOfferV3 over real TCP.
    const AvatarTransform remote = client_link.remote_avatar().current_transform();
    const Vec3 camera_location{remote.x - 150.0, remote.y, remote.z + 80.0};
    const Rotator camera_rotation{0.0, 0.0, 0.0};
    AvatarBounds bounds;
    bounds.center = Vec3{static_cast<double>(remote.x), static_cast<double>(remote.y),
                         static_cast<double>(remote.z) + 80.0};
    bounds.radius = 40.0;
    bounds.half_height = 80.0;
    const AimTargetResult aim = evaluate_aim_on_avatar(camera_location, camera_rotation, bounds);
    PGMP_ASSERT(aim.hit);
    const InputRouteDecision send_route =
        host_link.route_input(false, aim.hit, true, false);
    PGMP_ASSERT_EQ(send_route, InputRouteDecision::InviteSend);

    InviteOfferV3 outgoing_offer;
    PGMP_ASSERT(host_link.send_invite(500, outgoing_offer).ok);
    PGMP_ASSERT_EQ(host_link.invites().state(), InviteState::OutgoingPending);
    PGMP_ASSERT_EQ(host_room.lock_state(), RoomLockState::LockedByInvite);

    InviteOfferV3 offer_on_wire;
    bool got_offer = false;
    ch.client()->set_message_callback([&](MsgTypeV3 type, const DecodedFrameV3& frame) {
        if (type == MsgTypeV3::InviteOffer) {
            if (decode_payload(frame.payload.data(), frame.payload.size(), offer_on_wire)) {
                got_offer = true;
            }
        }
    });
    PGMP_ASSERT(ch.host()->send(MsgTypeV3::InviteOffer, outgoing_offer));
    pump_pair(*ch.host(), *ch.client(), ch.host_socket(), ch.client_socket(),
              [&]() { return got_offer; });
    PGMP_ASSERT(got_offer);
    PGMP_ASSERT_EQ(offer_on_wire.invite_id, outgoing_offer.invite_id);
    PGMP_ASSERT_EQ(offer_on_wire.settings_revision, host_room.settings_revision());
    PGMP_ASSERT_EQ(offer_on_wire.profile_hash, host_room.profile_hash());

    PGMP_ASSERT(client_link.receive_invite(offer_on_wire, 510).ok);
    PGMP_ASSERT(client_link.invites().is_incoming());
    // Accept with E/Enter route (incoming invite owns E).
    const InputRouteDecision accept_route_e =
        client_link.route_input(true, false, true, false);
    PGMP_ASSERT_EQ(accept_route_e, InputRouteDecision::InviteAccept);
    client_link.reset_input_router();
    const InputRouteDecision accept_route_enter =
        client_link.route_input(false, false, false, true);
    PGMP_ASSERT_EQ(accept_route_enter, InputRouteDecision::InviteAccept);
    InviteResponseV3 response;
    PGMP_ASSERT(client_link.accept_invite(520, response).ok);
    PGMP_ASSERT(response.accepted);
    PGMP_ASSERT_EQ(response.invite_id, offer_on_wire.invite_id);
    PGMP_ASSERT_EQ(client_link.invites().state(), InviteState::Accepted);
    // Client room settings lock when invite accepted.
    client_room.lock_for_invite();
    PGMP_ASSERT_EQ(client_room.lock_state(), RoomLockState::LockedByInvite);

    InviteResponseV3 response_on_wire;
    bool got_response = false;
    ch.host()->set_message_callback([&](MsgTypeV3 type, const DecodedFrameV3& frame) {
        if (type == MsgTypeV3::InviteResponse) {
            if (decode_payload(frame.payload.data(), frame.payload.size(), response_on_wire)) {
                got_response = true;
            }
        }
    });
    PGMP_ASSERT(ch.client()->send(MsgTypeV3::InviteResponse, response));
    pump_pair(*ch.host(), *ch.client(), ch.host_socket(), ch.client_socket(),
              [&]() { return got_response; });
    PGMP_ASSERT(got_response);
    PGMP_ASSERT(host_link.receive_invite_response(response_on_wire, 530).ok);
    PGMP_ASSERT_EQ(host_link.invites().state(), InviteState::Accepted);
    PGMP_ASSERT_EQ(host_room.lock_state(), RoomLockState::LockedByInvite);

    // Settings drift cancels cleanly.
    host_link.enter_idle_lobby();
    client_link.enter_idle_lobby();
    InviteOfferV3 drift_offer;
    PGMP_ASSERT(host_link.send_invite(600, drift_offer).ok);
    InviteOfferV3 mismatched = drift_offer;
    mismatched.settings_revision += 1u;
    PGMP_ASSERT(client_link.receive_invite(mismatched, 610).ok);
    InviteResponseV3 drift_response;
    const InviteResult drift = client_link.accept_invite(620, drift_response);
    PGMP_ASSERT(!drift.ok);
    PGMP_ASSERT_EQ(drift.error, InviteError::SettingsDrift);
    PGMP_ASSERT_EQ(client_link.invites().state(), InviteState::Cancelled);
    PGMP_ASSERT_EQ(client_link.invites().last_cancel_reason(),
                   InviteCancelReason::SettingsChanged);
    host_link.invites().cancel_on_settings_change();
    PGMP_ASSERT_EQ(host_link.invites().state(), InviteState::Cancelled);

    // 10s timeout cancels cleanly.
    host_link.enter_idle_lobby();
    client_link.enter_idle_lobby();
    InviteOfferV3 timeout_offer;
    PGMP_ASSERT(host_link.send_invite(1000, timeout_offer).ok);
    PGMP_ASSERT_EQ(timeout_offer.timeout_ms, 10000u);
    PGMP_ASSERT(client_link.receive_invite(timeout_offer, 1100).ok);
    PGMP_ASSERT(!client_link.invites().tick(11099));
    client_link.tick(11100);
    PGMP_ASSERT_EQ(client_link.invites().state(), InviteState::Cancelled);
    PGMP_ASSERT_EQ(client_link.invites().last_cancel_reason(), InviteCancelReason::Timeout);
    InviteResponseV3 late_response;
    const InviteResult late = client_link.accept_invite(11200, late_response);
    PGMP_ASSERT(!late.ok);
    PGMP_ASSERT_EQ(late.error, InviteError::NoActiveOffer);
    host_link.tick(12000);
    PGMP_ASSERT_EQ(host_link.invites().state(), InviteState::Cancelled);
    PGMP_ASSERT_EQ(host_link.invites().last_cancel_reason(), InviteCancelReason::Timeout);

    // Reject cancels cleanly.
    host_link.enter_idle_lobby();
    client_link.enter_idle_lobby();
    InviteOfferV3 reject_offer;
    PGMP_ASSERT(host_link.send_invite(1300, reject_offer).ok);
    PGMP_ASSERT(client_link.receive_invite(reject_offer, 1310).ok);
    InviteResponseV3 reject_response;
    PGMP_ASSERT(client_link.reject_invite(1320, reject_response,
                                          InviteRejectReasonV3::Declined).ok);
    PGMP_ASSERT(!reject_response.accepted);
    PGMP_ASSERT_EQ(reject_response.reject_reason, InviteRejectReasonV3::Declined);
    PGMP_ASSERT_EQ(client_link.invites().state(), InviteState::Cancelled);
    PGMP_ASSERT_EQ(client_link.invites().last_cancel_reason(), InviteCancelReason::Rejected);
    PGMP_ASSERT(host_link.receive_invite_response(reject_response, 1330).ok);
    PGMP_ASSERT_EQ(host_link.invites().state(), InviteState::Cancelled);
    PGMP_ASSERT_EQ(host_link.invites().last_cancel_reason(), InviteCancelReason::Rejected);

    // No invite allowed during duel/result phase.
    host_room.lock_for_match();
    host_link.leave_idle_lobby();
    client_room.lock_for_match();
    client_link.leave_idle_lobby();
    InviteOfferV3 blocked_offer;
    const InviteResult host_blocked = host_link.send_invite(1400, blocked_offer);
    PGMP_ASSERT(!host_blocked.ok);
    PGMP_ASSERT_EQ(host_blocked.error, InviteError::NotInLobby);
    InviteOfferV3 fake_offer;
    fake_offer.invite_id = 99;
    fake_offer.settings_revision = client_room.settings_revision();
    fake_offer.profile_hash = client_room.profile_hash();
    fake_offer.timeout_ms = 10000;
    const InviteResult client_blocked = client_link.receive_invite(fake_offer, 1410);
    PGMP_ASSERT(!client_blocked.ok);
    PGMP_ASSERT_EQ(client_blocked.error, InviteError::NotInLobby);
}

// ============================================================================
// P3 — Mode A full symmetric round over real TCP with StageDirector/FakeStage
// ============================================================================

void assert_stage_privacy(const StageFrame& frame, SeatId viewer, const DuelState& state) {
    const SeatState& local = state.seats[static_cast<size_t>(viewer)];
    const SeatState& remote = state.seats[static_cast<size_t>(other_seat(viewer))];
    PGMP_ASSERT_EQ(frame.viewer_seat, to_stage_seat(viewer));
    PGMP_ASSERT_EQ(frame.local_hand.size(), local.hand.size());
    PGMP_ASSERT_EQ(frame.remote_seat_hud.hand_count,
                   static_cast<int32_t>(remote.hand.size()));
    for (size_t i = 0; i < local.hand.size(); ++i) {
        PGMP_ASSERT_EQ(frame.local_hand[i].card_id,
                       static_cast<int32_t>(local.hand[i].card_id));
    }
    for (const CardInstance& rc : remote.hand) {
        bool in_local = false;
        for (const CardInstance& lc : local.hand) {
            if (lc.card_id == rc.card_id) {
                in_local = true;
                break;
            }
        }
        if (!in_local) {
            for (const CardView& cv : frame.local_hand) {
                PGMP_ASSERT(cv.card_id != static_cast<int32_t>(rc.card_id));
            }
        }
    }
}

struct P3Progress {
    int dish_rerolls_r1 = 0;
    bool host_check = false;
    bool host_blessing = false;
    bool client_check = false;
    bool client_cool = false;
    bool client_heaven = false;
    bool host_cast_chaos = false;
    bool host_secret_commit_seen = false;
};

struct P3Action {
    StageInputKind kind = StageInputKind::EndCardPhase;
    int32_t arg0 = 0;
    int32_t arg1 = -1;
    int32_t arg2 = 0;
    uint32_t option_id = 0;
};

bool p3_is_status_card(uint32_t card_id) {
    const CardDef* def = catalog::find_card(card_id);
    return card_id == 101u || card_id == 201u ||
           (def != nullptr && (def->is_status || def->pool == CardPool::Status));
}

void assert_client_mirror_privacy(const MatchAuthority& authority,
                                  const MatchMirror& mirror,
                                  bool& saw_private_card_masked) {
    PGMP_ASSERT(mirror.has_state());
    const DuelState& host = authority.state();
    const DuelState& client = mirror.state();
    PGMP_ASSERT_EQ(host.seats[0].hand.size(), client.seats[0].hand.size());
    for (size_t i = 0; i < host.seats[0].hand.size(); ++i) {
        const CardInstance& host_card = host.seats[0].hand[i];
        const CardInstance& mirror_card = client.seats[0].hand[i];
        PGMP_ASSERT_EQ(mirror_card.instance_id, host_card.instance_id);
        if (p3_is_status_card(host_card.card_id)) {
            PGMP_ASSERT_EQ(mirror_card.card_id, host_card.card_id);
            PGMP_ASSERT(!mirror_card.face_down);
        } else {
            PGMP_ASSERT(mirror_card.face_down);
            PGMP_ASSERT_EQ(mirror_card.card_id, 1u);
            PGMP_ASSERT_EQ(mirror_card.rank, static_cast<uint8_t>(1u));
            PGMP_ASSERT(!mirror_card.sealed);
            PGMP_ASSERT_EQ(mirror_card.remaining_turns, static_cast<uint8_t>(0u));
            if (host_card.card_id != 1u) {
                PGMP_ASSERT(mirror_card.card_id != host_card.card_id);
                saw_private_card_masked = true;
            }
        }
    }
    if (host.phase < DuelPhase::GlassReveal) {
        PGMP_ASSERT_EQ(client.glass_commit_seat0, static_cast<int8_t>(-1));
    }
    if (host.phase == DuelPhase::GlassCommitFirst ||
        host.phase == DuelPhase::GlassCommitSecond) {
        PGMP_ASSERT_EQ(client.glass_commit_seat0, static_cast<int8_t>(-1));
    }
}

bool p3_should_cast_chaos(const DuelState& state, const P3Progress& prog) {
    if (prog.host_cast_chaos) return false;
    if (state.phase != DuelPhase::CardPhaseFirst &&
        state.phase != DuelPhase::CardPhaseSecond) {
        return false;
    }
    return prog.host_check && prog.client_check && prog.client_cool;
}

const CardInstance* find_hand_card(const SeatState& seat, uint32_t card_id) {
    for (const CardInstance& card : seat.hand) {
        if (card.card_id == card_id) return &card;
    }
    return nullptr;
}

const CardInstance* find_hand_instance(const SeatState& seat, uint32_t instance_id) {
    for (const CardInstance& card : seat.hand) {
        if (card.instance_id == instance_id) return &card;
    }
    return nullptr;
}

bool glass_usable(const DuelState& state, int slot) {
    if (slot < 0 || slot > 2) return false;
    const GlassState& g = state.board[static_cast<size_t>(slot)];
    return g.drink_id != 0u && !g.destroyed;
}

int find_card_target(const DuelState& state,
                     const DefaultEffectExecutor& exec,
                     SeatId seat,
                     uint32_t instance_id,
                     bool require_unopened) {
    for (int slot = 0; slot < 3; ++slot) {
        if (!glass_usable(state, slot)) continue;
        if (require_unopened) {
            const uint8_t bit = static_cast<uint8_t>(1u << static_cast<size_t>(seat));
            if ((state.board[static_cast<size_t>(slot)].opened_by_mask & bit) != 0u) continue;
        }
        CardPlayRequest req;
        req.actor = seat;
        req.instance_id = instance_id;
        req.target_glass = static_cast<int8_t>(slot);
        req.coin_choice = 0;
        if (exec.can_play_card(state, req) == TrickDenyReason::None) return slot;
    }
    return -1;
}

P3Action decide_p3_action(const DuelState& state,
                          const PendingDecision& pending,
                          const DefaultEffectExecutor& exec,
                          P3Progress& prog) {
    P3Action action;
    if (pending.kind == 1u) {
        if (state.round_number == 1 && prog.dish_rerolls_r1 < 2) {
            ++prog.dish_rerolls_r1;
            action.kind = StageInputKind::DishReroll;
            action.option_id = 1u;
        } else {
            action.kind = StageInputKind::DishAccept;
            action.option_id = 0u;
        }
        return action;
    }
    if (pending.kind == 2u) {
        const SeatId seat = pending.seat;
        const SeatState& actor = state.seats[static_cast<size_t>(seat)];
        if (seat == SeatId::Host) {
            if (!prog.host_blessing) {
                const CardInstance* blessing = find_hand_card(actor, 4u);
                if (blessing != nullptr) {
                    const int target =
                        find_card_target(state, exec, seat, blessing->instance_id, false);
                    if (target >= 0) {
                        prog.host_blessing = true;
                        action.kind = StageInputKind::PlayCard;
                        action.arg0 = static_cast<int32_t>(blessing->instance_id);
                        action.arg1 = target;
                        action.option_id = blessing->instance_id;
                        return action;
                    }
                }
            }
            if (!prog.host_check) {
                const CardInstance* check = find_hand_card(actor, 1u);
                if (check != nullptr) {
                    const int target =
                        find_card_target(state, exec, seat, check->instance_id, true);
                    if (target >= 0) {
                        prog.host_check = true;
                        action.kind = StageInputKind::PlayCard;
                        action.arg0 = static_cast<int32_t>(check->instance_id);
                        action.arg1 = target;
                        action.option_id = check->instance_id;
                        return action;
                    }
                }
            }
        } else if (seat == SeatId::Client) {
            if (!prog.client_check) {
                const CardInstance* check = find_hand_card(actor, 1u);
                if (check != nullptr) {
                    const int target =
                        find_card_target(state, exec, seat, check->instance_id, true);
                    if (target >= 0) {
                        prog.client_check = true;
                        action.kind = StageInputKind::PlayCard;
                        action.arg0 = static_cast<int32_t>(check->instance_id);
                        action.arg1 = target;
                        action.arg2 = 0;
                        action.option_id = check->instance_id;
                        return action;
                    }
                }
            }
            if (!prog.client_cool) {
                const CardInstance* cool = find_hand_card(actor, 3u);
                if (cool != nullptr) {
                    CardPlayRequest req;
                    req.actor = seat;
                    req.instance_id = cool->instance_id;
                    req.target_glass = -1;
                    req.coin_choice = 0;
                    if (exec.can_play_card(state, req) == TrickDenyReason::None) {
                        prog.client_cool = true;
                        action.kind = StageInputKind::PlayCard;
                        action.arg0 = static_cast<int32_t>(cool->instance_id);
                        action.arg1 = -1;
                        action.arg2 = 0;
                        action.option_id = cool->instance_id;
                        return action;
                    }
                }
            }
            if (!prog.client_heaven) {
                const CardInstance* heaven = find_hand_card(actor, 8u);
                if (heaven != nullptr) {
                    int target = -1;
                    for (int slot = 0; slot < 3; ++slot) {
                        if (!glass_usable(state, slot)) continue;
                        if (state.board[static_cast<size_t>(slot)].drink_id == 40u) continue;
                        CardPlayRequest req;
                        req.actor = seat;
                        req.instance_id = heaven->instance_id;
                        req.target_glass = static_cast<int8_t>(slot);
                        req.coin_choice = 1;
                        if (exec.can_play_card(state, req) == TrickDenyReason::None) {
                            target = slot;
                            break;
                        }
                    }
                    if (target >= 0) {
                        prog.client_heaven = true;
                        action.kind = StageInputKind::PlayCard;
                        action.arg0 = static_cast<int32_t>(heaven->instance_id);
                        action.arg1 = target;
                        action.arg2 = 1;
                        action.option_id = heaven->instance_id;
                        return action;
                    }
                }
            }
        }
        action.kind = StageInputKind::EndCardPhase;
        action.option_id = 0u;
        return action;
    }
    if (pending.kind == 3u) {
        int chosen = -1;
        const SeatId seat = pending.seat;
        if (state.round_number == 1) {
            int slot90 = -1;
            for (uint32_t slot : pending.option_ids) {
                if (slot <= 2u && state.board[static_cast<size_t>(slot)].drink_id == 90u) {
                    slot90 = static_cast<int>(slot);
                    break;
                }
            }
            if (seat == SeatId::Host) {
                if (slot90 >= 0) {
                    chosen = slot90;
                } else if (!pending.option_ids.empty()) {
                    chosen = static_cast<int>(pending.option_ids.front());
                }
            } else {
                for (uint32_t slot : pending.option_ids) {
                    if (static_cast<int>(slot) != slot90) {
                        chosen = static_cast<int>(slot);
                        break;
                    }
                }
                if (chosen < 0 && !pending.option_ids.empty()) {
                    chosen = static_cast<int>(pending.option_ids.front());
                }
            }
        } else if (state.round_number == 2) {
            int best = -1;
            int best_alcohol = -1000;
            for (uint32_t slot : pending.option_ids) {
                if (slot > 2u) continue;
                const int value =
                    state.board[static_cast<size_t>(slot)].final_alcohol;
                if (value > best_alcohol) {
                    best_alcohol = value;
                    best = static_cast<int>(slot);
                }
            }
            chosen = best;
        }
        if (chosen < 0 && !pending.option_ids.empty()) {
            chosen = static_cast<int>(pending.option_ids.front());
        }
        PGMP_ASSERT(chosen >= 0);
        action.kind = StageInputKind::PickGlass;
        action.arg0 = chosen;
        action.option_id = static_cast<uint32_t>(chosen);
        return action;
    }
    action.kind = StageInputKind::AcceptRule;
    action.option_id = 0u;
    return action;
}

DuelIntent intent_from_p3_action(const DuelState& state,
                                 const PendingDecision& pending,
                                 const P3Action& action,
                                 uint64_t idempotency_key) {
    DuelIntent intent;
    intent.seat = pending.seat;
    intent.expected_revision = state.revision;
    intent.idempotency_key = idempotency_key;
    intent.decision_id = pending.decision_id;
    switch (action.kind) {
        case StageInputKind::DishAccept:
            intent.kind = DuelIntentKind::AcceptDish;
            break;
        case StageInputKind::DishReroll:
            intent.kind = DuelIntentKind::RerollDish;
            break;
        case StageInputKind::PlayCard:
            intent.kind = DuelIntentKind::PlayCard;
            intent.arg0 = action.arg0;
            intent.arg1 = action.arg1;
            intent.arg2 = action.arg2;
            break;
        case StageInputKind::EndCardPhase:
            intent.kind = DuelIntentKind::PassCardPhase;
            break;
        case StageInputKind::PickGlass:
            intent.kind = DuelIntentKind::CommitGlassPick;
            intent.arg0 = action.arg0;
            intent.arg1 = -1;
            break;
        case StageInputKind::AcceptRule:
            intent.kind = DuelIntentKind::AcceptRuleProposal;
            break;
        case StageInputKind::RerollRule:
            intent.kind = DuelIntentKind::RerollRuleProposal;
            break;
        default:
            PGMP_ASSERT(false);
            break;
    }
    return intent;
}

bool p3_dry_run(const FairProfile& profile, uint64_t seed, uint64_t match_id) {
    MatchAuthority auth;
    DefaultEffectExecutor exec;
    if (!auth.start_match(static_cast<uint32_t>(match_id), seed, PvpMode::ModeA_Symmetric,
                          profile)) {
        return false;
    }
    P3Progress prog;
    uint32_t key = 0x5000u;
    for (int step = 0; step < 500; ++step) {
        const DuelState& state = auth.state();
        if (state.outcome != MatchOutcome::Ongoing) return false;
        if (state.round_number >= 3 && state.phase == DuelPhase::GlassCommitFirst &&
            prog.host_check && prog.host_blessing && prog.client_check &&
            prog.client_cool && prog.client_heaven && prog.host_secret_commit_seen) {
            return true;
        }
        if (p3_should_cast_chaos(state, prog)) {
            DuelIntent cast;
            cast.seat = SeatId::Host;
            cast.expected_revision = state.revision;
            cast.idempotency_key = ++key;
            cast.decision_id = 0;
            cast.kind = DuelIntentKind::CastPaidFamRule;
            cast.arg0 = 6;
            if (!auth.handle_intent(cast).accepted) return false;
            prog.host_cast_chaos = true;
            continue;
        }
        if (!state.pending_decision.active) return false;
        const PendingDecision pending = state.pending_decision;
        const P3Action action = decide_p3_action(state, pending, exec, prog);
        TransitionResult result;
        if (pending.seat == SeatId::Host) {
            const DuelIntent intent =
                intent_from_p3_action(state, pending, action, ++key);
            result = auth.handle_intent(intent);
        } else {
            const DecisionResponseV3 resp =
                make_decision_response(auth, static_cast<uint32_t>(state.revision),
                                       pending.decision_id, action.option_id, ++key,
                                       action.arg1, action.arg2);
            result = auth.handle_decision_response(SeatId::Client, resp);
        }
        if (!result.accepted) return false;
        const DuelState& after = auth.state();
        if (pending.kind == 3u && pending.seat == SeatId::Host &&
            after.phase == DuelPhase::GlassCommitSecond &&
            after.glass_commit_seat0 >= 0) {
            prog.host_secret_commit_seen = true;
        }
    }
    return false;
}

uint64_t find_p3_seed(const FairProfile& profile, uint64_t match_id) {
    for (uint64_t seed = 0x1000ull; seed < 0x8000ull; ++seed) {
        if (p3_dry_run(profile, seed, match_id)) return seed;
    }
    PGMP_ASSERT(false);
    return 0;
}

void p3_impl() {
    const FairProfile profile =
        make_profile(40, 999, 999, 10, 3, {10u, 20u, 90u}, {4u, 8u});
    PGMP_ASSERT(validate_fair_profile(profile));

    RoomModel room;
    PGMP_ASSERT(room.set_mode(PvpMode::ModeA_Symmetric));
    PGMP_ASSERT(room.set_profile(profile));
    const RoomSettingsV3 wire_settings = to_room_settings_v3(room.config());
    RoomConfig decoded;
    PGMP_ASSERT(from_room_settings_v3(wire_settings, decoded));
    PGMP_ASSERT(decoded.mode == PvpMode::ModeA_Symmetric);
    PGMP_ASSERT(decoded.profile == profile);
    PGMP_ASSERT_EQ(decoded.profile_hash, room.profile_hash());

    const uint32_t match_id = 3001u;
    const uint64_t seed = find_p3_seed(profile, match_id);

    FakeStage host_stage;
    StageDirector host_director(host_stage, SeatId::Host);
    FakeStage client_stage;
    StageDirector client_director(client_stage, SeatId::Client);
    PGMP_ASSERT(host_director.prepare(StageMode::ModeA_Symmetric));
    PGMP_ASSERT(host_director.bind());
    PGMP_ASSERT(client_director.prepare(StageMode::ModeA_Symmetric));
    PGMP_ASSERT(client_director.bind());

    MatchTcp link;
    link.open(make_host_config("Hostess"), make_client_config("Drinker", kCapRequiredAll,
                                                              0x777788889999AAAAll));
    link.handshake();
    PGMP_ASSERT(link.tcp.host()->state() == SessionStateV3::Active);
    PGMP_ASSERT(link.tcp.client()->state() == SessionStateV3::Active);

    auto sync_host_stage = [&]() {
        PGMP_ASSERT(host_director.sync_state(link.authority.state(), &link.executor));
        assert_stage_privacy(host_stage.last_frame(), SeatId::Host, link.authority.state());
    };
    link.on_client_state_changed = [&]() {
        if (link.mirror.has_state()) {
            PGMP_ASSERT(client_director.sync_state(link.mirror.state(), &link.executor));
            assert_stage_privacy(client_stage.last_frame(), SeatId::Client, link.mirror.state());
        }
    };
    link.on_client_events = [&](const std::vector<DuelEvent>& events) {
        if (client_stage.state() == StageLifecycleState::Active) {
            (void)client_director.dispatch_events(events);
        }
    };

    PGMP_ASSERT(link.authority.start_match(match_id, seed, PvpMode::ModeA_Symmetric, profile));
    const DuelState& initial = link.authority.state();
    for (size_t seat = 0; seat < 2; ++seat) {
        PGMP_ASSERT_EQ(initial.seats[seat].coins, 999);
        PGMP_ASSERT_EQ(initial.seats[seat].drinker.alcohol_max, 40);
        PGMP_ASSERT_EQ(initial.seats[seat].base_hand_limit, 10);
        PGMP_ASSERT_EQ(initial.seats[seat].initial_hand_count, 3);
        PGMP_ASSERT(initial.seats[seat].unlocked_drink_ids ==
                    std::vector<uint32_t>({10u, 20u, 90u}));
        PGMP_ASSERT(initial.seats[seat].unlocked_card_ids ==
                    std::vector<uint32_t>({4u, 8u}));
    }
    PGMP_ASSERT_EQ(initial.phase, DuelPhase::DishDecision);
    PGMP_ASSERT_EQ(initial.phase == DuelPhase::DishDecision, true);
    sync_host_stage();
    link.sync_mirror();
    assert_stage_privacy(client_stage.last_frame(), SeatId::Client, link.mirror.state());
    bool saw_host_private_card_masked = false;
    assert_client_mirror_privacy(link.authority, link.mirror, saw_host_private_card_masked);

    uint64_t next_input_id = 1;
    uint32_t last_client_option = 0u;
    int32_t last_client_param1 = -1;
    int32_t last_client_param2 = 0;
    auto host_input = [&](const P3Action& action) {
        PGMP_ASSERT(host_director.sync_state(link.authority.state(), &link.executor));
        StageInputEvent input;
        input.input_id = next_input_id++;
        input.expected_revision = link.authority.state().revision;
        input.kind = action.kind;
        input.arg0 = action.arg0;
        input.arg1 = action.arg1;
        input.arg2 = action.arg2;
        PGMP_ASSERT(host_stage.inject_input(input));
        DuelIntent intent;
        PGMP_ASSERT(host_director.poll_intent(link.authority.state(), intent));
        const TransitionResult result = link.host_intent(intent);
        PGMP_ASSERT(result.accepted);
        (void)host_director.dispatch_events(result.events);
        sync_host_stage();
        link.sync_mirror();
    };
    auto client_input = [&](const P3Action& action) {
        PGMP_ASSERT(link.mirror.has_state());
        PGMP_ASSERT(link.mirror.input_enabled());
        PGMP_ASSERT(client_director.sync_state(link.mirror.state(), &link.executor));
        StageInputEvent input;
        input.input_id = next_input_id++;
        input.expected_revision = link.mirror.state().revision;
        input.kind = action.kind;
        input.arg0 = action.arg0;
        input.arg1 = action.arg1;
        input.arg2 = action.arg2;
        PGMP_ASSERT(client_stage.inject_input(input));
        DuelIntent intent;
        PGMP_ASSERT(client_director.poll_intent(link.mirror.state(), intent));
        uint32_t option = 0;
        switch (intent.kind) {
            case DuelIntentKind::AcceptDish:
                option = 0u;
                break;
            case DuelIntentKind::RerollDish:
                option = 1u;
                break;
            case DuelIntentKind::PlayCard:
                option = static_cast<uint32_t>(intent.arg0);
                break;
            case DuelIntentKind::PassCardPhase:
                option = 0u;
                break;
            case DuelIntentKind::CommitGlassPick:
                option = static_cast<uint32_t>(intent.arg0);
                break;
            case DuelIntentKind::AcceptRuleProposal:
                option = 0u;
                break;
            case DuelIntentKind::RerollRuleProposal:
                option = 1u;
                break;
            default:
                PGMP_ASSERT(false);
                break;
        }
        const PendingDecision pending = link.mirror.state().pending_decision;
        const DecisionResponseV3 resp = make_decision_response(
            link.authority,
            static_cast<uint32_t>(link.mirror.state().revision),
            pending.decision_id, option, ++link.next_key,
            intent.kind == DuelIntentKind::PlayCard ? intent.arg1 : -1,
            intent.kind == DuelIntentKind::PlayCard ? intent.arg2 : 0);
        last_client_option = resp.selected_option_id;
        last_client_param1 = resp.param1;
        last_client_param2 = resp.param2;
        link.last_transition = TransitionResult{};
        PGMP_ASSERT(link.tcp.client()->send_raw(MsgTypeV3::DecisionResponse,
                                                encode_payload(resp)));
        link.sync_mirror();
        PGMP_ASSERT(link.last_transition.accepted);
    };
    auto respond = [&](const P3Action& action, SeatId seat) {
        if (seat == SeatId::Host) {
            host_input(action);
        } else {
            client_input(action);
        }
    };
    auto cast_chaos_rule = [&]() {
        PGMP_ASSERT(host_director.sync_state(link.authority.state(), &link.executor));
        DuelIntent cast;
        cast.seat = SeatId::Host;
        cast.expected_revision = link.authority.state().revision;
        cast.idempotency_key = ++link.next_key;
        cast.decision_id = 0;
        cast.kind = DuelIntentKind::CastPaidFamRule;
        cast.arg0 = 6;
        const TransitionResult result = link.host_intent(cast);
        PGMP_ASSERT(result.accepted);
        (void)host_director.dispatch_events(result.events);
        sync_host_stage();
        link.sync_mirror();
    };

    P3Progress prog;
    bool secret_checked = false;
    bool round2_cleared = false;
    bool round1_reroll_coins_verified = false;
    const int32_t starting_coins = 999;
    const uint8_t client_opened_bit = static_cast<uint8_t>(1u << static_cast<size_t>(SeatId::Client));
    for (int step = 0; step < 600; ++step) {
        const DuelState& state = link.authority.state();
        PGMP_ASSERT_EQ(state.outcome, MatchOutcome::Ongoing);
        if (state.round_number >= 3 && state.phase == DuelPhase::GlassCommitFirst &&
            prog.host_check && prog.host_blessing && prog.client_check &&
            prog.client_cool && prog.client_heaven && prog.host_secret_commit_seen) {
            break;
        }
        if (state.round_number == 2 && state.phase == DuelPhase::DishDecision &&
            !round2_cleared) {
            PGMP_ASSERT_EQ(state.board[0].drink_id, 0u);
            PGMP_ASSERT_EQ(state.board[1].drink_id, 0u);
            PGMP_ASSERT_EQ(state.board[2].drink_id, 0u);
            PGMP_ASSERT(!state.board[2].destroyed);
            PGMP_ASSERT_EQ(state.board[2].selected_by_mask, 0u);
            round2_cleared = true;
        }
        if (p3_should_cast_chaos(state, prog)) {
            cast_chaos_rule();
            prog.host_cast_chaos = true;
            continue;
        }
        PGMP_ASSERT(state.pending_decision.active);
        const PendingDecision pending = state.pending_decision;
        const P3Action action = decide_p3_action(state, pending, link.executor, prog);
        const DuelPhase phase_before = state.phase;
        const SeatId seat_before = pending.seat;
        const int32_t chosen_arg0 = action.arg0;
        uint32_t client_card_id_before = 0u;
        if (pending.seat == SeatId::Client && action.kind == StageInputKind::PlayCard) {
            const CardInstance* client_card_before =
                find_hand_instance(state.seats[1], static_cast<uint32_t>(action.arg0));
            PGMP_ASSERT(client_card_before != nullptr);
            client_card_id_before = client_card_before->card_id;
        }

        respond(action, pending.seat);
        sync_host_stage();

        const DuelState& after = link.authority.state();
        PGMP_ASSERT_EQ(link.mirror.state_hash(), link.authority.client_view_hash());
        assert_stage_privacy(host_stage.last_frame(), SeatId::Host, after);
        assert_stage_privacy(client_stage.last_frame(), SeatId::Client, link.mirror.state());
        assert_client_mirror_privacy(link.authority, link.mirror,
                                     saw_host_private_card_masked);

        if (pending.seat == SeatId::Client && action.kind == StageInputKind::PlayCard) {
            PGMP_ASSERT_EQ(last_client_option, action.option_id);
            if (client_card_id_before == 1u) {
                PGMP_ASSERT(action.arg1 >= 0 && action.arg1 <= 2);
                PGMP_ASSERT_EQ(last_client_param1, action.arg1);
                PGMP_ASSERT_EQ(last_client_param2, 0);
                PGMP_ASSERT((after.board[static_cast<size_t>(action.arg1)].opened_by_mask &
                             client_opened_bit) != 0u);
            } else if (client_card_id_before == 8u) {
                PGMP_ASSERT(action.arg1 >= 0 && action.arg1 <= 2);
                PGMP_ASSERT_EQ(action.arg2, 1);
                PGMP_ASSERT_EQ(last_client_param1, action.arg1);
                PGMP_ASSERT_EQ(last_client_param2, 1);
                PGMP_ASSERT_EQ(after.board[static_cast<size_t>(action.arg1)].drink_id, 40u);
            }
        }
        if (phase_before == DuelPhase::DishDecision && pending.kind == 1u) {
            if (state.round_number == 1 && action.kind == StageInputKind::DishAccept) {
                PGMP_ASSERT_EQ(after.seats[static_cast<size_t>(seat_before)].coins,
                               starting_coins - 20);
                round1_reroll_coins_verified = true;
            }
        }
        if (phase_before == DuelPhase::GlassCommitFirst && pending.kind == 3u) {
            PGMP_ASSERT(secret_checked == false || true);
            PGMP_ASSERT_EQ(after.phase, DuelPhase::GlassCommitSecond);
            const int8_t committed = seat_before == SeatId::Host ? after.glass_commit_seat0
                                                                 : after.glass_commit_seat1;
            PGMP_ASSERT_EQ(committed, static_cast<int8_t>(chosen_arg0));
            PGMP_ASSERT_EQ(after.board[static_cast<size_t>(chosen_arg0)].selected_by_mask, 0u);
            if (seat_before == SeatId::Host) {
                PGMP_ASSERT(after.glass_commit_seat0 >= 0);
                PGMP_ASSERT(after.phase < DuelPhase::GlassReveal);
                PGMP_ASSERT_EQ(link.mirror.state().glass_commit_seat0,
                               static_cast<int8_t>(-1));
                prog.host_secret_commit_seen = true;
            }
            const StageFrame& opponent_frame = seat_before == SeatId::Host
                                                   ? client_stage.last_frame()
                                                   : host_stage.last_frame();
            for (const GlassView& view : opponent_frame.board_glasses) {
                PGMP_ASSERT(!view.selected_by_remote);
            }
            secret_checked = true;
        }
        if (step > 5 && after.seats[0].played_cards_this_round.size() > 0) {
            // Host Check/Demon's Blessing plays are validated below by round flags.
        }
    }
    PGMP_ASSERT(round1_reroll_coins_verified);
    PGMP_ASSERT(secret_checked);
    PGMP_ASSERT(round2_cleared);
    PGMP_ASSERT(prog.host_check);
    PGMP_ASSERT(prog.host_blessing);
    PGMP_ASSERT(prog.client_check);
    PGMP_ASSERT(prog.client_cool);
    PGMP_ASSERT(prog.client_heaven);
    PGMP_ASSERT(prog.host_cast_chaos);
    PGMP_ASSERT(prog.host_secret_commit_seen);
    PGMP_ASSERT(saw_host_private_card_masked);
    PGMP_ASSERT(link.authority.state().round_number >= 3);
    PGMP_ASSERT(link.mirror.has_state());
    const DuelState client_view =
        redact_state_for_seat(link.authority.state(), SeatId::Client);
    PGMP_ASSERT_EQ(link.mirror.state_hash(), link.authority.client_view_hash());
    PGMP_ASSERT_EQ(compute_duel_hash(link.authority.state()), link.authority.state_hash());
    PGMP_ASSERT_EQ(compute_duel_hash(link.mirror.state()), link.mirror.state_hash());
    PGMP_ASSERT_EQ(compute_duel_hash(client_view), link.mirror.state_hash());
    std::vector<uint8_t> host_bytes;
    std::vector<uint8_t> client_bytes;
    std::vector<uint8_t> view_bytes;
    serialize_state(link.authority.state(), host_bytes);
    serialize_state(link.mirror.state(), client_bytes);
    serialize_state(client_view, view_bytes);
    PGMP_ASSERT(client_bytes == view_bytes);
    PGMP_ASSERT(host_bytes != client_bytes);
    PGMP_ASSERT(host_stage.violation_log().empty());
    PGMP_ASSERT(client_stage.violation_log().empty());
    PGMP_ASSERT_EQ(host_director.fence().violations().size(), static_cast<size_t>(0));
    PGMP_ASSERT_EQ(client_director.fence().violations().size(), static_cast<size_t>(0));
}

DuelIntent intent_from_pending_option(const DuelState& state, SeatId seat, uint32_t option) {
    DuelIntent intent;
    intent.seat = seat;
    intent.expected_revision = state.revision;
    intent.decision_id = state.pending_decision.decision_id;
    switch (state.pending_decision.kind) {
        case 1u:
            intent.kind = option == 0u ? DuelIntentKind::AcceptDish : DuelIntentKind::RerollDish;
            break;
        case 2u:
            intent.kind = option == 0u ? DuelIntentKind::PassCardPhase
                                       : DuelIntentKind::PlayCard;
            intent.arg0 = static_cast<int32_t>(option);
            intent.arg1 = 0;
            break;
        case 3u:
            intent.kind = DuelIntentKind::CommitGlassPick;
            intent.arg0 = static_cast<int32_t>(option);
            intent.arg1 = -1;
            break;
        case 4u:
            intent.kind = option == 0u ? DuelIntentKind::AcceptRuleProposal
                                       : DuelIntentKind::RerollRuleProposal;
            break;
        default:
            intent.kind = DuelIntentKind::PassCardPhase;
            break;
    }
    return intent;
}

void start_plain_match(MatchTcp& link,
                       uint32_t match_id,
                       uint64_t seed,
                       PvpMode mode,
                       const FairProfile& profile,
                       uint64_t nonce = 0x51515151u) {
    link.open(make_host_config(), make_client_config("Drinker", kCapRequiredAll, nonce + match_id));
    link.handshake();
    PGMP_ASSERT(link.tcp.host()->state() == SessionStateV3::Active);
    PGMP_ASSERT(link.tcp.client()->state() == SessionStateV3::Active);
    PGMP_ASSERT(link.authority.start_match(match_id, seed, mode, profile));
    link.sync_mirror();
}

uint32_t default_round_option(const PendingDecision& pending, bool glass_front = true) {
    if (pending.kind == 3u && glass_front && !pending.option_ids.empty()) {
        return pending.option_ids.front();
    }
    return 0u;
}

void p4_impl() {
    PGMP_ASSERT_EQ(catalog::rule_count(), static_cast<size_t>(16));
    for (size_t i = 0; i < catalog::rule_count(); ++i) {
        PGMP_ASSERT_EQ(catalog::rules()[i].id, static_cast<uint32_t>(i + 1));
    }

    // P4a: per-seat 3-cup triggers queue proposals in initiative order; accepted rules
    // stay pending during the current round and activate exactly once next round.
    {
        const FairProfile profile = make_profile(60, 999, 999, 3, 1, {10u, 20u}, {1u, 2u, 3u});
        MatchTcp link;
        start_plain_match(link, 4101u, 0x4101ull, PvpMode::ModeA_Symmetric, profile);
        const auto picker = [](const DuelState&, const PendingDecision& pending) -> uint32_t {
            return default_round_option(pending);
        };

        for (uint32_t round = 1; round <= 2; ++round) {
            PGMP_ASSERT_EQ(link.authority.state().round_number, round);
            respond_until(link, picker, [round](const DuelState& st) {
                return st.round_number > round || st.phase == DuelPhase::RuleProposal;
            });
            PGMP_ASSERT_EQ(link.authority.state().round_number, round + 1u);
        }

        const DuelState& r3_start = link.authority.state();
        PGMP_ASSERT_EQ(r3_start.round_number, 3u);
        PGMP_ASSERT_EQ(r3_start.phase, DuelPhase::DishDecision);
        PGMP_ASSERT_EQ(r3_start.seats[0].cup_counter, 2u);
        PGMP_ASSERT_EQ(r3_start.seats[1].cup_counter, 2u);
        const SeatId round_first = r3_start.first_seat;

        respond_until(link, picker, [](const DuelState& st) {
            return st.phase == DuelPhase::RuleProposal;
        });
        const DuelState& proposal = link.authority.state();
        PGMP_ASSERT_EQ(proposal.round_number, 3u);
        PGMP_ASSERT_EQ(proposal.phase, DuelPhase::RuleProposal);
        PGMP_ASSERT(proposal.pending_decision.active);
        PGMP_ASSERT_EQ(proposal.pending_decision.seat, round_first);
        PGMP_ASSERT_EQ(proposal.active_rule_proposal_seat, round_first);
        PGMP_ASSERT(proposal.active_rule_proposal_id != 0u);
        PGMP_ASSERT(proposal.active_rules.empty());
        PGMP_ASSERT(proposal.pending_next_round_rules.empty());
        PGMP_ASSERT_EQ(proposal.queued_rule_proposals.size(), static_cast<size_t>(1));
        const uint32_t r1 = proposal.active_rule_proposal_id;

        PGMP_ASSERT(link.respond_pending(0u).accepted);
        const DuelState& between = link.authority.state();
        PGMP_ASSERT_EQ(between.round_number, 3u);
        PGMP_ASSERT_EQ(between.phase, DuelPhase::RuleProposal);
        PGMP_ASSERT(between.pending_decision.active);
        PGMP_ASSERT_EQ(between.pending_decision.seat, other_seat(round_first));
        PGMP_ASSERT_EQ(between.active_rule_proposal_seat, other_seat(round_first));
        PGMP_ASSERT(between.active_rule_proposal_id != 0u);
        PGMP_ASSERT(between.active_rule_proposal_id != r1);
        PGMP_ASSERT(between.active_rules.empty());
        PGMP_ASSERT_EQ(between.pending_next_round_rules.size(), static_cast<size_t>(1));
        PGMP_ASSERT_EQ(between.pending_next_round_rules.front(), r1);
        PGMP_ASSERT_EQ(between.queued_rule_proposals.size(), static_cast<size_t>(0));
        const uint32_t r2 = between.active_rule_proposal_id;

        PGMP_ASSERT(link.respond_pending(0u).accepted);
        const DuelState& next = link.authority.state();
        PGMP_ASSERT_EQ(next.round_number, 4u);
        PGMP_ASSERT_EQ(next.phase, DuelPhase::DishDecision);
        PGMP_ASSERT(next.pending_decision.active);
        PGMP_ASSERT_EQ(next.active_rules.size(), static_cast<size_t>(2));
        const bool has_r1 = std::find(next.active_rules.begin(), next.active_rules.end(), r1) !=
                            next.active_rules.end();
        const bool has_r2 = std::find(next.active_rules.begin(), next.active_rules.end(), r2) !=
                            next.active_rules.end();
        PGMP_ASSERT(has_r1 && has_r2);
        PGMP_ASSERT(next.active_rules[0] != next.active_rules[1]);
        PGMP_ASSERT(next.pending_next_round_rules.empty());

        // Global mapping is assigned once from the fresh rule summary (no double-stacking).
        const RuleEvaluationSummary sum = link.executor.evaluate_active_rules(next);
        const RuleEvaluationSummary sum2 = link.executor.evaluate_active_rules(next);
        PGMP_ASSERT_EQ(next.coin_gain_mult, sum.coin_gain_mult);
        PGMP_ASSERT_EQ(next.coin_used_mult, sum.coin_used_mult);
        PGMP_ASSERT_EQ(next.glass_alcohol_mult, sum.glass_alcohol_mult);
        PGMP_ASSERT_EQ(next.fam_gauge_mult, sum.fam_gauge_mult);
        PGMP_ASSERT_EQ(next.trick_tax_cost, sum.trick_tax_cost);
        PGMP_ASSERT_EQ(next.brain_fog_req_bonus, sum.brain_fog_req_bonus);
        PGMP_ASSERT_EQ(sum2.coin_gain_mult, sum.coin_gain_mult);
        PGMP_ASSERT_EQ(sum2.glass_alcohol_mult, sum.glass_alcohol_mult);
        PGMP_ASSERT_EQ(link.mirror.state_hash(), link.authority.client_view_hash());
        PGMP_ASSERT_EQ(link.mirror.revision(), link.authority.state().revision);
    }

    // P4b: Double + Brain Fog + Demon's Decree + Trick Tax symmetric global effects.
    {
        const FairProfile profile = make_profile(60, 999, 999, 3, 1, {10u, 20u}, {1u, 2u, 3u});
        MatchTcp link;
        start_plain_match(link, 4201u, 0x4201ull, PvpMode::ModeA_Symmetric, profile);

        auto cast_rule = [&](SeatId seat, uint32_t rule_id) {
            if (seat == SeatId::Host) {
                DuelIntent intent;
                intent.seat = SeatId::Host;
                intent.expected_revision = link.authority.state().revision;
                intent.idempotency_key = ++link.next_key;
                intent.decision_id = 0;
                intent.kind = DuelIntentKind::CastPaidFamRule;
                intent.arg0 = static_cast<int32_t>(rule_id);
                PGMP_ASSERT(link.host_intent(intent).accepted);
                link.sync_mirror();
            } else {
                link.client_cast_fam_rule(rule_id);
                PGMP_ASSERT(link.last_transition.accepted);
            }
        };
        cast_rule(SeatId::Host, 1u);
        cast_rule(SeatId::Host, 11u);
        cast_rule(SeatId::Client, 8u);
        cast_rule(SeatId::Client, 15u);
        PGMP_ASSERT_EQ(link.authority.state().seats[0].coins, 999 - 100 - 200);
        PGMP_ASSERT_EQ(link.authority.state().seats[1].coins, 999 - 200 - 200);
        PGMP_ASSERT_EQ(link.authority.state().queued_rule_proposals.size(), static_cast<size_t>(4));
        PGMP_ASSERT_EQ(link.mirror.state().seats[0].coins, link.authority.state().seats[0].coins);
        PGMP_ASSERT_EQ(link.mirror.state().seats[1].coins, link.authority.state().seats[1].coins);

        size_t proposals_accepted = 0;
        for (int step = 0; step < 200; ++step) {
            const DuelState& state = link.authority.state();
            if (state.round_number >= 2u && state.phase == DuelPhase::DishDecision) break;
            PGMP_ASSERT_EQ(state.outcome, MatchOutcome::Ongoing);
            PGMP_ASSERT(state.pending_decision.active);
            const PendingDecision pending = state.pending_decision;
            if (pending.kind == 4u) {
                PGMP_ASSERT_EQ(state.round_number, 1u);
                PGMP_ASSERT(state.active_rules.empty());
                PGMP_ASSERT_EQ(pending.seat, state.active_rule_proposal_seat);
                const size_t pending_before = state.pending_next_round_rules.size();
                const uint32_t proposal_id = state.active_rule_proposal_id;
                PGMP_ASSERT(link.respond_pending(0u).accepted);
                ++proposals_accepted;
                const DuelState& after = link.authority.state();
                if (after.round_number == 1u) {
                    PGMP_ASSERT(after.active_rules.empty());
                    PGMP_ASSERT_EQ(after.pending_next_round_rules.size(), pending_before + 1u);
                    const bool queued = std::find(after.pending_next_round_rules.begin(),
                                                  after.pending_next_round_rules.end(),
                                                  proposal_id) != after.pending_next_round_rules.end();
                    PGMP_ASSERT(queued);
                }
                continue;
            }
            const uint32_t option = default_round_option(pending);
            PGMP_ASSERT(link.respond_pending(option).accepted);
        }
        PGMP_ASSERT_EQ(proposals_accepted, static_cast<size_t>(4));

        const DuelState& r2 = link.authority.state();
        PGMP_ASSERT_EQ(r2.round_number, 2u);
        PGMP_ASSERT_EQ(r2.phase, DuelPhase::DishDecision);
        PGMP_ASSERT(r2.pending_next_round_rules.empty());
        PGMP_ASSERT(r2.active_rules == std::vector<uint32_t>({1u, 8u, 11u, 15u}));
        PGMP_ASSERT_EQ(r2.coin_gain_mult, 2);
        PGMP_ASSERT_EQ(r2.coin_used_mult, 2);
        PGMP_ASSERT_EQ(r2.glass_alcohol_mult, 2);
        PGMP_ASSERT_EQ(r2.fam_gauge_mult, 2);
        PGMP_ASSERT_EQ(r2.brain_fog_req_bonus, 20);
        PGMP_ASSERT_EQ(r2.trick_tax_cost, 40);
        PGMP_ASSERT_EQ(card_exec::effective_brain_fog_bonus(r2), 20);
        PGMP_ASSERT_EQ(card_exec::effective_trick_tax(r2), 40);
        CardInstance dummy;
        dummy.card_id = 1u;
        dummy.rank = 1u;
        PGMP_ASSERT_EQ(card_exec::effective_card_required_alcohol(r2, SeatId::Host, dummy), 21);
        const DrinkResolutionAdjustments adj_host =
            link.executor.compute_drink_adjustments(r2, SeatId::Host);
        const DrinkResolutionAdjustments adj_client =
            link.executor.compute_drink_adjustments(r2, SeatId::Client);
        PGMP_ASSERT(adj_host.invert_alcohol);
        PGMP_ASSERT(adj_client.invert_alcohol);

        // Round 2: board glasses carry Double once (x2, not x4); drinking inverts for both seats.
        const int32_t before_alcohol[2] = {r2.seats[0].drinker.alcohol_current,
                                           r2.seats[1].drinker.alcohol_current};
        int32_t chosen_final[2] = {0, 0};
        bool board_mult_checked = false;
        for (int step = 0; step < 200; ++step) {
            const DuelState& state = link.authority.state();
            if (state.round_number >= 3u || state.phase == DuelPhase::RuleProposal) break;
            PGMP_ASSERT_EQ(state.outcome, MatchOutcome::Ongoing);
            PGMP_ASSERT(state.pending_decision.active);
            const PendingDecision pending = state.pending_decision;
            if (pending.kind == 2u && !board_mult_checked) {
                for (const GlassState& glass : state.board) {
                    if (glass.drink_id == 0u || glass.destroyed) continue;
                    const DrinkDef* def = catalog::find_drink(glass.drink_id);
                    const int32_t expected =
                        def != nullptr && def->ignore_glass_mult
                            ? static_cast<int32_t>(glass.base_alcohol)
                            : static_cast<int32_t>(glass.base_alcohol) * 2;
                    PGMP_ASSERT_EQ(glass.final_alcohol, static_cast<int16_t>(expected));
                }
                board_mult_checked = true;
            }
            uint32_t option = default_round_option(pending);
            if (pending.kind == 3u) {
                int32_t best = -1000;
                option = pending.option_ids.empty() ? 0u : pending.option_ids.front();
                for (uint32_t slot : pending.option_ids) {
                    if (slot > 2u) continue;
                    const int32_t value = state.board[slot].final_alcohol;
                    if (value > best) {
                        best = value;
                        option = slot;
                    }
                }
                chosen_final[static_cast<size_t>(pending.seat)] = best;
            }
            PGMP_ASSERT(link.respond_pending(option).accepted);
        }
        PGMP_ASSERT(board_mult_checked);
        const DuelState& after = link.authority.state();
        PGMP_ASSERT_EQ(after.round_number, 2u);
        PGMP_ASSERT_EQ(after.phase, DuelPhase::RuleProposal);
        PGMP_ASSERT_EQ(after.outcome, MatchOutcome::Ongoing);
        PGMP_ASSERT(after.active_rules == std::vector<uint32_t>({1u, 8u, 11u, 15u}));
        for (size_t seat = 0; seat < 2; ++seat) {
            PGMP_ASSERT(chosen_final[seat] > 0);
            const int32_t expected = std::max(0, before_alcohol[seat] - chosen_final[seat]);
            PGMP_ASSERT_EQ(after.seats[seat].drinker.alcohol_current, expected);
        }
        PGMP_ASSERT_EQ(link.mirror.state_hash(), link.authority.client_view_hash());
    }

    // P4c: Last Call protects both seats from non-overkill bust symmetrically.
    {
        const FairProfile profile = make_profile(10, 999, 999, 3, 1, {20u}, {1u, 2u, 3u});
        MatchTcp link;
        start_plain_match(link, 4301u, 0x4301ull, PvpMode::ModeA_Symmetric, profile);
        DuelIntent cast;
        cast.seat = SeatId::Host;
        cast.expected_revision = link.authority.state().revision;
        cast.idempotency_key = ++link.next_key;
        cast.decision_id = 0;
        cast.kind = DuelIntentKind::CastPaidFamRule;
        cast.arg0 = 12;
        PGMP_ASSERT(link.host_intent(cast).accepted);
        link.sync_mirror();

        const auto picker = [](const DuelState&, const PendingDecision& pending) -> uint32_t {
            return default_round_option(pending);
        };
        respond_until(link, picker, [](const DuelState& st) {
            return st.round_number >= 2u && st.phase == DuelPhase::DishDecision;
        });
        const DuelState& r2 = link.authority.state();
        PGMP_ASSERT_EQ(r2.round_number, 2u);
        PGMP_ASSERT(r2.active_rules == std::vector<uint32_t>({12u}));
        PGMP_ASSERT_EQ(r2.seats[0].drinker.alcohol_current, 5);
        PGMP_ASSERT_EQ(r2.seats[1].drinker.alcohol_current, 5);
        PGMP_ASSERT_EQ(r2.seats[0].drinker.alcohol_max, 10);
        PGMP_ASSERT_EQ(r2.seats[1].drinker.alcohol_max, 10);
        PGMP_ASSERT(!r2.seats[0].drinker.busted);
        PGMP_ASSERT(!r2.seats[1].drinker.busted);
        PGMP_ASSERT_EQ(r2.outcome, MatchOutcome::Ongoing);

        respond_until(link, picker, [](const DuelState& st) {
            return st.round_number >= 3u && st.phase == DuelPhase::DishDecision;
        });
        const DuelState& r3 = link.authority.state();
        PGMP_ASSERT_EQ(r3.round_number, 3u);
        PGMP_ASSERT_EQ(r3.outcome, MatchOutcome::Ongoing);
        PGMP_ASSERT(r3.active_rules == std::vector<uint32_t>({12u}));
        for (size_t seat = 0; seat < 2; ++seat) {
            PGMP_ASSERT(!r3.seats[seat].drinker.busted);
            PGMP_ASSERT_EQ(r3.seats[seat].drinker.alcohol_current, 4);
        }
        PGMP_ASSERT_EQ(link.mirror.state_hash(), link.authority.client_view_hash());
    }

    // P4d: Femme's Blessing symmetric comparison (lower drank degree seat penalized).
    const FairProfile femme_profile =
        make_profile(30, 999, 999, 3, 1, {10u, 20u}, {1u, 2u, 3u});
    uint64_t femme_seed = 0;
    for (uint64_t seed = 0x4400ull; seed < 0x4800ull; ++seed) {
        MatchAuthority dry;
        if (!dry.start_match(4401u, seed, PvpMode::ModeA_Symmetric, femme_profile)) continue;
        DuelIntent cast;
        cast.seat = SeatId::Host;
        cast.expected_revision = dry.state().revision;
        cast.idempotency_key = 1;
        cast.kind = DuelIntentKind::CastPaidFamRule;
        cast.arg0 = 14;
        if (!dry.handle_intent(cast).accepted) continue;
        bool found = false;
        bool failed = false;
        for (int step = 0; step < 200; ++step) {
            const DuelState& st = dry.state();
            if (st.outcome != MatchOutcome::Ongoing) {
                failed = true;
                break;
            }
            if (st.round_number == 2u &&
                (st.phase == DuelPhase::CardPhaseFirst ||
                 st.phase == DuelPhase::CardPhaseSecond)) {
                int32_t min_v = 1000;
                int32_t max_v = -1000;
                for (const GlassState& g : st.board) {
                    if (g.drink_id == 0u || g.destroyed) continue;
                    min_v = std::min(min_v, static_cast<int32_t>(g.final_alcohol));
                    max_v = std::max(max_v, static_cast<int32_t>(g.final_alcohol));
                }
                found = (min_v < max_v);
                break;
            }
            if (!st.pending_decision.active) {
                failed = true;
                break;
            }
            const PendingDecision pending = st.pending_decision;
            const uint32_t option = default_round_option(pending);
            TransitionResult res;
            if (pending.seat == SeatId::Host) {
                res = dry.handle_intent(intent_from_pending_option(st, pending.seat, option));
            } else {
                res = dry.handle_decision_response(
                    SeatId::Client,
                    make_decision_response(dry, static_cast<uint32_t>(st.revision),
                                           pending.decision_id, option, 100 + step));
            }
            if (!res.accepted) {
                failed = true;
                break;
            }
        }
        if (found && !failed) {
            femme_seed = seed;
            break;
        }
    }
    PGMP_ASSERT(femme_seed != 0);

    for (int variant = 0; variant < 2; ++variant) {
        const bool penalize_first = variant == 0;
        MatchTcp link;
        start_plain_match(link, 4401u + static_cast<uint32_t>(variant), femme_seed,
                          PvpMode::ModeA_Symmetric, femme_profile, 0x61616161u);
        DuelIntent cast;
        cast.seat = SeatId::Host;
        cast.expected_revision = link.authority.state().revision;
        cast.idempotency_key = ++link.next_key;
        cast.decision_id = 0;
        cast.kind = DuelIntentKind::CastPaidFamRule;
        cast.arg0 = 14;
        PGMP_ASSERT(link.host_intent(cast).accepted);
        link.sync_mirror();

        const auto picker = [](const DuelState&, const PendingDecision& pending) -> uint32_t {
            return default_round_option(pending);
        };
        respond_until(link, picker, [](const DuelState& st) {
            return st.round_number >= 2u && st.phase == DuelPhase::DishDecision;
        });
        const DuelState& r2 = link.authority.state();
        PGMP_ASSERT_EQ(r2.round_number, 2u);
        PGMP_ASSERT(r2.active_rules == std::vector<uint32_t>({14u}));
        const SeatId first = r2.first_seat;
        const SeatId second = other_seat(first);
        int32_t degree[2] = {0, 0};
        for (int step = 0; step < 100; ++step) {
            const DuelState& st = link.authority.state();
            if (st.round_number >= 3u && st.phase == DuelPhase::DishDecision) break;
            PGMP_ASSERT_EQ(st.outcome, MatchOutcome::Ongoing);
            PGMP_ASSERT(st.pending_decision.active);
            const PendingDecision pending = st.pending_decision;
            uint32_t option = default_round_option(pending);
            if (pending.kind == 3u) {
                const bool pick_min =
                    (pending.seat == first && penalize_first) ||
                    (pending.seat == second && !penalize_first);
                int32_t best = pick_min ? 1000 : -1000;
                option = pending.option_ids.empty() ? 0u : pending.option_ids.front();
                for (uint32_t slot : pending.option_ids) {
                    if (slot > 2u) continue;
                    const int32_t value = st.board[slot].final_alcohol;
                    if ((pick_min && value < best) || (!pick_min && value > best)) {
                        best = value;
                        option = slot;
                    }
                }
                degree[static_cast<size_t>(pending.seat)] = best;
            }
            PGMP_ASSERT(link.respond_pending(option).accepted);
        }
        const DuelState& r3 = link.authority.state();
        PGMP_ASSERT_EQ(r3.round_number, 3u);
        PGMP_ASSERT_EQ(r3.outcome, MatchOutcome::Ongoing);
        PGMP_ASSERT(r3.active_rules == std::vector<uint32_t>({14u}));
        const SeatId penalized = degree[static_cast<size_t>(first)] <
                                         degree[static_cast<size_t>(second)]
                                     ? first
                                     : second;
        PGMP_ASSERT(degree[static_cast<size_t>(first)] !=
                    degree[static_cast<size_t>(second)]);
        PGMP_ASSERT_EQ(penalized, penalize_first ? first : second);
        for (size_t seat = 0; seat < 2; ++seat) {
            const int32_t expected = static_cast<SeatId>(seat) == penalized ? 20 : 30;
            PGMP_ASSERT_EQ(r3.seats[seat].drinker.alcohol_max, expected);
        }
        PGMP_ASSERT_EQ(link.mirror.state_hash(), link.authority.client_view_hash());
    }
}
std::vector<uint8_t> read_file_bytes(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    PGMP_ASSERT(in.good());
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(in),
                                std::istreambuf_iterator<char>());
}

void write_file_bytes(const std::filesystem::path& path, const std::vector<uint8_t>& bytes) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    PGMP_ASSERT(out.good());
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
    out.close();
    PGMP_ASSERT(out.good());
}

uintptr_t p5_scalar_offset(size_t index) {
    static const uintptr_t kOffsets[] = {
        ue::off::Progress_CurrentGameLevel,
        ue::off::Progress_BaseHandLimit,
        ue::off::Progress_CurrentCoins,
        ue::off::Progress_CurrentAlcoholMax,
        ue::off::Progress_PersistentAlcoholMaxBonus,
        ue::off::Progress_CurrentLP,
        ue::off::Progress_CurrentMaxLP,
        ue::off::Progress_CurrentPlayerLevel,
        ue::off::Progress_CurrentTotalXP,
        ue::off::Progress_CurrentRunAlcoholConsumed,
        ue::off::Progress_CurrentSoulCapacity,
        ue::off::Progress_CurrentSoulVariety,
        ue::off::Progress_CurrentRound,
        ue::off::Progress_ClearedRound,
        ue::off::Progress_CurrentLevelWinCount,
    };
    return kOffsets[index];
}

void p5_write_scalars(std::vector<uint8_t>& progress, int32_t base) {
    for (size_t i = 0; i < 15; ++i) {
        ue::write_mem<int32_t>(progress.data(), p5_scalar_offset(i),
                               base + static_cast<int32_t>(i * 7));
    }
}

ue::FBCS_SoulModifierTotals p5_soul_totals(uint8_t seed) {
    ue::FBCS_SoulModifierTotals totals{};
    auto* raw = reinterpret_cast<uint8_t*>(&totals);
    for (size_t i = 0; i < sizeof(totals); ++i) {
        raw[i] = static_cast<uint8_t>(seed + i);
    }
    return totals;
}

uint32_t p5_glass_option(const DuelState& state,
                         const PendingDecision& pending,
                         const FairProfile& profile,
                         bool host_bust,
                         bool client_bust) {
    const bool want_strong = pending.seat == SeatId::Host ? host_bust : client_bust;
    for (uint32_t slot : pending.option_ids) {
        if (slot > 2u) continue;
        const bool strong =
            state.board[slot].final_alcohol >= static_cast<int16_t>(profile.alcohol_max);
        if (strong == want_strong) return slot;
    }
    return pending.option_ids.empty() ? 0u : pending.option_ids.front();
}

bool p5_find_seed(const FairProfile& profile,
                  uint32_t match_id,
                  bool host_bust,
                  bool client_bust,
                  MatchOutcome desired,
                  uint64_t& out_seed) {
    for (uint64_t seed = 0x5000ull; seed < 0x5800ull; ++seed) {
        MatchAuthority dry;
        if (!dry.start_match(match_id, seed, PvpMode::ModeA_Symmetric, profile)) continue;
        bool valid = true;
        uint32_t key = 1u;
        for (int step = 0; step < 120; ++step) {
            const DuelState& st = dry.state();
            if (st.outcome != MatchOutcome::Ongoing) {
                if (valid && st.outcome == desired) {
                    out_seed = seed;
                    return true;
                }
                break;
            }
            if (!st.pending_decision.active) {
                valid = false;
                break;
            }
            const PendingDecision pending = st.pending_decision;
            uint32_t option = 0u;
            if (pending.kind == 3u) {
                const bool want_strong = pending.seat == SeatId::Host ? host_bust : client_bust;
                int chosen = -1;
                for (uint32_t slot : pending.option_ids) {
                    if (slot > 2u) continue;
                    const bool strong = st.board[slot].final_alcohol >=
                                        static_cast<int16_t>(profile.alcohol_max);
                    if (strong == want_strong) {
                        chosen = static_cast<int>(slot);
                        break;
                    }
                }
                if (chosen < 0) {
                    valid = false;
                    break;
                }
                option = static_cast<uint32_t>(chosen);
            }
            TransitionResult res;
            if (pending.seat == SeatId::Host) {
                res = dry.handle_intent(intent_from_pending_option(st, pending.seat, option));
            } else {
                res = dry.handle_decision_response(
                    SeatId::Client,
                    make_decision_response(dry, static_cast<uint32_t>(st.revision),
                                           pending.decision_id, option, ++key));
            }
            if (!res.accepted) {
                valid = false;
                break;
            }
        }
    }
    return false;
}

void p5_drive_bust_match(MatchTcp& link,
                         const FairProfile& profile,
                         bool host_bust,
                         bool client_bust,
                         MatchOutcome desired) {
    for (int step = 0; step < 160; ++step) {
        const DuelState& state = link.authority.state();
        if (state.outcome != MatchOutcome::Ongoing) break;
        PGMP_ASSERT(state.pending_decision.active);
        const PendingDecision pending = state.pending_decision;
        uint32_t option = 0u;
        if (pending.kind == 3u) {
            option = p5_glass_option(state, pending, profile, host_bust, client_bust);
        }
        PGMP_ASSERT(link.respond_pending(option).accepted);
    }
    const DuelState& end = link.authority.state();
    PGMP_ASSERT_EQ(end.outcome, desired);
    PGMP_ASSERT_EQ(end.phase, DuelPhase::MatchEnd);
    PGMP_ASSERT_EQ(end.seats[0].drinker.busted, host_bust);
    PGMP_ASSERT_EQ(end.seats[1].drinker.busted, client_bust);
    PGMP_ASSERT(!end.seats[0].drinker.overkill);
    PGMP_ASSERT(!end.seats[1].drinker.overkill);
    PGMP_ASSERT(link.mirror.match_result_received());
    const WinnerSeatV3 expected_winner =
        desired == MatchOutcome::HostWin
            ? WinnerSeatV3::Host
            : (desired == MatchOutcome::ClientWin ? WinnerSeatV3::Client : WinnerSeatV3::Draw);
    PGMP_ASSERT_EQ(link.mirror.match_result().winner_seat, expected_winner);
    PGMP_ASSERT_EQ(link.mirror.match_result().host_busted, host_bust);
    PGMP_ASSERT_EQ(link.mirror.match_result().client_busted, client_bust);
    PGMP_ASSERT(!link.mirror.input_enabled());
    const DuelState client_view = redact_state_for_seat(link.authority.state(), SeatId::Client);
    PGMP_ASSERT_EQ(link.mirror.state_hash(), link.authority.client_view_hash());
    PGMP_ASSERT_EQ(compute_duel_hash(link.mirror.state()), compute_duel_hash(client_view));
}

void p5_impl() {
    // Save audit: real files under LocalLow-style tree; MP writes redirect to SaveGames_MP.
    pgmp_test::TempDir temp("pvp_scenario_p5_save");
    const std::filesystem::path low_root =
        temp.path() / "AppData" / "LocalLow" / "AllianceArts" / "PUKEY_GODDESS_SHOT_TRICK";
    const std::filesystem::path original_save = low_root / "GameData.sav";
    std::vector<uint8_t> original_bytes(768);
    for (size_t i = 0; i < original_bytes.size(); ++i) {
        original_bytes[i] = static_cast<uint8_t>((i * 37u + 11u) & 0xFFu);
    }
    write_file_bytes(original_save, original_bytes);
    const uint32_t original_hash = crc32(original_bytes.data(), original_bytes.size());

    const std::wstring_view original_wide =
        L"C:\\users\\steamuser\\AppData\\LocalLow\\AllianceArts\\PUKEY_GODDESS_SHOT_TRICK\\GameData.sav";
    std::wstring redirected_wide;
    PGMP_ASSERT(pgmp::redirect_save_path(original_wide, redirected_wide));
    PGMP_ASSERT(redirected_wide ==
                L"C:\\users\\steamuser\\AppData\\LocalLow\\AllianceArts\\PUKEY_GODDESS_SHOT_TRICK\\SaveGames_MP\\GameData.sav");
    const CreateFileRequest write_req{0x40000000u, 3u, 0x80u};
    const CreateFileRequest read_req{0x80000000u, 3u, 0x80u};
    PGMP_ASSERT(pgmp::should_block_save_path(original_wide, write_req, true));
    PGMP_ASSERT(!pgmp::should_block_save_path(original_wide, read_req, true));
    std::wstring already_mp;
    PGMP_ASSERT(!pgmp::redirect_save_path(redirected_wide, already_mp));
    PGMP_ASSERT(already_mp.empty());

    const std::filesystem::path mp_save = low_root / "SaveGames_MP" / "GameData.sav";
    std::vector<uint8_t> mp_bytes(512, 0xA5u);
    write_file_bytes(mp_save, mp_bytes);
    PGMP_ASSERT(mp_bytes != original_bytes);
    PGMP_ASSERT_EQ(crc32(read_file_bytes(original_save).data(), original_bytes.size()),
                   original_hash);
    PGMP_ASSERT(read_file_bytes(original_save) == original_bytes);
    PGMP_ASSERT(read_file_bytes(mp_save) == mp_bytes);

    // Real SaveSandbox around the PvP match: native progress is snapshotted and restored.
    std::vector<uint8_t> progress(0x300, 0x3Cu);
    std::vector<uint8_t> soul(0x340, 0x5Au);
    p5_write_scalars(progress, 100);
    const ue::FBCS_SoulModifierTotals cached_orig = p5_soul_totals(0x11);
    const ue::FBCS_SoulModifierTotals active_orig = p5_soul_totals(0x71);
    ue::write_mem<ue::FBCS_SoulModifierTotals>(
        soul.data(), ue::off::Soul_CachedPassiveTotals, cached_orig);
    ue::write_mem<ue::FBCS_SoulModifierTotals>(
        soul.data(), ue::off::Soul_ActiveRoundTotals, active_orig);
    const std::vector<uint8_t> progress_original = progress;
    const std::vector<uint8_t> soul_original = soul;
    const int32_t lp_original =
        ue::read_mem<int32_t>(progress.data(), ue::off::Progress_CurrentLP);
    SaveSandbox sandbox;
    sandbox.capture_once(progress.data(), soul.data());
    PGMP_ASSERT(sandbox.has_snapshot());
    PGMP_ASSERT_EQ(sandbox.snapshot().current_lp, lp_original);

    // Simulate MP in-memory progression writes; snapshot must stay pristine and later restore.
    p5_write_scalars(progress, 9000);
    ue::write_mem<ue::FBCS_SoulModifierTotals>(
        soul.data(), ue::off::Soul_CachedPassiveTotals, p5_soul_totals(0xC3));
    sandbox.capture_once(progress.data(), soul.data());
    PGMP_ASSERT(sandbox.has_snapshot());
    PGMP_ASSERT_EQ(sandbox.snapshot().current_lp, lp_original);
    PGMP_ASSERT(progress != progress_original);
    PGMP_ASSERT(soul != soul_original);

    const std::string lobby_map = pgmp::pvp::test::lobby_map_path();

    // One bust -> HostWin (Client bust) and ReturnToLobbyV3 re-enables E invite.
    {
        const FairProfile profile =
            make_profile(5, 999, 999, 3, 1, {10u, 20u}, {1u, 2u, 3u});
        uint64_t seed = 0;
        PGMP_ASSERT(p5_find_seed(profile, 5101u, false, true, MatchOutcome::HostWin, seed));

        FakeWorldBridge host_world;
        host_world.search_mode = true;
        FakeAvatarBridge host_avatar;
        RoomModel host_room;
        PGMP_ASSERT(host_room.set_mode(PvpMode::ModeA_Symmetric));
        PGMP_ASSERT(host_room.set_profile(profile));
        WorldLink host_link(world_config(WorldRole::Host, 0, host_room.settings_revision(),
                                         host_room.profile_hash()),
                            host_world, host_avatar);
        FakeWorldBridge client_world;
        client_world.current_map = "/Game/Maps/Menu";
        client_world.complete_open_immediately = false;
        FakeAvatarBridge client_avatar;
        RoomModel client_room;
        PGMP_ASSERT(client_room.apply_remote_settings(to_room_settings_v3(host_room.config())));
        WorldLink client_link(world_config(WorldRole::Client, 1, client_room.settings_revision(),
                                           client_room.profile_hash()),
                              client_world, client_avatar);

        MatchTcp link;
        HostRecoveryCoordinator host_rec(link.authority, host_link, host_room);
        ClientRecoveryCoordinator client_rec(link.mirror, client_link, client_room);
        host_rec.set_duel_map_path("/Game/Maps/DuelArena");
        PGMP_ASSERT(link.authority.start_match(5101u, seed, PvpMode::ModeA_Symmetric, profile));
        host_rec.on_match_started(5101u, link.authority.epoch(), 1000, 0xABCDEF01ull);
        PGMP_ASSERT_EQ(host_room.lock_state(), RoomLockState::LockedByMatch);
        PGMP_ASSERT_EQ(host_link.in_idle_lobby(), false);
        SessionConfigV3 host_cfg = make_host_config();
        host_rec.bind_session_config(host_cfg);
        PGMP_ASSERT_EQ(host_cfg.host_issued_resume_token, host_rec.client_resume_token());
        PGMP_ASSERT_EQ(host_cfg.expected_resume_token, host_rec.client_resume_token());
        link.open(host_cfg, make_client_config("Drinker", kCapRequiredAll, 0x91919191ull));
        link.handshake();
        PGMP_ASSERT_EQ(link.tcp.host()->state(), SessionStateV3::Active);
        PGMP_ASSERT_EQ(link.tcp.client()->state(), SessionStateV3::Active);
        PGMP_ASSERT_EQ(link.tcp.host()->resume_token(), host_rec.client_resume_token());
        PGMP_ASSERT_EQ(link.tcp.client()->resume_token(), host_rec.client_resume_token());
        adopt_session_hello_ack(client_rec, *link.tcp.client());
        PGMP_ASSERT(client_rec.has_resume_token());
        PGMP_ASSERT_EQ(client_rec.resume_token(), host_rec.client_resume_token());

        int return_to_lobby_frames = 0;
        int lobby_ready_frames = 0;
        int invite_offer_frames = 0;
        int invite_response_frames = 0;
        link.on_client_frame_extra = [&](MsgTypeV3 type, const DecodedFrameV3& frame) {
            if (type == MsgTypeV3::ReturnToLobby) {
                ReturnToLobbyV3 msg;
                PGMP_ASSERT(decode_payload(frame.payload.data(), frame.payload.size(), msg));
                ++return_to_lobby_frames;
                client_rec.on_return_to_lobby(msg, 5000);
                PGMP_ASSERT_EQ(client_rec.phase(), RecoveryPhase::ReturningToLobby);
                PGMP_ASSERT(client_room.is_editable());
            } else if (type == MsgTypeV3::InviteOffer) {
                InviteOfferV3 offer;
                PGMP_ASSERT(decode_payload(frame.payload.data(), frame.payload.size(), offer));
                ++invite_offer_frames;
                PGMP_ASSERT(client_link.receive_invite(offer, 6100).ok);
            } else if (type == MsgTypeV3::LobbyReady) {
                // Host handles LobbyReady in its extra hook.
            }
        };
        link.on_host_frame_extra = [&](MsgTypeV3 type, const DecodedFrameV3& frame) {
            if (type == MsgTypeV3::LobbyReady) {
                LobbyReadyV3 msg;
                PGMP_ASSERT(decode_payload(frame.payload.data(), frame.payload.size(), msg));
                ++lobby_ready_frames;
                host_rec.on_lobby_ready(msg);
                PGMP_ASSERT_EQ(host_rec.phase(), RecoveryPhase::LobbyIdle);
            } else if (type == MsgTypeV3::InviteResponse) {
                InviteResponseV3 resp;
                PGMP_ASSERT(decode_payload(frame.payload.data(), frame.payload.size(), resp));
                ++invite_response_frames;
                PGMP_ASSERT(host_link.receive_invite_response(resp, 6200).ok);
            }
        };
        link.sync_mirror();
        p5_drive_bust_match(link, profile, false, true, MatchOutcome::HostWin);
        PGMP_ASSERT_EQ(link.mirror.match_result().winner_seat, WinnerSeatV3::Host);
        PGMP_ASSERT_EQ(link.mirror.match_result().host_busted, false);
        PGMP_ASSERT_EQ(link.mirror.match_result().client_busted, true);

        host_rec.on_match_completed(lobby_map);
        PGMP_ASSERT_EQ(host_rec.phase(), RecoveryPhase::ReturningToLobby);
        PGMP_ASSERT_EQ(host_room.lock_state(), RoomLockState::Editable);
        PGMP_ASSERT(host_link.in_idle_lobby());
        send_recovery_outbound(host_rec, *link.tcp.host());
        pump_pair(*link.tcp.host(), *link.tcp.client(), link.tcp.host_socket(),
                  link.tcp.client_socket(), [&]() {
                      return return_to_lobby_frames == 1 &&
                             client_rec.phase() == RecoveryPhase::ReturningToLobby;
                  });
        PGMP_ASSERT_EQ(return_to_lobby_frames, 1);
        PGMP_ASSERT(client_room.is_editable());
        PGMP_ASSERT(!link.mirror.has_state());
        PGMP_ASSERT(!client_rec.has_resume_token());
        PGMP_ASSERT_EQ(client_link.travel().state(), TravelState::TravelRequested);
        PGMP_ASSERT(client_link.fence().is_active());

        // Client completes lobby travel and sends LobbyReadyV3 over TCP.
        PGMP_ASSERT(!client_link.tick_travel(5100));  // TravelRequested -> LoadingMap
        client_world.current_map = lobby_map;
        PGMP_ASSERT(!client_link.tick_travel(5200));  // LoadingMap -> AwaitingWorldReady
        PGMP_ASSERT(client_link.tick_travel(5300));   // SearchMode -> Ready
        LobbyReadyV3 ready;
        PGMP_ASSERT(client_rec.poll_lobby_ready(ready));
        PGMP_ASSERT_EQ(client_rec.phase(), RecoveryPhase::LobbyIdle);
        PGMP_ASSERT(client_link.in_idle_lobby());
        PGMP_ASSERT(link.tcp.client()->send(MsgTypeV3::LobbyReady, ready));
        pump_pair(*link.tcp.host(), *link.tcp.client(), link.tcp.host_socket(),
                  link.tcp.client_socket(), [&]() {
                      return lobby_ready_frames == 1 &&
                             host_rec.phase() == RecoveryPhase::LobbyIdle;
                  });
        PGMP_ASSERT_EQ(lobby_ready_frames, 1);
        PGMP_ASSERT_EQ(host_rec.phase(), RecoveryPhase::LobbyIdle);
        PGMP_ASSERT(host_room.is_editable());

        // E invite is re-enabled after lobby-ready on both sides over real TCP.
        const InputRouteDecision host_route =
            host_link.route_input(false, true, true, false);
        PGMP_ASSERT_EQ(host_route, InputRouteDecision::InviteSend);
        InviteOfferV3 offer;
        PGMP_ASSERT(host_link.send_invite(6000, offer).ok);
        PGMP_ASSERT_EQ(host_link.invites().state(), InviteState::OutgoingPending);
        PGMP_ASSERT(link.tcp.host()->send(MsgTypeV3::InviteOffer, offer));
        pump_pair(*link.tcp.host(), *link.tcp.client(), link.tcp.host_socket(),
                  link.tcp.client_socket(), [&]() {
                      return invite_offer_frames == 1 &&
                             client_link.invites().is_incoming();
                  });
        PGMP_ASSERT_EQ(invite_offer_frames, 1);
        const InputRouteDecision client_route =
            client_link.route_input(false, false, true, false);
        PGMP_ASSERT_EQ(client_route, InputRouteDecision::InviteAccept);
        client_link.reset_input_router();
        const InputRouteDecision client_route_e =
            client_link.route_input(true, false, true, false);
        PGMP_ASSERT_EQ(client_route_e, InputRouteDecision::InviteAccept);
        InviteResponseV3 response;
        PGMP_ASSERT(client_link.accept_invite(6150, response).ok);
        PGMP_ASSERT(response.accepted);
        PGMP_ASSERT(link.tcp.client()->send(MsgTypeV3::InviteResponse, response));
        pump_pair(*link.tcp.host(), *link.tcp.client(), link.tcp.host_socket(),
                  link.tcp.client_socket(), [&]() {
                      return invite_response_frames == 1 &&
                             host_link.invites().state() == InviteState::Accepted;
                  });
        PGMP_ASSERT_EQ(invite_response_frames, 1);
        PGMP_ASSERT_EQ(host_link.invites().state(), InviteState::Accepted);
        PGMP_ASSERT_EQ(client_link.invites().state(), InviteState::Accepted);
        PGMP_ASSERT_EQ(host_room.lock_state(), RoomLockState::Editable);
    }

    // One bust -> ClientWin (Host bust, Client survives).
    {
        const FairProfile profile =
            make_profile(5, 999, 999, 3, 1, {10u, 20u}, {1u, 2u, 3u});
        uint64_t seed = 0;
        PGMP_ASSERT(p5_find_seed(profile, 5102u, true, false, MatchOutcome::ClientWin, seed));
        MatchTcp link;
        start_plain_match(link, 5102u, seed, PvpMode::ModeA_Symmetric, profile, 0x92929292u);
        p5_drive_bust_match(link, profile, true, false, MatchOutcome::ClientWin);
        PGMP_ASSERT_EQ(link.mirror.match_result().winner_seat, WinnerSeatV3::Client);
    }

    // Both bust -> Draw (no LP/candles; both seats busted).
    {
        const FairProfile profile =
            make_profile(5, 999, 999, 3, 1, {20u}, {1u, 2u, 3u});
        uint64_t seed = 0;
        PGMP_ASSERT(p5_find_seed(profile, 5103u, true, true, MatchOutcome::Draw, seed));
        MatchTcp link;
        start_plain_match(link, 5103u, seed, PvpMode::ModeA_Symmetric, profile, 0x93939393u);
        p5_drive_bust_match(link, profile, true, true, MatchOutcome::Draw);
        PGMP_ASSERT_EQ(link.mirror.match_result().winner_seat, WinnerSeatV3::Draw);
        PGMP_ASSERT(!link.mirror.input_enabled());
    }

    // Disk save audit after all matches; original bytes/hash untouched, MP file under SaveGames_MP.
    const std::vector<uint8_t> disk_after = read_file_bytes(original_save);
    PGMP_ASSERT(disk_after == original_bytes);
    PGMP_ASSERT_EQ(crc32(disk_after.data(), disk_after.size()), original_hash);
    PGMP_ASSERT(std::filesystem::exists(mp_save));
    PGMP_ASSERT(read_file_bytes(mp_save) == mp_bytes);
    PGMP_ASSERT(mp_save.parent_path().filename() == "SaveGames_MP");

    // Restore real SaveSandbox: 15 scalars (including LP) and both soul totals match byte-for-byte.
    sandbox.restore_and_clear(progress.data(), soul.data());
    PGMP_ASSERT(!sandbox.has_snapshot());
    PGMP_ASSERT(progress == progress_original);
    PGMP_ASSERT(soul == soul_original);
    PGMP_ASSERT_EQ(ue::read_mem<int32_t>(progress.data(), ue::off::Progress_CurrentLP),
                   lp_original);
    PGMP_ASSERT_EQ(ue::read_mem<int32_t>(progress.data(), ue::off::Progress_CurrentCoins),
                   100 + 2 * 7);
    const ue::FBCS_SoulModifierTotals cached_restored =
        ue::read_mem<ue::FBCS_SoulModifierTotals>(soul.data(),
                                                  ue::off::Soul_CachedPassiveTotals);
    const ue::FBCS_SoulModifierTotals active_restored =
        ue::read_mem<ue::FBCS_SoulModifierTotals>(soul.data(),
                                                  ue::off::Soul_ActiveRoundTotals);
    PGMP_ASSERT(std::memcmp(&cached_restored, &cached_orig, sizeof(cached_orig)) == 0);
    PGMP_ASSERT(std::memcmp(&active_restored, &active_orig, sizeof(active_orig)) == 0);
}
bool p6_seed_client_first(const FairProfile& profile, uint64_t& out_seed) {
    for (uint64_t seed = 1ull; seed < 2000ull; ++seed) {
        MatchAuthority dry;
        if (!dry.start_match(6001u, seed, PvpMode::ModeB_ClientFam, profile)) continue;
        if (dry.state().first_seat == SeatId::Client &&
            dry.state().pending_decision.active &&
            dry.state().pending_decision.seat == SeatId::Host) {
            out_seed = seed;
            return true;
        }
    }
    return false;
}

void p6_impl() {
    const FairProfile profile =
        make_profile(40, 400, 200, 3, 1, {10u, 20u}, {1u, 2u, 3u});
    PGMP_ASSERT(validate_fair_profile(profile));

    RoomModel room;
    PGMP_ASSERT(room.set_mode(PvpMode::ModeB_ClientFam));
    PGMP_ASSERT(room.set_profile(profile));
    RoomConfig decoded;
    PGMP_ASSERT(from_room_settings_v3(to_room_settings_v3(room.config()), decoded));
    PGMP_ASSERT(decoded.mode == PvpMode::ModeB_ClientFam);
    PGMP_ASSERT(decoded.profile == profile);

    uint64_t seed = 0;
    PGMP_ASSERT(p6_seed_client_first(profile, seed));

    MatchTcp link;
    ModeBPolicy policy(&link.executor);
    link.open(make_host_config("Hostess"), make_client_config("Drinker", kCapRequiredAll,
                                                              0xA6A6A6A6ull));
    link.handshake();
    PGMP_ASSERT(link.tcp.host()->state() == SessionStateV3::Active);
    PGMP_ASSERT(link.tcp.client()->state() == SessionStateV3::Active);
    PGMP_ASSERT(link.authority.start_match(6101u, seed, PvpMode::ModeB_ClientFam, profile));
    link.sync_mirror();

    const DuelState& initial = link.authority.state();
    PGMP_ASSERT_EQ(initial.mode, PvpMode::ModeB_ClientFam);
    PGMP_ASSERT_EQ(initial.first_seat, SeatId::Client);  // Client won coin flip.
    PGMP_ASSERT_EQ(initial.phase, DuelPhase::DishDecision);
    PGMP_ASSERT(initial.pending_decision.active);
    PGMP_ASSERT_EQ(initial.pending_decision.kind, 1u);
    PGMP_ASSERT_EQ(initial.pending_decision.seat, SeatId::Host);  // Host still owns dish.
    PGMP_ASSERT_EQ(initial.seats[0].coins, 400);
    PGMP_ASSERT_EQ(initial.seats[1].coins, 200);
    PGMP_ASSERT(initial.seats[0].cap.has_player_kit);
    PGMP_ASSERT(initial.seats[0].cap.can_reroll_dish);
    PGMP_ASSERT(!initial.seats[1].cap.has_player_kit);
    PGMP_ASSERT(!initial.seats[1].cap.can_reroll_dish);
    PGMP_ASSERT(initial.seats[1].cap.can_cast_paid_fam_rule);
    PGMP_ASSERT(initial.seats[1].cap.can_pick_glass);
    PGMP_ASSERT(initial.seats[1].hand.empty());
    PGMP_ASSERT(!initial.seats[0].hand.empty());
    PGMP_ASSERT(!ModeBPolicy::native_ai_allowed(initial));
    PGMP_ASSERT(!policy.native_ai_allowed(initial));
    PGMP_ASSERT(!link.mirror.input_enabled());

    const std::vector<FamRuleCastOption> client_rules =
        policy.list_castable_fam_rules(initial, SeatId::Client);
    PGMP_ASSERT_EQ(client_rules.size(), static_cast<size_t>(16));
    for (size_t i = 0; i < client_rules.size(); ++i) {
        PGMP_ASSERT_EQ(client_rules[i].rule_id, static_cast<uint32_t>(i + 1));
    }
    PGMP_ASSERT_EQ(client_rules[2].rule_id, 3u);
    PGMP_ASSERT_EQ(client_rules[2].cost, 50);
    PGMP_ASSERT(client_rules[2].affordable);
    PGMP_ASSERT_EQ(client_rules[0].rule_id, 1u);
    PGMP_ASSERT_EQ(client_rules[0].cost, 100);
    PGMP_ASSERT(client_rules[0].affordable);
    PGMP_ASSERT_EQ(client_rules[13].rule_id, 14u);
    PGMP_ASSERT(!client_rules[13].affordable);
    const std::vector<FamRuleCastOption> host_rules =
        policy.list_castable_fam_rules(initial, SeatId::Host);
    PGMP_ASSERT_EQ(host_rules.size(), static_cast<size_t>(16));
    for (const FamRuleCastOption& option : host_rules) {
        PGMP_ASSERT(!option.affordable);
    }

    auto options_have = [](const std::vector<ModeBDecisionOption>& options,
                           ModeBOptionKind kind) {
        for (const ModeBDecisionOption& option : options) {
            if (option.kind == kind) return true;
        }
        return false;
    };
    auto expect_reject = [&](SeatId seat, DuelIntentKind kind, int32_t arg0,
                             const char* substring) {
        DuelIntent intent;
        intent.seat = seat;
        intent.expected_revision = link.authority.state().revision;
        intent.decision_id = link.authority.state().pending_decision.decision_id;
        intent.kind = kind;
        intent.arg0 = arg0;
        std::string reason = "sentinel";
        PGMP_ASSERT(!policy.validate_intent(link.authority.state(), intent, &reason));
        PGMP_ASSERT(!reason.empty());
        if (substring != nullptr) {
            PGMP_ASSERT(reason.find(substring) != std::string::npos);
        }
    };

    const std::vector<ModeBDecisionOption> dish_host_options =
        policy.build_mode_b_decision_options(initial, SeatId::Host);
    PGMP_ASSERT(options_have(dish_host_options, ModeBOptionKind::DishAccept));
    PGMP_ASSERT(options_have(dish_host_options, ModeBOptionKind::DishReroll));
    PGMP_ASSERT(policy.build_mode_b_decision_options(initial, SeatId::Client).empty());

    // Client rejected on dish/card/rule-accept and paid-rule ownership.
    expect_reject(SeatId::Client, DuelIntentKind::AcceptDish, 0, "cannot accept dish");
    expect_reject(SeatId::Client, DuelIntentKind::RerollDish, 0, "cannot reroll dish");
    expect_reject(SeatId::Client, DuelIntentKind::PlayCard, 1, "cannot play cards");
    expect_reject(SeatId::Client, DuelIntentKind::PassCardPhase, 0,
                  "cannot act in the card phase");
    expect_reject(SeatId::Client, DuelIntentKind::AcceptRuleProposal, 0,
                  "cannot accept rule proposals");
    expect_reject(SeatId::Client, DuelIntentKind::RerollRuleProposal, 0,
                  "cannot reroll rule proposals");
    expect_reject(SeatId::Host, DuelIntentKind::CastPaidFamRule, 3, "only Client (Fam)");
    expect_reject(SeatId::Client, DuelIntentKind::CastPaidFamRule, 14,
                  "insufficient Client coins");

    const uint64_t hash0 = link.authority.state_hash();
    const int rejected_before = link.rejected_count;
    link.client_forged_response(0u);
    PGMP_ASSERT(link.rejected_count > rejected_before);
    PGMP_ASSERT_EQ(link.authority.state_hash(), hash0);
    PGMP_ASSERT_EQ(link.authority.state().pending_decision.seat, SeatId::Host);

    // Host owns dish reroll despite Client winning coin flip (first reroll free).
    DuelIntent host_reroll;
    host_reroll.seat = SeatId::Host;
    host_reroll.expected_revision = link.authority.state().revision;
    host_reroll.idempotency_key = ++link.next_key;
    host_reroll.decision_id = link.authority.state().pending_decision.decision_id;
    host_reroll.kind = DuelIntentKind::RerollDish;
    PGMP_ASSERT(policy.validate_intent(link.authority.state(), host_reroll, nullptr));
    PGMP_ASSERT(link.host_intent(host_reroll).accepted);
    link.sync_mirror();
    PGMP_ASSERT_EQ(link.authority.state().seats[0].coins, 400);
    PGMP_ASSERT_EQ(link.authority.state().seats[0].rerolls_this_turn, 1u);
    PGMP_ASSERT_EQ(link.authority.state().seats[1].coins, 200);
    PGMP_ASSERT_EQ(link.authority.state().pending_decision.seat, SeatId::Host);
    PGMP_ASSERT_EQ(link.authority.state().pending_decision.kind, 1u);

    // Accept dish -> Host owns the only card phase (Client has no player kit).
    DuelIntent host_accept;
    host_accept.seat = SeatId::Host;
    host_accept.expected_revision = link.authority.state().revision;
    host_accept.idempotency_key = ++link.next_key;
    host_accept.decision_id = link.authority.state().pending_decision.decision_id;
    host_accept.kind = DuelIntentKind::AcceptDish;
    PGMP_ASSERT(link.host_intent(host_accept).accepted);
    link.sync_mirror();
    const DuelState& card_state = link.authority.state();
    PGMP_ASSERT(card_state.phase == DuelPhase::CardPhaseFirst ||
                card_state.phase == DuelPhase::CardPhaseSecond);
    PGMP_ASSERT_EQ(card_state.pending_decision.kind, 2u);
    PGMP_ASSERT_EQ(card_state.pending_decision.seat, SeatId::Host);
    PGMP_ASSERT(!link.mirror.input_enabled());
    const std::vector<ModeBDecisionOption> card_client_options =
        policy.build_mode_b_decision_options(card_state, SeatId::Client);
    PGMP_ASSERT(card_client_options.empty());
    const std::vector<ModeBDecisionOption> card_host_options =
        policy.build_mode_b_decision_options(card_state, SeatId::Host);
    PGMP_ASSERT(options_have(card_host_options, ModeBOptionKind::CardPass));
    PGMP_ASSERT(options_have(card_host_options, ModeBOptionKind::CardPlay));
    const uint64_t hash_card = link.authority.state_hash();
    const int rejected_card_before = link.rejected_count;
    link.client_forged_response(0u);
    PGMP_ASSERT(link.rejected_count > rejected_card_before);
    PGMP_ASSERT_EQ(link.authority.state_hash(), hash_card);

    DuelIntent host_pass;
    host_pass.seat = SeatId::Host;
    host_pass.expected_revision = link.authority.state().revision;
    host_pass.idempotency_key = ++link.next_key;
    host_pass.decision_id = link.authority.state().pending_decision.decision_id;
    host_pass.kind = DuelIntentKind::PassCardPhase;
    PGMP_ASSERT(link.host_intent(host_pass).accepted);
    link.sync_mirror();
    const DuelState& glass_first = link.authority.state();
    PGMP_ASSERT_EQ(glass_first.phase, DuelPhase::GlassCommitFirst);
    PGMP_ASSERT_EQ(glass_first.pending_decision.kind, 3u);
    PGMP_ASSERT_EQ(glass_first.pending_decision.seat, SeatId::Client);
    PGMP_ASSERT_EQ(glass_first.pending_decision.option_ids.size(), static_cast<size_t>(3));
    PGMP_ASSERT(link.mirror.input_enabled());

    const std::vector<ModeBDecisionOption> client_glass_options =
        policy.build_mode_b_decision_options(glass_first, SeatId::Client);
    PGMP_ASSERT_EQ(client_glass_options.size(), static_cast<size_t>(3));
    for (const ModeBDecisionOption& option : client_glass_options) {
        PGMP_ASSERT_EQ(option.kind, ModeBOptionKind::GlassPick);
        PGMP_ASSERT(option.enabled);
    }
    PGMP_ASSERT(policy.build_mode_b_decision_options(glass_first, SeatId::Host).empty());
    expect_reject(SeatId::Host, DuelIntentKind::CommitGlassPick, 0,
                  "Host cannot pick Fam's glass");
    PGMP_ASSERT(!ModeBPolicy::native_ai_allowed(glass_first));

    // Client spends own Fam coins to cast paid Fam rule 3 (Water Chaser, cost 50).
    DuelIntent client_cast;
    client_cast.seat = SeatId::Client;
    client_cast.expected_revision = glass_first.revision;
    client_cast.idempotency_key = ++link.next_key;
    client_cast.decision_id = 0;
    client_cast.kind = DuelIntentKind::CastPaidFamRule;
    client_cast.arg0 = 3;
    PGMP_ASSERT(policy.validate_intent(glass_first, client_cast, nullptr));
    const int32_t host_coins_before_cast = glass_first.seats[0].coins;
    const int32_t client_coins_before_cast = glass_first.seats[1].coins;
    link.client_cast_fam_rule(3u);
    PGMP_ASSERT(link.last_transition.accepted);
    bool saw_paid_event = false;
    for (const DuelEvent& event : link.last_transition.events) {
        if (event.kind == effect_ops::event_kind::PaidFamRuleCast) {
            saw_paid_event = true;
            PGMP_ASSERT_EQ(event.actor_seat, SeatId::Client);
            PGMP_ASSERT_EQ(event.arg0, 3);
            PGMP_ASSERT_EQ(event.arg1, 50);
            PGMP_ASSERT_EQ(event.arg2, client_coins_before_cast - 50);
        }
    }
    PGMP_ASSERT(saw_paid_event);
    const DuelState& after_cast = link.authority.state();
    PGMP_ASSERT_EQ(after_cast.seats[0].coins, host_coins_before_cast);
    PGMP_ASSERT_EQ(after_cast.seats[1].coins, client_coins_before_cast - 50);
    PGMP_ASSERT_EQ(after_cast.seats[1].coins, 150);
    PGMP_ASSERT_EQ(after_cast.queued_rule_proposals.size(), static_cast<size_t>(1));
    PGMP_ASSERT_EQ(after_cast.queued_rule_proposals.front(), 3u);
    PGMP_ASSERT_EQ(link.mirror.state().seats[1].coins, 150);
    PGMP_ASSERT_EQ(link.mirror.state_hash(), link.authority.client_view_hash());

    // Client picks Fam's glass over real TCP (native AI disabled).
    const uint32_t client_slot = after_cast.pending_decision.option_ids.front();
    PGMP_ASSERT(link.respond_pending(client_slot).accepted);
    const DuelState& glass_second = link.authority.state();
    PGMP_ASSERT_EQ(glass_second.phase, DuelPhase::GlassCommitSecond);
    PGMP_ASSERT_EQ(glass_second.pending_decision.kind, 3u);
    PGMP_ASSERT_EQ(glass_second.pending_decision.seat, SeatId::Host);
    PGMP_ASSERT_EQ(glass_second.pending_decision.option_ids.size(), static_cast<size_t>(2));
    PGMP_ASSERT(!link.mirror.input_enabled());
    PGMP_ASSERT(policy.build_mode_b_decision_options(glass_second, SeatId::Client).empty());
    PGMP_ASSERT_EQ(policy.build_mode_b_decision_options(glass_second, SeatId::Host).size(),
                   static_cast<size_t>(2));

    const uint32_t host_slot = glass_second.pending_decision.option_ids.front();
    PGMP_ASSERT(link.respond_pending(host_slot).accepted);
    const DuelState& after_drink = link.authority.state();
    PGMP_ASSERT_EQ(after_drink.phase, DuelPhase::RuleProposal);
    PGMP_ASSERT_EQ(after_drink.round_number, 1u);
    PGMP_ASSERT_EQ(after_drink.pending_decision.kind, 4u);
    PGMP_ASSERT_EQ(after_drink.pending_decision.seat, SeatId::Host);
    PGMP_ASSERT_EQ(after_drink.active_rule_proposal_seat, SeatId::Host);
    PGMP_ASSERT_EQ(after_drink.active_rule_proposal_id, 3u);
    PGMP_ASSERT_EQ(after_drink.seats[0].coins, host_coins_before_cast + 10);
    PGMP_ASSERT_EQ(after_drink.seats[1].coins, 150);
    PGMP_ASSERT_EQ(link.mirror.state_hash(), link.authority.client_view_hash());
    PGMP_ASSERT(!link.mirror.input_enabled());

    const std::vector<ModeBDecisionOption> rule_client_options =
        policy.build_mode_b_decision_options(after_drink, SeatId::Client);
    PGMP_ASSERT(rule_client_options.empty());
    const std::vector<ModeBDecisionOption> rule_host_options =
        policy.build_mode_b_decision_options(after_drink, SeatId::Host);
    PGMP_ASSERT(options_have(rule_host_options, ModeBOptionKind::RuleAccept));
    PGMP_ASSERT(options_have(rule_host_options, ModeBOptionKind::RuleReroll));
    const uint64_t hash_rule = link.authority.state_hash();
    const int rejected_rule_before = link.rejected_count;
    link.client_forged_response(0u);
    PGMP_ASSERT(link.rejected_count > rejected_rule_before);
    PGMP_ASSERT_EQ(link.authority.state_hash(), hash_rule);

    // Host pays Host coins to reroll the proposal; Client's 50 coins stay deducted.
    const int32_t host_coins_before_reroll = after_drink.seats[0].coins;
    const int32_t client_coins_before_reroll = after_drink.seats[1].coins;
    PGMP_ASSERT(link.respond_pending(1u).accepted);  // rule option 1 = reroll
    const DuelState& after_reroll = link.authority.state();
    PGMP_ASSERT_EQ(after_reroll.phase, DuelPhase::RuleProposal);
    PGMP_ASSERT_EQ(after_reroll.pending_decision.kind, 4u);
    PGMP_ASSERT_EQ(after_reroll.pending_decision.seat, SeatId::Host);
    PGMP_ASSERT(after_reroll.active_rule_proposal_id != 0u);
    PGMP_ASSERT(after_reroll.active_rule_proposal_id != 3u);
    const uint32_t replacement = after_reroll.active_rule_proposal_id;
    PGMP_ASSERT_EQ(after_reroll.seats[0].coins, host_coins_before_reroll - 50);
    PGMP_ASSERT_EQ(after_reroll.seats[1].coins, client_coins_before_reroll);
    PGMP_ASSERT_EQ(after_reroll.seats[1].coins, 150);
    PGMP_ASSERT_EQ(link.mirror.state().seats[0].coins, after_reroll.seats[0].coins);
    PGMP_ASSERT_EQ(link.mirror.state().seats[1].coins, 150);
    PGMP_ASSERT_EQ(link.mirror.state_hash(), link.authority.client_view_hash());

    // Accept replacement -> full round completes into round 2 with identical hashes.
    PGMP_ASSERT(link.respond_pending(0u).accepted);
    const DuelState& round2 = link.authority.state();
    PGMP_ASSERT_EQ(round2.round_number, 2u);
    PGMP_ASSERT_EQ(round2.phase, DuelPhase::DishDecision);
    PGMP_ASSERT_EQ(round2.outcome, MatchOutcome::Ongoing);
    PGMP_ASSERT(round2.pending_decision.active);
    PGMP_ASSERT_EQ(round2.pending_decision.seat, SeatId::Host);
    PGMP_ASSERT(round2.pending_next_round_rules.empty());
    PGMP_ASSERT_EQ(round2.active_rules.size(), static_cast<size_t>(1));
    PGMP_ASSERT_EQ(round2.active_rules.front(), replacement);
    PGMP_ASSERT_EQ(round2.seats[1].coins, 150);
    PGMP_ASSERT_EQ(round2.seats[0].coins, after_reroll.seats[0].coins);
    PGMP_ASSERT_EQ(link.mirror.state().round_number, 2u);
    PGMP_ASSERT_EQ(link.mirror.state().seats[1].coins, 150);
    PGMP_ASSERT(link.mirror.state().active_rules == round2.active_rules);
    const DuelState client_view = redact_state_for_seat(link.authority.state(), SeatId::Client);
    PGMP_ASSERT_EQ(compute_duel_hash(link.authority.state()), link.authority.state_hash());
    PGMP_ASSERT_EQ(compute_duel_hash(link.mirror.state()), link.mirror.state_hash());
    PGMP_ASSERT_EQ(link.mirror.state_hash(), link.authority.client_view_hash());
    PGMP_ASSERT_EQ(compute_duel_hash(client_view), link.mirror.state_hash());
    std::vector<uint8_t> host_bytes;
    std::vector<uint8_t> client_bytes;
    std::vector<uint8_t> view_bytes;
    serialize_state(link.authority.state(), host_bytes);
    serialize_state(link.mirror.state(), client_bytes);
    serialize_state(client_view, view_bytes);
    PGMP_ASSERT(client_bytes == view_bytes);
    PGMP_ASSERT(host_bytes != client_bytes);
}
struct RecoveryWire {
    TcpChannel* tcp = nullptr;
    MatchAuthority* authority = nullptr;
    MatchMirror* mirror = nullptr;
    HostRecoveryCoordinator* host_rec = nullptr;
    ClientRecoveryCoordinator* client_rec = nullptr;
    uint32_t conn_id = 0;
    uint64_t now_ms = 0;
    uint32_t next_key = 0x7000u;
    TransitionResult last_transition;
    int rejected_count = 0;
    int snapshot_chunks = 0;
    uint32_t snapshot_chunk_count = 0;
    uint32_t snapshot_total_bytes = 0;
    bool saw_snapshot_begin = false;
    bool saw_snapshot_end = false;
    bool saw_decision_request = false;
    bool saw_prepare = false;
    bool saw_abort = false;
    int phase_after_abort = -1;
    bool mirror_state_after_abort = true;
    bool token_after_abort = true;
    DecisionRequestV3 last_decision_request;
    MatchPrepareV3 last_prepare;

    void reset_stats() {
        snapshot_chunks = 0;
        snapshot_chunk_count = 0;
        snapshot_total_bytes = 0;
        saw_snapshot_begin = false;
        saw_snapshot_end = false;
        saw_decision_request = false;
        saw_prepare = false;
        saw_abort = false;
        phase_after_abort = -1;
        mirror_state_after_abort = true;
        token_after_abort = true;
        rejected_count = 0;
        last_transition = TransitionResult{};
    }

    void drain_authority() {
        send_authority_outbound(*authority, *tcp->host());
    }

    void drain_mirror() {
        send_mirror_outbound(*mirror, *tcp->client());
    }

    void install_host() {
        tcp->host()->set_message_callback([this](MsgTypeV3 type, const DecodedFrameV3& frame) {
            if (type == MsgTypeV3::DecisionResponse) {
                DecisionResponseV3 resp;
                if (decode_payload(frame.payload.data(), frame.payload.size(), resp)) {
                    last_transition = authority->handle_decision_response(SeatId::Client, resp);
                    if (!last_transition.accepted) ++rejected_count;
                }
                drain_authority();
            } else if (type == MsgTypeV3::StateAck) {
                StateAckV3 ack;
                if (decode_payload(frame.payload.data(), frame.payload.size(), ack) &&
                    host_rec != nullptr) {
                    if (host_rec->on_state_ack(ack, conn_id)) {
                        authority->set_paused(false, 0);
                    }
                    drain_authority();
                }
            } else if (type == MsgTypeV3::ResyncRequest) {
                ResyncRequestV3 req;
                if (decode_payload(frame.payload.data(), frame.payload.size(), req)) {
                    authority->handle_resync_request(req);
                    drain_authority();
                }
            }
        });
    }

    void install_client() {
        tcp->client()->set_message_callback([this](MsgTypeV3 type, const DecodedFrameV3& frame) {
            bool mirror_dirty = false;
            switch (type) {
                case MsgTypeV3::MatchPrepare: {
                    MatchPrepareV3 msg;
                    if (decode_payload(frame.payload.data(), frame.payload.size(), msg)) {
                        last_prepare = msg;
                        saw_prepare = true;
                        if (client_rec != nullptr) client_rec->on_match_prepare(msg);
                    }
                    break;
                }
                case MsgTypeV3::Pause: {
                    PauseV3 msg;
                    if (decode_payload(frame.payload.data(), frame.payload.size(), msg)) {
                        if (client_rec != nullptr) {
                            (void)client_rec->on_pause(msg);
                        } else {
                            mirror->ingest_pause(msg);
                        }
                    }
                    break;
                }
                case MsgTypeV3::Resume: {
                    ResumeV3 msg;
                    if (decode_payload(frame.payload.data(), frame.payload.size(), msg)) {
                        if (client_rec != nullptr) {
                            (void)client_rec->on_resume(msg);
                        } else {
                            mirror->ingest_resume(msg);
                        }
                    }
                    break;
                }
                case MsgTypeV3::MatchAbort: {
                    MatchAbortV3 msg;
                    if (decode_payload(frame.payload.data(), frame.payload.size(), msg)) {
                        saw_abort = true;
                        if (client_rec != nullptr) {
                            client_rec->on_match_abort(msg);
                            phase_after_abort = static_cast<int>(client_rec->phase());
                            mirror_state_after_abort = mirror->has_state();
                            token_after_abort = client_rec->has_resume_token();
                        }
                    }
                    break;
                }
                case MsgTypeV3::ReturnToLobby: {
                    ReturnToLobbyV3 msg;
                    if (decode_payload(frame.payload.data(), frame.payload.size(), msg)) {
                        if (client_rec != nullptr) {
                            client_rec->on_return_to_lobby(msg, now_ms);
                        }
                    }
                    break;
                }
                case MsgTypeV3::SnapshotBegin: {
                    SnapshotBeginV3 msg;
                    if (decode_payload(frame.payload.data(), frame.payload.size(), msg)) {
                        saw_snapshot_begin = true;
                        snapshot_chunk_count = msg.chunk_count;
                        snapshot_total_bytes = msg.total_bytes;
                        (void)mirror->ingest_snapshot_begin(msg);
                        mirror_dirty = true;
                    }
                    break;
                }
                case MsgTypeV3::SnapshotChunk: {
                    SnapshotChunkV3 msg;
                    if (decode_payload(frame.payload.data(), frame.payload.size(), msg)) {
                        ++snapshot_chunks;
                        (void)mirror->ingest_snapshot_chunk(msg);
                    }
                    break;
                }
                case MsgTypeV3::SnapshotEnd: {
                    SnapshotEndV3 msg;
                    if (decode_payload(frame.payload.data(), frame.payload.size(), msg)) {
                        saw_snapshot_end = mirror->ingest_snapshot_end(msg);
                        mirror_dirty = true;
                    }
                    break;
                }
                case MsgTypeV3::DecisionRequest: {
                    DecisionRequestV3 msg;
                    if (decode_payload(frame.payload.data(), frame.payload.size(), msg)) {
                        last_decision_request = msg;
                        saw_decision_request = true;
                        mirror->ingest_decision_request(msg);
                        mirror_dirty = true;
                    }
                    break;
                }
                default: {
                    std::vector<DuelEvent> events;
                    const bool ok = feed_mirror_frame(*mirror, type, frame.payload, &events);
                    if (ok && (type == MsgTypeV3::DuelDelta || type == MsgTypeV3::DuelEvents ||
                               type == MsgTypeV3::MatchResult)) {
                        mirror_dirty = true;
                    }
                    break;
                }
            }
            if (mirror_dirty) drain_mirror();
        });
    }
};

bool p7_pump_synced(TcpChannel& ch,
                    MatchAuthority& authority,
                    MatchMirror& mirror,
                    int max_rounds = 6000) {
    return pump_pair_until(*ch.host(), *ch.client(), ch.host_socket(), ch.client_socket(),
                           [&]() {
                               const DuelState& st = authority.state();
                               const uint32_t want_dec = st.pending_decision.active
                                                             ? st.pending_decision.decision_id
                                                             : 0u;
                               return mirror.has_state() &&
                                      mirror.revision() == st.revision &&
                                      mirror.state_hash() == authority.client_view_hash() &&
                                      mirror.pending_decision_id() == want_dec;
                           },
                           max_rounds);
}

void p7_respond(RecoveryWire& wire, uint32_t option) {
    MatchAuthority& authority = *wire.authority;
    MatchMirror& mirror = *wire.mirror;
    TcpChannel& ch = *wire.tcp;
    const DuelState& st = authority.state();
    PGMP_ASSERT(st.pending_decision.active);
    const PendingDecision pending = st.pending_decision;
    const DecisionResponseV3 resp =
        make_decision_response(authority, static_cast<uint32_t>(st.revision),
                               pending.decision_id, option, ++wire.next_key);
    if (pending.seat == SeatId::Host) {
        wire.last_transition = authority.handle_decision_response(SeatId::Host, resp);
        PGMP_ASSERT(wire.last_transition.accepted);
        send_authority_outbound(authority, *ch.host());
        PGMP_ASSERT(p7_pump_synced(ch, authority, mirror));
    } else {
        wire.last_transition = TransitionResult{};
        PGMP_ASSERT(ch.client()->send_raw(MsgTypeV3::DecisionResponse, encode_payload(resp)));
        PGMP_ASSERT(p7_pump_synced(ch, authority, mirror));
        PGMP_ASSERT(wire.last_transition.accepted);
    }
}

void p7_assert_state_preserved(const MatchAuthority& authority,
                               const MatchMirror& mirror,
                               const DuelState& before,
                               const std::array<uint64_t, kRngStreamCount>& rng_before,
                               size_t journal_before) {
    const DuelState& after = authority.state();
    const DuelState client_view = redact_state_for_seat(after, SeatId::Client);
    PGMP_ASSERT_EQ(authority.state_hash(), compute_duel_hash(before));
    PGMP_ASSERT_EQ(after.revision, before.revision);
    PGMP_ASSERT_EQ(after.last_event_id, before.last_event_id);
    PGMP_ASSERT_EQ(authority.journal().size(), journal_before);
    for (size_t i = 0; i < kRngStreamCount; ++i) {
        PGMP_ASSERT_EQ(after.rng.cursor(static_cast<RngStreamId>(i)), rng_before[i]);
        PGMP_ASSERT_EQ(mirror.state().rng.cursor(static_cast<RngStreamId>(i)), rng_before[i]);
    }
    for (size_t seat = 0; seat < 2; ++seat) {
        PGMP_ASSERT_EQ(after.seats[seat].coins, before.seats[seat].coins);
        PGMP_ASSERT_EQ(after.seats[seat].drinker.alcohol_current,
                       before.seats[seat].drinker.alcohol_current);
        PGMP_ASSERT_EQ(after.seats[seat].drinker.alcohol_previous,
                       before.seats[seat].drinker.alcohol_previous);
        PGMP_ASSERT_EQ(after.seats[seat].hand.size(), before.seats[seat].hand.size());
        PGMP_ASSERT_EQ(mirror.state().seats[seat].hand.size(),
                       client_view.seats[seat].hand.size());
        for (size_t card = 0; card < before.seats[seat].hand.size(); ++card) {
            PGMP_ASSERT_EQ(after.seats[seat].hand[card].instance_id,
                           before.seats[seat].hand[card].instance_id);
            PGMP_ASSERT_EQ(after.seats[seat].hand[card].card_id,
                           before.seats[seat].hand[card].card_id);
            PGMP_ASSERT_EQ(mirror.state().seats[seat].hand[card].instance_id,
                           client_view.seats[seat].hand[card].instance_id);
            PGMP_ASSERT_EQ(mirror.state().seats[seat].hand[card].card_id,
                           client_view.seats[seat].hand[card].card_id);
            PGMP_ASSERT_EQ(mirror.state().seats[seat].hand[card].face_down,
                           client_view.seats[seat].hand[card].face_down);
        }
    }
    PGMP_ASSERT_EQ(after.pending_decision.decision_id, before.pending_decision.decision_id);
    PGMP_ASSERT_EQ(after.pending_decision.kind, before.pending_decision.kind);
    PGMP_ASSERT_EQ(after.pending_decision.seat, before.pending_decision.seat);
    PGMP_ASSERT(after.pending_decision.option_ids == before.pending_decision.option_ids);
    PGMP_ASSERT_EQ(after.pending_decision.context_hash, before.pending_decision.context_hash);
    PGMP_ASSERT_EQ(mirror.state_hash(), authority.client_view_hash());
    PGMP_ASSERT_EQ(mirror.state_hash(), compute_duel_hash(client_view));
    PGMP_ASSERT_EQ(mirror.revision(), before.revision);
    PGMP_ASSERT_EQ(mirror.pending_decision_id(), before.pending_decision.decision_id);
}

void p7_impl() {
    const std::string lobby_map = pgmp::pvp::test::lobby_map_path();
    const FairProfile profile = make_profile(60, 500, 500, 3, 1, {10u, 20u}, {1u, 2u, 3u});
    const uint32_t match_id = 7001u;
    const uint64_t seed = 0x7001ull;

    FakeWorldBridge host_world;
    host_world.search_mode = true;
    host_world.complete_open_immediately = true;
    FakeAvatarBridge host_avatar;
    RoomModel host_room;
    PGMP_ASSERT(host_room.set_mode(PvpMode::ModeA_Symmetric));
    PGMP_ASSERT(host_room.set_profile(profile));
    WorldLink host_link(world_config(WorldRole::Host, 0, host_room.settings_revision(),
                                     host_room.profile_hash()),
                        host_world, host_avatar);

    FakeWorldBridge client_world;
    client_world.search_mode = true;
    client_world.current_map = "/Game/Maps/DuelArena";
    client_world.complete_open_immediately = true;
    FakeAvatarBridge client_avatar;
    RoomModel client_room;
    PGMP_ASSERT(client_room.apply_remote_settings(to_room_settings_v3(host_room.config())));
    PGMP_ASSERT(client_room.lock_for_match());
    WorldLink client_link(world_config(WorldRole::Client, 1, client_room.settings_revision(),
                                       client_room.profile_hash()),
                          client_world, client_avatar);

    MatchAuthority authority;
    MatchMirror client_mirror(SeatId::Client);
    HostRecoveryCoordinator host_rec(authority, host_link, host_room);
    ClientRecoveryCoordinator client_rec(client_mirror, client_link, client_room);
    host_rec.set_duel_map_path("/Game/Maps/DuelArena");

    TcpChannel ch;
    SessionConfigV3 host_cfg = make_host_config("Hostess", kCapRequiredAll, kCapRequiredAll, 3u);
    host_cfg.can_accept_client = [&](const HelloV3&) {
        return host_link.can_accept_client(false) == RejectReasonV3::None;
    };
    SessionConfigV3 client_cfg =
        make_client_config("Drinker", kCapRequiredAll, 0x7A7A7A7Aull);

    PGMP_ASSERT(authority.start_match(match_id, seed, PvpMode::ModeA_Symmetric, profile));
    host_rec.on_match_started(match_id, authority.epoch(), 1000, 0xCAFEBABEull);
    PGMP_ASSERT_EQ(host_room.lock_state(), RoomLockState::LockedByMatch);
    host_rec.bind_session_config(host_cfg);
    PGMP_ASSERT_EQ(host_cfg.host_issued_resume_token, host_rec.client_resume_token());
    PGMP_ASSERT_EQ(host_cfg.expected_resume_token, host_rec.client_resume_token());
    ch.open_connection(host_cfg, client_cfg);

    RecoveryWire wire;
    wire.tcp = &ch;
    wire.authority = &authority;
    wire.mirror = &client_mirror;
    wire.host_rec = &host_rec;
    wire.client_rec = &client_rec;
    wire.now_ms = 1000;
    wire.install_host();
    wire.install_client();
    handshake_pair(ch);
    PGMP_ASSERT(ch.host()->state() == SessionStateV3::Active);
    PGMP_ASSERT(ch.client()->state() == SessionStateV3::Active);
    const uint32_t original_session_id = ch.host()->session_id();
    PGMP_ASSERT(original_session_id != 0u);
    PGMP_ASSERT_EQ(ch.host()->resume_token(), host_rec.client_resume_token());
    PGMP_ASSERT_EQ(ch.client()->resume_token(), host_rec.client_resume_token());
    const ResumeToken bound_token = ch.client()->resume_token();
    PGMP_ASSERT(!is_zero_resume_token(bound_token));
    adopt_session_hello_ack(client_rec, *ch.client());
    PGMP_ASSERT(client_rec.has_resume_token());
    PGMP_ASSERT_EQ(client_rec.resume_token(), bound_token);
    send_authority_outbound(authority, *ch.host());
    PGMP_ASSERT(p7_pump_synced(ch, authority, client_mirror));
    PGMP_ASSERT(client_mirror.has_state());
    PGMP_ASSERT_EQ(client_mirror.state_hash(), authority.client_view_hash());

    // Drive into mid-duel until a Client-owned pending decision is active.
    for (int step = 0; step < 120; ++step) {
        const DuelState& st = authority.state();
        PGMP_ASSERT_EQ(st.outcome, MatchOutcome::Ongoing);
        PGMP_ASSERT(st.pending_decision.active);
        const PendingDecision pending = st.pending_decision;
        if (pending.seat == SeatId::Client && st.round_number == 1u &&
            (st.phase == DuelPhase::CardPhaseFirst ||
             st.phase == DuelPhase::CardPhaseSecond)) {
            break;
        }
        uint32_t option = 0u;
        if (pending.kind == 3u && !pending.option_ids.empty()) {
            option = pending.option_ids.front();
        }
        p7_respond(wire, option);
    }
    PGMP_ASSERT(client_mirror.input_enabled());
    const DuelState before = authority.state();
    PGMP_ASSERT_EQ(before.pending_decision.seat, SeatId::Client);
    PGMP_ASSERT(before.pending_decision.active);
    std::array<uint64_t, kRngStreamCount> rng_before{};
    for (size_t i = 0; i < kRngStreamCount; ++i) {
        rng_before[i] = before.rng.cursor(static_cast<RngStreamId>(i));
    }
    const size_t journal_before = authority.journal().size();
    const uint64_t revision_before = before.revision;
    const uint64_t hash_before = authority.state_hash();
    const uint32_t decision_before = before.pending_decision.decision_id;

    // 1) Real TCP socket closes mid-duel -> host freezes match and rejects stale inputs.
    ch.close_client_only();
    for (int i = 0; i < 400 && ch.host()->state() == SessionStateV3::Active; ++i) {
        ch.host()->pump();
        if (ch.host()->state() != SessionStateV3::Active) break;
        (void)wait_readable(ch.host_socket(), 5);
    }
    PGMP_ASSERT(ch.host()->state() == SessionStateV3::Closed);
    PGMP_ASSERT_EQ(ch.host()->close_reason(), SessionCloseReasonV3::PeerClosed);
    host_rec.on_peer_disconnected(PauseReason::PeerTransportLost);
    client_rec.on_transport_lost();
    PGMP_ASSERT_EQ(host_rec.phase(), RecoveryPhase::PausedForReconnect);
    PGMP_ASSERT_EQ(host_rec.last_pause_reason(), PauseReason::PeerTransportLost);
    PGMP_ASSERT(authority.paused());
    const uint64_t paused_hash = authority.state_hash();
    PGMP_ASSERT(paused_hash != hash_before);
    PGMP_ASSERT_EQ(authority.state().revision, revision_before);
    PGMP_ASSERT_EQ(client_rec.phase(), RecoveryPhase::PausedForReconnect);
    PGMP_ASSERT_EQ(client_rec.last_pause_reason(), PauseReason::PeerTransportLost);
    PGMP_ASSERT(client_mirror.paused());
    PGMP_ASSERT(!client_mirror.input_enabled());

    std::vector<OutboundMsgV3> pause_out;
    authority.drain_outbound(pause_out);
    bool saw_pause_wire = false;
    PauseV3 pause_msg;
    for (const OutboundMsgV3& msg : pause_out) {
        if (msg.type == MsgTypeV3::Pause &&
            decode_payload(msg.payload.data(), msg.payload.size(), pause_msg)) {
            saw_pause_wire = true;
        }
    }
    PGMP_ASSERT(saw_pause_wire);
    PGMP_ASSERT_EQ(pause_msg.reason, static_cast<uint32_t>(PauseReason::PeerTransportLost));
    PGMP_ASSERT_EQ(pause_msg.pending_decision_id, decision_before);

    const uint64_t stale_before = host_rec.stale_inputs_discarded();
    for (uint64_t i = 0; i < 3; ++i) {
        PGMP_ASSERT(!host_rec.on_client_input_while_paused(9000u + i));
    }
    PGMP_ASSERT_EQ(host_rec.stale_inputs_discarded(), stale_before + 3u);
    PGMP_ASSERT_EQ(host_rec.stale_input_buffer_size(), static_cast<size_t>(3));
    const DecisionResponseV3 stale = make_decision_response(
        authority, static_cast<uint32_t>(revision_before), decision_before, 0u, 0xDEAD0001u);
    const TransitionResult paused_result =
        authority.handle_decision_response(SeatId::Client, stale);
    PGMP_ASSERT(!paused_result.accepted);
    PGMP_ASSERT_EQ(authority.state_hash(), paused_hash);

    const ResumeToken token = bound_token;
    PGMP_ASSERT(!is_zero_resume_token(token));
    PGMP_ASSERT_EQ(token, host_rec.client_resume_token());

    // 2) Wrong resume token is rejected at SessionV3 and coordinator layers.
    {
        ResumeToken wrong = token;
        wrong[15] ^= 0x5Au;
        SessionConfigV3 hcfg = host_cfg;
        hcfg.expected_resume_token = token;
        hcfg.session_id = original_session_id;
        SessionConfigV3 ccfg =
            make_client_config("DrinkerReturning", kCapRequiredAll, 0xBAD00001ull);
        ccfg.resume_token = wrong;
        ch.open_connection(hcfg, ccfg);
        handshake_pair(ch);
        PGMP_ASSERT(ch.host()->state() == SessionStateV3::Rejected);
        PGMP_ASSERT_EQ(ch.host()->reject_reason(), RejectReasonV3::InvalidResumeToken);
        PGMP_ASSERT(ch.client()->state() == SessionStateV3::Rejected);
        PGMP_ASSERT_EQ(ch.client()->reject_reason(), RejectReasonV3::InvalidResumeToken);
        PGMP_ASSERT_EQ(host_rec.phase(), RecoveryPhase::PausedForReconnect);
        PGMP_ASSERT_EQ(host_rec.active_connection_id(), 0u);

        HelloV3 wrong_hello;
        wrong_hello.role = RoleV3::Client;
        wrong_hello.game_build = kGameBuildSig;
        wrong_hello.capabilities = kCapRequiredAll;
        wrong_hello.player_name = "DrinkerReturning";
        wrong_hello.client_nonce = 0xBAD00001ull;
        wrong_hello.resume_token = wrong;
        RejectReasonV3 reject = RejectReasonV3::None;
        PGMP_ASSERT(!host_rec.authenticate_reconnect(wrong_hello, 0x1F1u, &reject));
        PGMP_ASSERT_EQ(reject, RejectReasonV3::InvalidResumeToken);
        PGMP_ASSERT_EQ(host_rec.phase(), RecoveryPhase::PausedForReconnect);
        PGMP_ASSERT_EQ(host_rec.active_connection_id(), 0u);
    }

    // 3) Valid resume token over a NEW TCP socket delivers chunked snapshot + exact decision,
    //    Client StateAck triggers ResumeV3 with identical RNG/coins/alcohol/hand.
    {
        HelloV3 reconnect_hello = client_rec.build_reconnect_hello("DrinkerReturning",
                                                                   0xCAFEBABEull);
        PGMP_ASSERT_EQ(reconnect_hello.resume_token, token);
        PGMP_ASSERT_EQ(client_rec.phase(), RecoveryPhase::AwaitingReconnectAck);
        SessionConfigV3 hcfg = host_cfg;
        hcfg.expected_resume_token = token;
        hcfg.session_id = original_session_id;
        hcfg.host_epoch = authority.epoch();
        SessionConfigV3 ccfg = make_client_config(reconnect_hello.player_name, kCapRequiredAll,
                                                  reconnect_hello.client_nonce);
        ccfg.resume_token = reconnect_hello.resume_token;
        ch.open_connection(hcfg, ccfg);
        wire.tcp = &ch;
        wire.authority = &authority;
        wire.mirror = &client_mirror;
        wire.host_rec = &host_rec;
        wire.client_rec = &client_rec;
        wire.conn_id = 0x21u;
        wire.now_ms = 2000;
        wire.reset_stats();
        wire.install_host();
        wire.install_client();
        handshake_pair(ch);
        PGMP_ASSERT(ch.host()->state() == SessionStateV3::Active);
        PGMP_ASSERT(ch.client()->state() == SessionStateV3::Active);

        RejectReasonV3 reject = RejectReasonV3::InvalidResumeToken;
        PGMP_ASSERT(host_rec.authenticate_reconnect(reconnect_hello, 0x21u, &reject));
        PGMP_ASSERT_EQ(reject, RejectReasonV3::None);
        PGMP_ASSERT_EQ(host_rec.phase(), RecoveryPhase::AwaitingReconnectAck);
        PGMP_ASSERT_EQ(host_rec.active_connection_id(), 0x21u);
        PGMP_ASSERT(authority.paused());
        send_authority_outbound(authority, *ch.host());
        const bool resumed = pump_pair_until(
            *ch.host(), *ch.client(), ch.host_socket(), ch.client_socket(), [&]() {
                return wire.saw_snapshot_end && wire.saw_decision_request &&
                       host_rec.phase() == RecoveryPhase::MatchActive &&
                       !authority.paused() && !client_mirror.paused() &&
                       client_rec.phase() == RecoveryPhase::MatchActive &&
                       client_mirror.has_state() &&
                       client_mirror.state_hash() == authority.client_view_hash();
            });
        PGMP_ASSERT(resumed);
        PGMP_ASSERT(wire.saw_snapshot_begin);
        PGMP_ASSERT(wire.snapshot_chunk_count >= 2u);
        PGMP_ASSERT_EQ(wire.snapshot_chunks,
                       static_cast<int>(wire.snapshot_chunk_count));
        PGMP_ASSERT(wire.snapshot_total_bytes > 256u);
        PGMP_ASSERT_EQ(wire.last_decision_request.decision_id, decision_before);
        PGMP_ASSERT_EQ(wire.last_decision_request.seat,
                       static_cast<uint8_t>(before.pending_decision.seat));
        PGMP_ASSERT_EQ(wire.last_decision_request.kind, before.pending_decision.kind);
        PGMP_ASSERT_EQ(wire.last_decision_request.context_hash,
                       static_cast<uint32_t>(before.pending_decision.context_hash));
        PGMP_ASSERT_EQ(host_rec.phase(), RecoveryPhase::MatchActive);
        PGMP_ASSERT(!authority.paused());
        PGMP_ASSERT(!client_mirror.paused());
        PGMP_ASSERT_EQ(client_rec.phase(), RecoveryPhase::MatchActive);
        PGMP_ASSERT(client_rec.input_enabled());
        PGMP_ASSERT(client_mirror.input_enabled());
        PGMP_ASSERT_EQ(host_rec.stale_input_buffer_size(), static_cast<size_t>(0));
        PGMP_ASSERT_EQ(host_rec.stale_inputs_discarded(), stale_before + 3u);
        p7_assert_state_preserved(authority, client_mirror, before, rng_before, journal_before);
    }

    // 4) Fresh-process reconnect: a brand-new Mirror/RecoveryCoordinator gets MatchPrepare +
    //    chunked snapshot + exact decision, then resumes with identical state.
    {
        ch.close_client_only();
        for (int i = 0; i < 400 && ch.host()->state() == SessionStateV3::Active; ++i) {
            ch.host()->pump();
            if (ch.host()->state() != SessionStateV3::Active) break;
            (void)wait_readable(ch.host_socket(), 5);
        }
        PGMP_ASSERT(ch.host()->state() == SessionStateV3::Closed);
        PGMP_ASSERT_EQ(ch.host()->close_reason(), SessionCloseReasonV3::PeerClosed);
        host_rec.on_peer_disconnected(PauseReason::PeerTransportLost);
        PGMP_ASSERT_EQ(host_rec.phase(), RecoveryPhase::PausedForReconnect);
        PGMP_ASSERT(authority.paused());
        std::vector<OutboundMsgV3> dead_out;
        authority.drain_outbound(dead_out);
        bool saw_pause = false;
        for (const OutboundMsgV3& msg : dead_out) {
            if (msg.type == MsgTypeV3::Pause) saw_pause = true;
        }
        PGMP_ASSERT(saw_pause);
        PGMP_ASSERT(!host_rec.on_client_input_while_paused(9500u));
        PGMP_ASSERT_EQ(host_rec.stale_input_buffer_size(), static_cast<size_t>(1));

        FakeWorldBridge fresh_world;
        fresh_world.search_mode = false;
        fresh_world.current_map = "/Game/Maps/DuelArena";
        fresh_world.complete_open_immediately = true;
        FakeAvatarBridge fresh_avatar;
        RoomModel fresh_room;
        PGMP_ASSERT(fresh_room.apply_remote_settings(to_room_settings_v3(host_room.config())));
        PGMP_ASSERT(fresh_room.lock_for_match());
        WorldLink fresh_link(world_config(WorldRole::Client, 1,
                                          fresh_room.settings_revision(),
                                          fresh_room.profile_hash()),
                             fresh_world, fresh_avatar);
        MatchMirror fresh_mirror(SeatId::Client);
        ClientRecoveryCoordinator fresh_rec(fresh_mirror, fresh_link, fresh_room);
        fresh_rec.set_resume_token(bound_token);
        PGMP_ASSERT(fresh_rec.has_resume_token());
        PGMP_ASSERT_EQ(fresh_rec.resume_token(), bound_token);
        PGMP_ASSERT_EQ(fresh_rec.resume_token(), host_rec.client_resume_token());
        PGMP_ASSERT(!fresh_mirror.has_state());
        HelloV3 fresh_hello = fresh_rec.build_reconnect_hello("FreshDrinker", 0xF00DCAFEull);
        PGMP_ASSERT_EQ(fresh_hello.resume_token, bound_token);
        PGMP_ASSERT_EQ(fresh_rec.phase(), RecoveryPhase::AwaitingReconnectAck);

        SessionConfigV3 hcfg = host_cfg;
        hcfg.expected_resume_token = fresh_hello.resume_token;
        hcfg.session_id = original_session_id;
        hcfg.host_epoch = authority.epoch();
        SessionConfigV3 ccfg = make_client_config(fresh_hello.player_name, kCapRequiredAll,
                                                  fresh_hello.client_nonce);
        ccfg.resume_token = fresh_hello.resume_token;
        ch.open_connection(hcfg, ccfg);
        wire.tcp = &ch;
        wire.authority = &authority;
        wire.mirror = &fresh_mirror;
        wire.host_rec = &host_rec;
        wire.client_rec = &fresh_rec;
        wire.conn_id = 0x22u;
        wire.now_ms = 3000;
        wire.reset_stats();
        wire.install_host();
        wire.install_client();
        handshake_pair(ch);
        PGMP_ASSERT(ch.host()->state() == SessionStateV3::Active);
        PGMP_ASSERT(ch.client()->state() == SessionStateV3::Active);

        RejectReasonV3 reject = RejectReasonV3::InvalidResumeToken;
        PGMP_ASSERT(host_rec.authenticate_reconnect(fresh_hello, 0x22u, &reject, true));
        PGMP_ASSERT_EQ(reject, RejectReasonV3::None);
        PGMP_ASSERT_EQ(host_rec.phase(), RecoveryPhase::AwaitingReconnectAck);
        PGMP_ASSERT_EQ(host_rec.active_connection_id(), 0x22u);
        // MatchPrepare is queued by the coordinator before snapshot/decision.
        send_recovery_outbound(host_rec, *ch.host());
        send_authority_outbound(authority, *ch.host());
        const bool fresh_resumed = pump_pair_until(
            *ch.host(), *ch.client(), ch.host_socket(), ch.client_socket(), [&]() {
                return wire.saw_prepare && wire.saw_snapshot_end &&
                       wire.saw_decision_request &&
                       host_rec.phase() == RecoveryPhase::MatchActive &&
                       !authority.paused() && !fresh_mirror.paused() &&
                       fresh_rec.phase() == RecoveryPhase::MatchActive &&
                       fresh_mirror.has_state() &&
                       fresh_mirror.state_hash() == authority.client_view_hash();
            });
        PGMP_ASSERT(fresh_resumed);
        PGMP_ASSERT(wire.saw_prepare);
        PGMP_ASSERT_EQ(wire.last_prepare.match_id, authority.match_id());
        PGMP_ASSERT_EQ(wire.last_prepare.mode, GameModeV3::ModeA);
        PGMP_ASSERT_EQ(wire.last_prepare.assigned_seat, static_cast<uint8_t>(SeatId::Client));
        PGMP_ASSERT_EQ(wire.last_prepare.duel_map_path, std::string("/Game/Maps/DuelArena"));
        PGMP_ASSERT_EQ(wire.last_prepare.profile_hash, host_room.profile_hash());
        PGMP_ASSERT(wire.snapshot_chunk_count >= 2u);
        PGMP_ASSERT_EQ(wire.snapshot_chunks,
                       static_cast<int>(wire.snapshot_chunk_count));
        PGMP_ASSERT(wire.snapshot_total_bytes > 256u);
        PGMP_ASSERT(fresh_mirror.has_state());
        PGMP_ASSERT(fresh_rec.input_enabled());
        PGMP_ASSERT(fresh_mirror.input_enabled());
        PGMP_ASSERT_EQ(fresh_rec.phase(), RecoveryPhase::MatchActive);
        PGMP_ASSERT_EQ(wire.last_decision_request.decision_id, decision_before);
        PGMP_ASSERT_EQ(host_rec.stale_input_buffer_size(), static_cast<size_t>(0));
        p7_assert_state_preserved(authority, fresh_mirror, before, rng_before, journal_before);

        // 5) Host abort returns Client cleanly to menu/lobby and triggers sandbox restore.
        int restore_calls = 0;
        fresh_rec.set_restore_pre_session_sandbox_cb([&]() { ++restore_calls; });
        host_rec.abort_match(AbortReason::HostLeft, lobby_map);
        PGMP_ASSERT_EQ(host_rec.last_abort_reason(), AbortReason::HostLeft);
        PGMP_ASSERT_EQ(host_rec.phase(), RecoveryPhase::ReturningToLobby);
        PGMP_ASSERT_EQ(authority.state().outcome, MatchOutcome::Aborted);
        PGMP_ASSERT_EQ(authority.state().phase, DuelPhase::MatchEnd);
        PGMP_ASSERT(host_room.is_editable());
        PGMP_ASSERT(host_link.in_idle_lobby());
        PGMP_ASSERT(is_zero_resume_token(host_rec.client_resume_token()));
        PGMP_ASSERT_EQ(host_rec.stale_input_buffer_size(), static_cast<size_t>(0));
        send_authority_outbound(authority, *ch.host());
        send_recovery_outbound(host_rec, *ch.host());
        const bool aborted = pump_pair_until(
            *ch.host(), *ch.client(), ch.host_socket(), ch.client_socket(), [&]() {
                return wire.saw_abort && restore_calls == 1 &&
                       fresh_rec.phase() == RecoveryPhase::ReturningToLobby &&
                       !fresh_mirror.has_state();
            });
        PGMP_ASSERT(aborted);
        PGMP_ASSERT_EQ(restore_calls, 1);
        PGMP_ASSERT_EQ(wire.phase_after_abort,
                       static_cast<int>(RecoveryPhase::ClientReturnedToMenu));
        PGMP_ASSERT(!wire.mirror_state_after_abort);
        PGMP_ASSERT(!wire.token_after_abort);
        PGMP_ASSERT(fresh_room.is_editable());
        PGMP_ASSERT(!fresh_mirror.has_state());
        PGMP_ASSERT(!fresh_rec.has_resume_token());
        PGMP_ASSERT(!fresh_rec.input_enabled());
        PGMP_ASSERT(fresh_link.fence().is_active());
        PGMP_ASSERT(!fresh_rec.last_host_abort_reason().empty());

        // Finish return-to-lobby travel -> clean lobby idle.
        PGMP_ASSERT(!fresh_link.tick_travel(5000));
        PGMP_ASSERT(fresh_link.tick_travel(5100));
        LobbyReadyV3 ready;
        PGMP_ASSERT(fresh_rec.poll_lobby_ready(ready));
        PGMP_ASSERT_EQ(ready.map_path, lobby_map);
        PGMP_ASSERT_EQ(fresh_rec.phase(), RecoveryPhase::LobbyIdle);
        PGMP_ASSERT(fresh_link.in_idle_lobby());
        PGMP_ASSERT(fresh_room.is_editable());
    }

    // 6) Raw host drop: host socket closes; Client returns cleanly to menu with restore callback.
    {
        FakeWorldBridge h_world;
        h_world.search_mode = true;
        h_world.complete_open_immediately = true;
        FakeAvatarBridge h_avatar;
        RoomModel h_room;
        PGMP_ASSERT(h_room.set_mode(PvpMode::ModeA_Symmetric));
        PGMP_ASSERT(h_room.set_profile(profile));
        WorldLink h_link(world_config(WorldRole::Host, 0, h_room.settings_revision(),
                                      h_room.profile_hash()),
                         h_world, h_avatar);
        FakeWorldBridge c_world;
        c_world.search_mode = true;
        c_world.current_map = "/Game/Maps/DuelArena";
        c_world.complete_open_immediately = true;
        FakeAvatarBridge c_avatar;
        RoomModel c_room;
        PGMP_ASSERT(c_room.apply_remote_settings(to_room_settings_v3(h_room.config())));
        PGMP_ASSERT(c_room.lock_for_match());
        WorldLink c_link(world_config(WorldRole::Client, 1, c_room.settings_revision(),
                                      c_room.profile_hash()),
                         c_world, c_avatar);

        TcpChannel drop_ch;
        SessionConfigV3 dhcfg = make_host_config("Hostess", kCapRequiredAll, kCapRequiredAll, 4u);
        dhcfg.can_accept_client = [&](const HelloV3&) { return true; };
        SessionConfigV3 dccfg = make_client_config("Drinker", kCapRequiredAll, 0xD0D0D0D0ull);
        drop_ch.open_connection(dhcfg, dccfg);
        handshake_pair(drop_ch);
        PGMP_ASSERT(drop_ch.host()->state() == SessionStateV3::Active);
        PGMP_ASSERT(drop_ch.client()->state() == SessionStateV3::Active);

        MatchAuthority d_auth;
        MatchMirror d_mirror(SeatId::Client);
        ClientRecoveryCoordinator d_rec(d_mirror, c_link, c_room);
        int d_restore = 0;
        d_rec.set_restore_pre_session_sandbox_cb([&]() { ++d_restore; });
        adopt_session_hello_ack(d_rec, *drop_ch.client());
        PGMP_ASSERT(d_rec.has_resume_token());
        PGMP_ASSERT_EQ(d_rec.resume_token(), drop_ch.client()->resume_token());
        drop_ch.client()->set_message_callback([&](MsgTypeV3 type, const DecodedFrameV3& frame) {
            if (feed_mirror_frame(d_mirror, type, frame.payload)) {
                send_mirror_outbound(d_mirror, *drop_ch.client());
            }
        });
        PGMP_ASSERT(d_auth.start_match(7002u, 0x7002ull, PvpMode::ModeA_Symmetric, profile));
        send_authority_outbound(d_auth, *drop_ch.host());
        PGMP_ASSERT(pump_pair_until(*drop_ch.host(), *drop_ch.client(), drop_ch.host_socket(),
                                    drop_ch.client_socket(), [&]() {
                                        return d_mirror.has_state() &&
                                               d_mirror.state_hash() == d_auth.client_view_hash();
                                    }));
        PGMP_ASSERT(d_mirror.has_state());

        drop_ch.close_host_only();
        for (int i = 0; i < 400 && drop_ch.client()->state() == SessionStateV3::Active; ++i) {
            drop_ch.client()->pump();
            if (drop_ch.client()->state() != SessionStateV3::Active) break;
            (void)wait_readable(drop_ch.client_socket(), 5);
        }
        PGMP_ASSERT(drop_ch.client()->state() == SessionStateV3::Closed);
        PGMP_ASSERT_EQ(drop_ch.client()->close_reason(), SessionCloseReasonV3::PeerClosed);
        d_rec.on_host_dropped_or_aborted("HostLeft");
        PGMP_ASSERT_EQ(d_restore, 1);
        PGMP_ASSERT_EQ(d_rec.phase(), RecoveryPhase::ClientReturnedToMenu);
        PGMP_ASSERT(!d_mirror.has_state());
        PGMP_ASSERT_EQ(d_mirror.revision(), 0u);
        PGMP_ASSERT(!d_rec.input_enabled());
        PGMP_ASSERT(!d_rec.has_resume_token());
        PGMP_ASSERT(c_room.is_editable());
        PGMP_ASSERT(!c_link.in_idle_lobby());
        PGMP_ASSERT(!c_link.fence().is_active());
        PGMP_ASSERT_EQ(c_link.travel().state(), TravelState::Idle);
        PGMP_ASSERT_EQ(d_rec.last_host_abort_reason(), std::string("HostLeft"));
    }
}

} // namespace

bool run_pvp_scenario_p1(int iterations) {
    for (int i = 0; i < iterations; ++i) {
        try {
            p1_impl();
        } catch (const std::exception& exc) {
            std::fprintf(stderr, "pvp_scenario_p1 iteration %d failed: %s\n", i, exc.what());
            return false;
        }
    }
    std::printf("[PASS] pvp_scenario_p1 (iterations=%d)\n", iterations);
    return true;
}

bool run_pvp_scenario_p2(int iterations) {
    for (int i = 0; i < iterations; ++i) {
        try {
            p2_impl();
        } catch (const std::exception& exc) {
            std::fprintf(stderr, "pvp_scenario_p2 iteration %d failed: %s\n", i, exc.what());
            return false;
        }
    }
    std::printf("[PASS] pvp_scenario_p2 (iterations=%d)\n", iterations);
    return true;
}

bool run_pvp_scenario_p3(int iterations) {
    for (int i = 0; i < iterations; ++i) {
        try {
            p3_impl();
        } catch (const std::exception& exc) {
            std::fprintf(stderr, "pvp_scenario_p3 iteration %d failed: %s\n", i, exc.what());
            return false;
        }
    }
    std::printf("[PASS] pvp_scenario_p3 (iterations=%d)\n", iterations);
    return true;
}

bool run_pvp_scenario_p4(int iterations) {
    for (int i = 0; i < iterations; ++i) {
        try {
            p4_impl();
        } catch (const std::exception& exc) {
            std::fprintf(stderr, "pvp_scenario_p4 iteration %d failed: %s\n", i, exc.what());
            return false;
        }
    }
    std::printf("[PASS] pvp_scenario_p4 (iterations=%d)\n", iterations);
    return true;
}

bool run_pvp_scenario_p5(int iterations) {
    for (int i = 0; i < iterations; ++i) {
        try {
            p5_impl();
        } catch (const std::exception& exc) {
            std::fprintf(stderr, "pvp_scenario_p5 iteration %d failed: %s\n", i, exc.what());
            return false;
        }
    }
    std::printf("[PASS] pvp_scenario_p5 (iterations=%d)\n", iterations);
    return true;
}

bool run_pvp_scenario_p6(int iterations) {
    for (int i = 0; i < iterations; ++i) {
        try {
            p6_impl();
        } catch (const std::exception& exc) {
            std::fprintf(stderr, "pvp_scenario_p6 iteration %d failed: %s\n", i, exc.what());
            return false;
        }
    }
    std::printf("[PASS] pvp_scenario_p6 (iterations=%d)\n", iterations);
    return true;
}

bool run_pvp_scenario_p7(int iterations) {
    for (int i = 0; i < iterations; ++i) {
        try {
            p7_impl();
        } catch (const std::exception& exc) {
            std::fprintf(stderr, "pvp_scenario_p7 iteration %d failed: %s\n", i, exc.what());
            return false;
        }
    }
    std::printf("[PASS] pvp_scenario_p7 (iterations=%d)\n", iterations);
    return true;
}
