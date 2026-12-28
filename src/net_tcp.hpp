#pragma once

#include "net_session.hpp"
#include "socket_ops.hpp"
#include "sync_transport.hpp"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace pgmp {

class TcpPeer : public ISyncTransport {
public:
    TcpPeer();
    ~TcpPeer() override;

    TcpPeer(const TcpPeer&) = delete;
    TcpPeer& operator=(const TcpPeer&) = delete;

    bool start(const NetConfig& cfg);
    void stop();

    bool send_raw(MsgType type, const void* payload, uint32_t len) override;
    bool is_connected() const override;
    Role role() const override;
    uint32_t session_seed() const override;

    void set_packet_callback(PacketCallback cb);
    void set_log_callback(LogCallback cb);
    void set_on_connected_callback(ConnectedCallback cb);

    ConnState   state() const { return state_.load(); }
    uint32_t    rtt_ms() const { return rtt_ms_.load(); }
    uint64_t    crc_errors() const { return crc_errors_.load(); }
    uint64_t    listener_bind_count() const { return listener_bind_count_.load(); }
    std::string peer_name() const;
    std::string status_summary() const;

    static uint64_t now_ms();

private:
    void stop_locked();
    void worker_loop();
    void run_host_loop();
    void run_client_loop();
    void log(const std::string& msg);

    NetConfig cfg_{};
    mutable std::mutex cfg_mtx_;
    std::atomic<Role>      role_{Role::Offline};
    std::atomic<ConnState> state_{ConnState::Disconnected};
    std::atomic<bool>      running_{false};
    std::atomic<uint32_t>  rtt_ms_{0};
    std::atomic<uint32_t>  session_seed_{0};
    std::atomic<uint64_t>  crc_errors_{0};
    std::atomic<uint64_t>  listener_bind_count_{0};

    AtomicSocket listen_sock_;
    AtomicSocket peer_sock_;

    std::mutex  lifecycle_mtx_;
    std::thread worker_;

    NetSession session_;
};

} // namespace pgmp
