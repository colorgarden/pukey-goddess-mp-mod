#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>

namespace pgmp {

using NativeSocket = intptr_t;
constexpr NativeSocket kInvalidSocket = static_cast<NativeSocket>(-1);

bool ensure_wsa_initialized();
int socket_last_error();
bool socket_would_block(int error);
void set_nonblocking(NativeSocket sock);
bool configure_tcp_socket(NativeSocket sock);
NativeSocket create_tcp_socket();
bool bind_and_listen_tcp(uint16_t port, NativeSocket& out_socket, std::string* error = nullptr);
NativeSocket accept_tcp(NativeSocket listen_socket,
                        std::string* peer_ip = nullptr,
                        uint16_t* peer_port = nullptr);
NativeSocket connect_tcp(const std::string& host,
                         uint16_t port,
                         int timeout_ms,
                         const std::atomic<bool>& running,
                         std::string* error = nullptr);
int wait_readable(NativeSocket sock, int timeout_ms);
int wait_writable(NativeSocket sock, int timeout_ms);
int send_socket(NativeSocket sock, const void* data, size_t len);
int recv_socket(NativeSocket sock, void* data, size_t len);
void close_native_socket(NativeSocket sock);

class AtomicSocket {
public:
    AtomicSocket() noexcept = default;
    ~AtomicSocket() { close(); }

    AtomicSocket(const AtomicSocket&) = delete;
    AtomicSocket& operator=(const AtomicSocket&) = delete;

    NativeSocket load() const noexcept {
        return static_cast<NativeSocket>(value_.load(std::memory_order_acquire));
    }

    bool valid() const noexcept { return load() != kInvalidSocket; }

    bool install(NativeSocket sock) noexcept {
        if (sock == kInvalidSocket) return false;
        intptr_t expected = static_cast<intptr_t>(kInvalidSocket);
        return value_.compare_exchange_strong(expected,
                                              static_cast<intptr_t>(sock),
                                              std::memory_order_acq_rel,
                                              std::memory_order_acquire);
    }

    NativeSocket release() noexcept {
        return static_cast<NativeSocket>(
            value_.exchange(static_cast<intptr_t>(kInvalidSocket),
                            std::memory_order_acq_rel));
    }

    bool close() noexcept {
        NativeSocket sock = release();
        if (sock == kInvalidSocket) return false;
        close_native_socket(sock);
        return true;
    }

private:
    std::atomic<intptr_t> value_{static_cast<intptr_t>(kInvalidSocket)};
};

} // namespace pgmp
