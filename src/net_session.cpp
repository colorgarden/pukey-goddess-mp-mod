#include "net_session.hpp"

#include "sync_state.hpp"

#include <chrono>
#include <cstring>

namespace pgmp {

namespace {

uint64_t session_now_ms() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

constexpr size_t kMaxQueuedFrames = 512;

} // namespace

struct NetSession::RunContext {
    NativeSocket          socket;
    Role                  role;
    const NetConfig*      cfg;
    std::atomic<bool>*    running;
    std::atomic<ConnState>* state;
    std::atomic<uint32_t>* session_seed;
    std::atomic<uint32_t>* rtt_ms;
    std::atomic<uint64_t>* crc_errors;
};

void NetSession::set_packet_callback(PacketCallback cb) {
    std::lock_guard<std::mutex> lk(cb_mtx_);
    packet_cb_ = std::move(cb);
}

void NetSession::set_log_callback(LogCallback cb) {
    std::lock_guard<std::mutex> lk(cb_mtx_);
    log_cb_ = std::move(cb);
}

void NetSession::set_connected_callback(ConnectedCallback cb) {
    std::lock_guard<std::mutex> lk(cb_mtx_);
    connected_cb_ = std::move(cb);
}

void NetSession::log_message(const std::string& message) const {
    LogCallback cb;
    {
        std::lock_guard<std::mutex> lk(cb_mtx_);
        cb = log_cb_;
    }
    if (cb) cb(message);
}

void NetSession::deliver_packet(const DecodedPacket& pkt) const {
    PacketCallback cb;
    {
        std::lock_guard<std::mutex> lk(cb_mtx_);
        cb = packet_cb_;
    }
    if (cb) cb(pkt);
}

void NetSession::invoke_connected() const {
    ConnectedCallback cb;
    {
        std::lock_guard<std::mutex> lk(cb_mtx_);
        cb = connected_cb_;
    }
    if (cb) cb();
}

bool NetSession::enqueue(MsgType type, const void* payload, uint32_t len) {
    if (len > MAX_PAYLOAD_LEN) return false;
    std::vector<uint8_t> frame;
    const uint32_t seq = seq_.fetch_add(1, std::memory_order_relaxed);
    encode_frame(type, seq, payload, len, frame);
    {
        std::lock_guard<std::mutex> lk(queue_mtx_);
        if (send_queue_.size() >= kMaxQueuedFrames) {
            send_queue_.pop_front();
        }
        send_queue_.push_back(std::move(frame));
    }
    return true;
}

void NetSession::clear_queue() {
    std::lock_guard<std::mutex> lk(queue_mtx_);
    send_queue_.clear();
}

void NetSession::clear_peer_name() {
    set_peer_name(std::string());
}

void NetSession::set_peer_name(const std::string& name) {
    std::lock_guard<std::mutex> lk(info_mtx_);
    peer_name_ = name;
}

std::string NetSession::peer_name() const {
    std::lock_guard<std::mutex> lk(info_mtx_);
    return peer_name_;
}

bool NetSession::flush_send_queue(RunContext& ctx) {
    while (ctx.running->load()) {
        std::vector<uint8_t> frame;
        {
            std::lock_guard<std::mutex> lk(queue_mtx_);
            if (send_queue_.empty()) break;
            frame = std::move(send_queue_.front());
            send_queue_.pop_front();
        }

        size_t sent = 0;
        while (sent < frame.size() && ctx.running->load()) {
            int n = send_socket(ctx.socket, frame.data() + sent, frame.size() - sent);
            if (n > 0) {
                sent += static_cast<size_t>(n);
            } else if (n < 0 && socket_would_block(socket_last_error())) {
                int writable = wait_writable(ctx.socket, 15);
                if (writable < 0) return false;
            } else {
                return false;
            }
        }
    }
    return true;
}

void NetSession::handle_control_packet(const DecodedPacket& pkt, RunContext& ctx) {
    if (pkt.type == MsgType::Hello && pkt.payload.size() >= sizeof(MsgHello)) {
        MsgHello hello{};
        std::memcpy(&hello, pkt.payload.data(), sizeof(hello));
        std::string pname(hello.player_name, strnlen(hello.player_name, sizeof(hello.player_name)));
        set_peer_name(pname);

        if (ctx.role == Role::Host) {
            const bool accepted = validate_hello(hello);
            uint32_t seed = 0;
            if (accepted) {
                seed = static_cast<uint32_t>(session_now_ms() ^ 0xA5A55A5Au);
                ctx.session_seed->store(seed);
            }

            MsgHelloAck ack{};
            ack.accepted = accepted ? 1u : 0u;
            ack.peer_role = static_cast<uint8_t>(Role::Host);
            ack.session_seed = seed;
            copy_fixed_str(ack.peer_name, sizeof(ack.peer_name), ctx.cfg->player_name);
            enqueue(MsgType::HelloAck, &ack, static_cast<uint32_t>(sizeof(ack)));

            if (accepted) {
                ctx.state->store(ConnState::Connected);
                log_message("[NET] Handshake OK with Client '" + pname +
                            "' seed=" + std::to_string(seed));
                invoke_connected();
            } else {
                log_message("[NET] Rejected handshake from '" + pname +
                            "' (protocol/build mismatch)");
            }
        }
        return;
    }

    if (pkt.type == MsgType::HelloAck && pkt.payload.size() >= sizeof(MsgHelloAck)) {
        MsgHelloAck ack{};
        std::memcpy(&ack, pkt.payload.data(), sizeof(ack));
        std::string pname(ack.peer_name, strnlen(ack.peer_name, sizeof(ack.peer_name)));
        set_peer_name(pname);

        if (ctx.role == Role::Client) {
            if (ack.accepted) {
                ctx.session_seed->store(ack.session_seed);
                ctx.state->store(ConnState::Connected);
                log_message("[NET] Handshake OK with Host '" + pname +
                            "' seed=" + std::to_string(ack.session_seed));
                invoke_connected();
            } else {
                log_message("[NET] Host rejected handshake (protocol/build mismatch)");
            }
        }
        return;
    }

    if (pkt.type == MsgType::Ping && pkt.payload.size() >= sizeof(MsgPingPong)) {
        MsgPingPong pp{};
        std::memcpy(&pp, pkt.payload.data(), sizeof(pp));
        enqueue(MsgType::Pong, &pp, static_cast<uint32_t>(sizeof(pp)));
        return;
    }

    if (pkt.type == MsgType::Pong && pkt.payload.size() >= sizeof(MsgPingPong)) {
        MsgPingPong pp{};
        std::memcpy(&pp, pkt.payload.data(), sizeof(pp));
        uint64_t now = session_now_ms();
        if (now >= pp.timestamp_ms) {
            ctx.rtt_ms->store(static_cast<uint32_t>(now - pp.timestamp_ms));
        }
        return;
    }

    deliver_packet(pkt);
}

void NetSession::run(NativeSocket socket,
                     Role local_role,
                     const NetConfig& cfg,
                     std::atomic<bool>& running,
                     std::atomic<ConnState>& state,
                     std::atomic<uint32_t>& session_seed,
                     std::atomic<uint32_t>& rtt_ms,
                     std::atomic<uint64_t>& crc_errors) {
    RunContext ctx{socket, local_role, &cfg, &running, &state,
                   &session_seed, &rtt_ms, &crc_errors};

    clear_queue();
    state.store(ConnState::Handshaking);

    if (local_role == Role::Client) {
        MsgHello hello{};
        hello.protocol_version = PROTOCOL_VERSION;
        hello.role = static_cast<uint8_t>(Role::Client);
        hello.game_build = GAME_BUILD_SIGNATURE;
        copy_fixed_str(hello.player_name, sizeof(hello.player_name), cfg.player_name);
        enqueue(MsgType::Hello, &hello, static_cast<uint32_t>(sizeof(hello)));
    }

    StreamDecoder decoder;
    uint8_t rxbuf[4096];
    uint64_t last_ping = session_now_ms();
    uint64_t last_rx = session_now_ms();

    while (running.load()) {
        if (!flush_send_queue(ctx)) break;

        int ready = wait_readable(socket, 15);
        if (!running.load()) break;
        if (ready < 0) break;
        if (ready > 0) {
            int n = recv_socket(socket, rxbuf, sizeof(rxbuf));
            if (n == 0) break;
            if (n < 0) {
                if (!socket_would_block(socket_last_error())) break;
            } else {
                last_rx = session_now_ms();
                decoder.feed(rxbuf, static_cast<size_t>(n));

                DecodedPacket pkt;
                uint64_t errs = 0;
                bool peer_disconnect = false;
                while (decoder.next(pkt, &errs)) {
                    if (pkt.type == MsgType::Disconnect) {
                        log_message("[NET] Peer sent Disconnect");
                        peer_disconnect = true;
                        break;
                    }
                    handle_control_packet(pkt, ctx);
                    if (!running.load()) break;
                }
                if (errs > 0) crc_errors.fetch_add(errs);
                if (peer_disconnect) return;
            }
        }

        uint64_t now = session_now_ms();
        if (state.load() == ConnState::Connected && now - last_ping >= 3000) {
            last_ping = now;
            MsgPingPong ping{now};
            enqueue(MsgType::Ping, &ping, static_cast<uint32_t>(sizeof(ping)));
        }
        if (now - last_rx >= 15000) {
            log_message("[NET] Keepalive timeout (15s without peer traffic)");
            break;
        }
    }
}

} // namespace pgmp
