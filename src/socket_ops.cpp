#include "socket_ops.hpp"

#include <chrono>
#include <mutex>
#include <string>

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #include <winsock2.h>
  #include <ws2tcpip.h>
  using OsSocket = SOCKET;
  static constexpr OsSocket kOsInvalidSocket = INVALID_SOCKET;
  static OsSocket to_os(pgmp::NativeSocket s) { return static_cast<OsSocket>(s); }
  static pgmp::NativeSocket from_os(OsSocket s) {
      return s == INVALID_SOCKET ? pgmp::kInvalidSocket : static_cast<pgmp::NativeSocket>(s);
  }
  static int os_close(OsSocket s) { return closesocket(s); }
  static int os_shutdown(OsSocket s) { return shutdown(s, SD_BOTH); }
#else
  #include <arpa/inet.h>
  #include <cerrno>
  #include <fcntl.h>
  #include <netdb.h>
  #include <netinet/in.h>
  #include <netinet/tcp.h>
  #include <sys/select.h>
  #include <sys/socket.h>
  #include <unistd.h>
  using OsSocket = int;
  static constexpr OsSocket kOsInvalidSocket = -1;
  static OsSocket to_os(pgmp::NativeSocket s) { return static_cast<OsSocket>(s); }
  static pgmp::NativeSocket from_os(OsSocket s) {
      return s < 0 ? pgmp::kInvalidSocket : static_cast<pgmp::NativeSocket>(s);
  }
  static int os_close(OsSocket s) { return ::close(s); }
  static int os_shutdown(OsSocket s) { return ::shutdown(s, SHUT_RDWR); }
#endif

namespace pgmp {

namespace {

uint64_t steady_now_ms() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

int wait_socket(NativeSocket sock, bool for_write, int timeout_ms) {
    if (sock == kInvalidSocket) return -1;
    if (timeout_ms < 0) timeout_ms = 0;

    fd_set fds;
    FD_ZERO(&fds);
    OsSocket os = to_os(sock);
    FD_SET(os, &fds);

    timeval tv{};
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = static_cast<long>((timeout_ms % 1000) * 1000);

    int nfds = static_cast<int>(os) + 1;
    int r = ::select(nfds,
                     for_write ? nullptr : &fds,
                     for_write ? &fds : nullptr,
                     nullptr,
                     &tv);
    if (r < 0) {
        if (socket_would_block(socket_last_error())) return 0;
        return -1;
    }
    if (r == 0) return 0;
    return FD_ISSET(os, &fds) ? 1 : 0;
}

} // namespace

bool ensure_wsa_initialized() {
#ifdef _WIN32
    static std::once_flag once;
    static bool initialized = false;
    std::call_once(once, []() {
        WSADATA wsa{};
        initialized = (WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
    });
    return initialized;
#else
    return true;
#endif
}

int socket_last_error() {
#ifdef _WIN32
    return WSAGetLastError();
#else
    return errno;
#endif
}

bool socket_would_block(int error) {
#ifdef _WIN32
    return error == WSAEWOULDBLOCK || error == WSAEINPROGRESS || error == WSAEINTR;
#else
    return error == EWOULDBLOCK || error == EAGAIN || error == EINPROGRESS || error == EINTR;
#endif
}

void set_nonblocking(NativeSocket sock) {
    if (sock == kInvalidSocket) return;
    OsSocket os = to_os(sock);
#ifdef _WIN32
    u_long mode = 1;
    ioctlsocket(os, FIONBIO, &mode);
#else
    int flags = fcntl(os, F_GETFL, 0);
    if (flags >= 0) fcntl(os, F_SETFL, flags | O_NONBLOCK);
#endif
}

bool configure_tcp_socket(NativeSocket sock) {
    if (sock == kInvalidSocket) return false;
    OsSocket os = to_os(sock);
    int one = 1;
    (void)setsockopt(os, IPPROTO_TCP, TCP_NODELAY,
                     reinterpret_cast<const char*>(&one), sizeof(one));
    (void)setsockopt(os, SOL_SOCKET, SO_KEEPALIVE,
                     reinterpret_cast<const char*>(&one), sizeof(one));
    set_nonblocking(sock);
    return true;
}

NativeSocket create_tcp_socket() {
    if (!ensure_wsa_initialized()) return kInvalidSocket;
    OsSocket s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == kOsInvalidSocket) return kInvalidSocket;
    return from_os(s);
}

bool bind_and_listen_tcp(uint16_t port, NativeSocket& out_socket, std::string* error) {
    out_socket = kInvalidSocket;
    NativeSocket sock = create_tcp_socket();
    if (sock == kInvalidSocket) {
        if (error != nullptr) {
            *error = "socket() failed err=" + std::to_string(socket_last_error());
        }
        return false;
    }

    OsSocket os = to_os(sock);
    int one = 1;
    (void)setsockopt(os, SOL_SOCKET, SO_REUSEADDR,
                     reinterpret_cast<const char*>(&one), sizeof(one));
    set_nonblocking(sock);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);

