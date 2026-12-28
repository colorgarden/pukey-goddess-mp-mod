#include "net_tcp.hpp"

#include <chrono>
#include <cstdio>

namespace pgmp {

uint64_t TcpPeer::now_ms() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

TcpPeer::TcpPeer() = default;

TcpPeer::~TcpPeer() {
    stop();
}

void TcpPeer::set_packet_callback(PacketCallback cb) {
    session_.set_packet_callback(std::move(cb));
}

void TcpPeer::set_log_callback(LogCallback cb) {
    session_.set_log_callback(std::move(cb));
}

void TcpPeer::set_on_connected_callback(ConnectedCallback cb) {
    session_.set_connected_callback(std::move(cb));
}

void TcpPeer::log(const std::string& msg) {
    session_.log_message(msg);
}

std::string TcpPeer::peer_name() const {
    return session_.peer_name();
}

std::string TcpPeer::status_summary() const {
    Role rv = role_.load();
    const char* r = "Offline";
    if (rv == Role::Host) r = "Host";
    else if (rv == Role::Client) r = "Client";

    ConnState sv = state_.load();
    const char* s = "Disconnected";
    switch (sv) {
        case ConnState::Disconnected: s = "Disconnected"; break;
        case ConnState::Listening:    s = "Listening";    break;
        case ConnState::Connecting:   s = "Connecting";   break;
        case ConnState::Handshaking:  s = "Handshaking";  break;
        case ConnState::Connected:    s = "Connected";    break;
    }

    std::string host;
    uint16_t port = 0;
    {
        std::lock_guard<std::mutex> lk(cfg_mtx_);
        host = cfg_.host;
        port = cfg_.port;
    }

    char buf[192];
    std::string pn = peer_name();
    if (sv == ConnState::Connected) {
        std::snprintf(buf, sizeof(buf), "[%s] %s <-> %s (RTT %ums)",
                      r, s, pn.empty() ? "Peer" : pn.c_str(), rtt_ms_.load());
    } else {
        const char* display_host = (rv == Role::Host) ? "0.0.0.0" : host.c_str();
        std::snprintf(buf, sizeof(buf), "[%s] %s (%s:%u)",
                      r, s, display_host, static_cast<unsigned>(port));
    }
    return buf;
}

bool TcpPeer::start(const NetConfig& cfg) {
    std::lock_guard<std::mutex> life(lifecycle_mtx_);
    stop_locked();

    if (!ensure_wsa_initialized()) {
        log("[NET] Failed to initialize Winsock");
        return false;
    }

    {
        std::lock_guard<std::mutex> lk(cfg_mtx_);
        cfg_ = cfg;
    }
    role_.store(cfg.role);
    state_.store(ConnState::Disconnected);
    rtt_ms_.store(0);
    session_seed_.store(0);
    crc_errors_.store(0);
    session_.clear_peer_name();
    session_.clear_queue();

    if (cfg.role == Role::Offline) {
        log("[NET] Mode set to Offline (single-player bypass)");
        return true;
    }

    if (cfg.role == Role::Host) {
        NativeSocket listener = kInvalidSocket;
        std::string err;
        if (!bind_and_listen_tcp(cfg.port, listener, &err)) {
            log("[NET] Host listener failed on port " + std::to_string(cfg.port) + ": " + err);
            state_.store(ConnState::Disconnected);
            role_.store(Role::Offline);
            return false;
        }
        if (!listen_sock_.install(listener)) {
            close_native_socket(listener);
            log("[NET] Failed to install Host listener");
            state_.store(ConnState::Disconnected);
            role_.store(Role::Offline);
            return false;
        }
        listener_bind_count_.fetch_add(1);
        state_.store(ConnState::Listening);
        log("[NET] Listening for TCP peer on 0.0.0.0:" + std::to_string(cfg.port));
    }

    running_.store(true);
    worker_ = std::thread(&TcpPeer::worker_loop, this);
    return true;
}

void TcpPeer::stop() {
    std::lock_guard<std::mutex> life(lifecycle_mtx_);
    stop_locked();
}

void TcpPeer::stop_locked() {
    running_.store(false);
    if (worker_.joinable() && worker_.get_id() != std::this_thread::get_id()) {
        worker_.join();
    }
    peer_sock_.close();
    listen_sock_.close();
    state_.store(ConnState::Disconnected);
    role_.store(Role::Offline);
}

bool TcpPeer::send_raw(MsgType type, const void* payload, uint32_t len) {
    if (len > 0 && payload == nullptr) return false;
    ConnState st = state_.load();
    if (st != ConnState::Connected && st != ConnState::Handshaking) {
        return false;
    }
    return session_.enqueue(type, payload, len);
}

bool TcpPeer::is_connected() const {
    return state_.load() == ConnState::Connected;
}

Role TcpPeer::role() const {
    return role_.load();
}

uint32_t TcpPeer::session_seed() const {
    return session_seed_.load();
}

void TcpPeer::worker_loop() {
    Role role = role_.load();
    if (role == Role::Host) {
        run_host_loop();
    } else if (role == Role::Client) {
        std::string host;
        uint16_t port = 0;
        {
            std::lock_guard<std::mutex> lk(cfg_mtx_);
            host = cfg_.host;
            port = cfg_.port;
        }
        log("[NET] Starting TCP Client -> " + host + ":" + std::to_string(port));
        run_client_loop();
    }
}

void TcpPeer::run_host_loop() {
    while (running_.load()) {
        NativeSocket listener = listen_sock_.load();
        if (listener == kInvalidSocket) break;

        int ready = wait_readable(listener, 50);
        if (!running_.load()) break;
        if (ready < 0) {
            if (listen_sock_.load() == listener) {
                log("[NET] Host listener error err=" + std::to_string(socket_last_error()));
            }
            break;
        }
        if (ready == 0) continue;

        std::string ip;
        uint16_t port = 0;
        NativeSocket client = accept_tcp(listener, &ip, &port);
        if (client == kInvalidSocket) {
            if (!running_.load()) break;
            if (!socket_would_block(socket_last_error())) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            continue;
        }

        log("[NET] Peer connected from " + (ip.empty() ? std::string("?") : ip) +
            ":" + std::to_string(port));

        if (!peer_sock_.install(client)) {
            close_native_socket(client);
            continue;
        }

        NativeSocket session_socket = peer_sock_.load();
        if (session_socket != kInvalidSocket) {
            session_.run(session_socket, Role::Host, cfg_, running_, state_,
                         session_seed_, rtt_ms_, crc_errors_);
        }
        peer_sock_.close();

        if (running_.load()) {
            state_.store(ConnState::Listening);
            log("[NET] Peer disconnected; back to Listening");
        }
    }
    listen_sock_.close();
}

void TcpPeer::run_client_loop() {
    while (running_.load()) {
        state_.store(ConnState::Connecting);

        std::string host;
        uint16_t port = 0;
        bool auto_reconnect = false;
        {
            std::lock_guard<std::mutex> lk(cfg_mtx_);
            host = cfg_.host;
            port = cfg_.port;
            auto_reconnect = cfg_.auto_reconnect;
        }

        std::string err;
        NativeSocket client = connect_tcp(host, port, 3000, running_, &err);
        if (client == kInvalidSocket) {
            state_.store(ConnState::Disconnected);
            if (!running_.load()) break;
            if (!auto_reconnect) {
                running_.store(false);
                break;
            }
            if (!err.empty()) log("[NET] Connect failed: " + err);
            for (int i = 0; i < 5 && running_.load(); ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            continue;
        }

        if (!running_.load()) {
            close_native_socket(client);
            break;
        }
        if (!peer_sock_.install(client)) {
            close_native_socket(client);
            if (!running_.load()) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            continue;
        }

        log("[NET] Connected to Host " + host + ":" + std::to_string(port));
        session_.run(client, Role::Client, cfg_, running_, state_,
                     session_seed_, rtt_ms_, crc_errors_);
        peer_sock_.close();
        state_.store(ConnState::Disconnected);

        if (!running_.load()) break;
        if (!auto_reconnect) {
            running_.store(false);
            break;
        }
        log("[NET] Disconnected from Host; retrying...");
        for (int i = 0; i < 2 && running_.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
    peer_sock_.close();
}

} // namespace pgmp
