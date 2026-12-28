#include <arpa/inet.h>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

// ============================================================================
// Minimal 2-Player TCP Relay Server for NAT Traversal (Optional)
// Usage: ./pukey-mp-relay [port] (default 27420)
// Forwards raw PGMP v2 TCP frames bidirectionally between the first two clients
// so two players can both connect in "Client" mode (or Host+Client via relay).
// The relay is framing-agnostic: CRC-protected v2 frames pass through untouched.
// Note: First connected peer is paired with second connected peer.
// ============================================================================

static volatile sig_atomic_t g_stop = 0;
static void on_sig(int) { g_stop = 1; }

static void set_nodelay(int fd) {
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
}

int main(int argc, char** argv) {
    uint16_t port = 27420;
    if (argc >= 2) port = static_cast<uint16_t>(std::atoi(argv[1]));

    std::signal(SIGINT, on_sig);
    std::signal(SIGTERM, on_sig);
    std::signal(SIGPIPE, SIG_IGN);

    int ls = socket(AF_INET, SOCK_STREAM, 0);
    if (ls < 0) {
        std::perror("socket");
        return 1;
    }
    int one = 1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);

    if (bind(ls, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || listen(ls, 4) != 0) {
        std::perror("bind/listen");
        close(ls);
        return 1;
    }

    std::printf("[RELAY] Listening on 0.0.0.0:%u (waiting for 2 players)...\n", port);
    std::fflush(stdout);

    int peers[2] = {-1, -1};
    uint8_t buf[8192];

    while (!g_stop) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(ls, &rfds);
        int maxfd = ls;
        for (int p : peers) {
            if (p >= 0) {
                FD_SET(p, &rfds);
                if (p > maxfd) maxfd = p;
            }
        }

        timeval tv{0, 200000};
        int r = select(maxfd + 1, &rfds, nullptr, nullptr, &tv);
        if (r <= 0) continue;

        if (FD_ISSET(ls, &rfds)) {
            sockaddr_in cli{};
            socklen_t clen = sizeof(cli);
            int c = accept(ls, reinterpret_cast<sockaddr*>(&cli), &clen);
            if (c >= 0) {
                set_nodelay(c);
                int slot = (peers[0] < 0) ? 0 : (peers[1] < 0 ? 1 : -1);
                if (slot < 0) {
                    close(c);
                } else {
                    peers[slot] = c;
                    char ip[64]{};
                    inet_ntop(AF_INET, &cli.sin_addr, ip, sizeof(ip));
                    std::printf("[RELAY] Slot %d joined from %s:%u\n", slot, ip, ntohs(cli.sin_port));
                    std::fflush(stdout);
                }
            }
        }

        for (int i = 0; i < 2; ++i) {
            if (peers[i] >= 0 && FD_ISSET(peers[i], &rfds)) {
                ssize_t n = recv(peers[i], buf, sizeof(buf), 0);
                if (n <= 0) {
                    std::printf("[RELAY] Slot %d disconnected\n", i);
                    std::fflush(stdout);
                    close(peers[i]);
                    peers[i] = -1;
                } else {
                    int other = peers[1 - i];
                    if (other >= 0) {
                        ssize_t sent = 0;
                        while (sent < n) {
                            ssize_t w = send(other, buf + sent, static_cast<size_t>(n - sent), 0);
                            if (w <= 0) break;
                            sent += w;
                        }
                    }
                }
            }
        }
    }

    for (int p : peers) if (p >= 0) close(p);
    close(ls);
    return 0;
}