    if (::bind(os, reinterpret_cast<sockaddr*>(&addr), static_cast<int>(sizeof(addr))) != 0) {
        if (error != nullptr) {
            *error = "bind() failed err=" + std::to_string(socket_last_error());
        }
        close_native_socket(sock);
        return false;
    }
    if (::listen(os, 8) != 0) {
        if (error != nullptr) {
            *error = "listen() failed err=" + std::to_string(socket_last_error());
        }
        close_native_socket(sock);
        return false;
    }
    out_socket = sock;
    return true;
}

NativeSocket accept_tcp(NativeSocket listen_socket,
                        std::string* peer_ip,
                        uint16_t* peer_port) {
    if (listen_socket == kInvalidSocket) return kInvalidSocket;

    sockaddr_in peer{};
    socklen_t peer_len = sizeof(peer);
    OsSocket client = ::accept(to_os(listen_socket),
                               reinterpret_cast<sockaddr*>(&peer),
                               &peer_len);
    if (client == kOsInvalidSocket) return kInvalidSocket;

    NativeSocket accepted = from_os(client);
    if (accepted == kInvalidSocket) return kInvalidSocket;
    configure_tcp_socket(accepted);

    if (peer_ip != nullptr) {
        char buf[64]{};
        if (inet_ntop(AF_INET, &peer.sin_addr, buf, sizeof(buf)) != nullptr) {
            *peer_ip = buf;
        }
    }
    if (peer_port != nullptr) {
        *peer_port = ntohs(peer.sin_port);
    }
    return accepted;
}

NativeSocket connect_tcp(const std::string& host,
                         uint16_t port,
                         int timeout_ms,
                         const std::atomic<bool>& running,
                         std::string* error) {
    if (!ensure_wsa_initialized()) {
        if (error != nullptr) *error = "Winsock initialization failed";
        return kInvalidSocket;
    }

    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    addrinfo* results = nullptr;
    const std::string port_str = std::to_string(port);
    if (getaddrinfo(host.c_str(), port_str.c_str(), &hints, &results) != 0 || results == nullptr) {
        if (error != nullptr) *error = "resolve failed for " + host;
        return kInvalidSocket;
    }

    const uint64_t deadline = steady_now_ms() + static_cast<uint64_t>(timeout_ms > 0 ? timeout_ms : 0);
    NativeSocket connected = kInvalidSocket;
    int last_error = 0;

    for (addrinfo* ai = results; ai != nullptr && running.load(); ai = ai->ai_next) {
        OsSocket os = ::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (os == kOsInvalidSocket) continue;
        NativeSocket candidate = from_os(os);
        if (candidate == kInvalidSocket) continue;

        set_nonblocking(candidate);
        int rc = ::connect(os, ai->ai_addr, static_cast<int>(ai->ai_addrlen));
        bool ok = (rc == 0);
        if (!ok) {
            int err = socket_last_error();
            if (!socket_would_block(err)) {
                last_error = err;
            } else {
                while (running.load() && steady_now_ms() < deadline) {
                    int writable = wait_writable(candidate, 100);
                    if (writable == 1) {
                        int so_error = 0;
                        socklen_t slen = sizeof(so_error);
                        (void)getsockopt(os, SOL_SOCKET, SO_ERROR,
                                         reinterpret_cast<char*>(&so_error), &slen);
                        if (so_error == 0) {
                            ok = true;
                        } else {
                            last_error = so_error;
                        }
                        break;
                    }
                    if (writable < 0) {
                        last_error = socket_last_error();
                        break;
                    }
                }
            }
        }

        if (ok && running.load()) {
            configure_tcp_socket(candidate);
            connected = candidate;
            last_error = 0;
            break;
        }
        close_native_socket(candidate);
    }

    freeaddrinfo(results);
    if (connected == kInvalidSocket && error != nullptr) {
        *error = "connect failed err=" + std::to_string(last_error);
    }
    return connected;
}

int wait_readable(NativeSocket sock, int timeout_ms) {
    return wait_socket(sock, false, timeout_ms);
}

int wait_writable(NativeSocket sock, int timeout_ms) {
    return wait_socket(sock, true, timeout_ms);
}

int send_socket(NativeSocket sock, const void* data, size_t len) {
    if (sock == kInvalidSocket || (data == nullptr && len > 0)) return -1;
    if (len == 0) return 0;
    int chunk = len > 0x7FFFFFFFu ? 0x7FFFFFFF : static_cast<int>(len);
#ifdef _WIN32
    const int flags = 0;
#else
    const int flags = MSG_NOSIGNAL;
#endif
    return static_cast<int>(::send(to_os(sock), static_cast<const char*>(data), chunk, flags));
}

int recv_socket(NativeSocket sock, void* data, size_t len) {
    if (sock == kInvalidSocket || (data == nullptr && len > 0)) return -1;
    if (len == 0) return 0;
    int chunk = len > 0x7FFFFFFFu ? 0x7FFFFFFF : static_cast<int>(len);
    return static_cast<int>(::recv(to_os(sock), static_cast<char*>(data), chunk, 0));
}

void close_native_socket(NativeSocket sock) {
    if (sock == kInvalidSocket) return;
    OsSocket os = to_os(sock);
    (void)os_shutdown(os);
    (void)os_close(os);
}

} // namespace pgmp
