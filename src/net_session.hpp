#pragma once

#include "protocol.hpp"
#include "socket_ops.hpp"

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace pgmp {

enum class ConnState : uint8_t {
    Disconnected = 0,
    Listening    = 1,
    Connecting   = 2,
    Handshaking  = 3,
    Connected    = 4,
};

struct NetConfig {
    Role        role = Role::Offline;
    std::string host = "127.0.0.1";
    uint16_t    port = DEFAULT_PORT;
    std::string player_name = "Player";
    bool        auto_reconnect = true;
    int         wait_timeout_ms = 45000;
};

using PacketCallback    = std::function<void(const DecodedPacket&)>;
using LogCallback       = std::function<void(const std::string&)>;
using ConnectedCallback = std::function<void()>;

class NetSession {
public:
    NetSession() = default;

    void set_packet_callback(PacketCallback cb);
    void set_log_callback(LogCallback cb);
    void set_connected_callback(ConnectedCallback cb);

    bool enqueue(MsgType type, const void* payload, uint32_t len);
    void clear_queue();
    void clear_peer_name();
    std::string peer_name() const;
    void log_message(const std::string& message) const;

    void run(NativeSocket socket,
             Role local_role,
             const NetConfig& cfg,
             std::atomic<bool>& running,
             std::atomic<ConnState>& state,
             std::atomic<uint32_t>& session_seed,
             std::atomic<uint32_t>& rtt_ms,
             std::atomic<uint64_t>& crc_errors);

private:
    struct RunContext;

    void handle_control_packet(const DecodedPacket& pkt, RunContext& ctx);
    bool flush_send_queue(RunContext& ctx);
    void deliver_packet(const DecodedPacket& pkt) const;
    void invoke_connected() const;
    void set_peer_name(const std::string& name);

    std::atomic<uint32_t> seq_{1};

    mutable std::mutex queue_mtx_;
    std::deque<std::vector<uint8_t>> send_queue_;

    mutable std::mutex cb_mtx_;
    PacketCallback packet_cb_;
    LogCallback log_cb_;
    ConnectedCallback connected_cb_;

    mutable std::mutex info_mtx_;
    std::string peer_name_;
};

} // namespace pgmp
