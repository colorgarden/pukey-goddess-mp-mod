#include "../src/net_tcp.hpp"
#include "../src/socket_ops.hpp"
#include "../src/sync_transport.hpp"
#include "test_support.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

using namespace pgmp;

namespace {

uint64_t test_now_ms() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

template <typename Predicate>
bool wait_until(Predicate pred, int timeout_ms) {
    const uint64_t deadline = test_now_ms() + static_cast<uint64_t>(timeout_ms);
    while (test_now_ms() < deadline) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return pred();
}

uint16_t reserve_free_port() {
    int s = ::socket(AF_INET, SOCK_STREAM, 0);
    PGMP_ASSERT(s >= 0);
    int one = 1;
    (void)setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    PGMP_ASSERT(::bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
    socklen_t len = sizeof(addr);
    PGMP_ASSERT(::getsockname(s, reinterpret_cast<sockaddr*>(&addr), &len) == 0);
    const uint16_t port = ntohs(addr.sin_port);
    ::close(s);
    return port;
}

NetConfig make_config(Role role, uint16_t port, const std::string& name) {
    NetConfig cfg{};
    cfg.role = role;
    cfg.host = "127.0.0.1";
    cfg.port = port;
    cfg.player_name = name;
    cfg.auto_reconnect = false;
    return cfg;
}

NativeSocket connect_raw(uint16_t port) {
    std::atomic<bool> running{true};
    std::string err;
    NativeSocket s = connect_tcp("127.0.0.1", port, 2000, running, &err);
    PGMP_ASSERT(s != kInvalidSocket);
    return s;
}

bool send_all(NativeSocket s, const void* data, size_t len) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    size_t sent = 0;
    const uint64_t deadline = test_now_ms() + 2000;
    while (sent < len && test_now_ms() < deadline) {
        int n = send_socket(s, bytes + sent, len - sent);
        if (n > 0) {
            sent += static_cast<size_t>(n);
        } else if (n < 0 && socket_would_block(socket_last_error())) {
            if (wait_writable(s, 50) < 0) return false;
        } else {
            return false;
        }
    }
    return sent == len;
}

bool recv_packet(NativeSocket s, StreamDecoder& decoder, DecodedPacket& out, int timeout_ms) {
    const uint64_t deadline = test_now_ms() + static_cast<uint64_t>(timeout_ms);
    while (test_now_ms() < deadline) {
        if (decoder.next(out, nullptr)) return true;
        int ready = wait_readable(s, 50);
        if (ready < 0) return false;
        if (ready > 0) {
            uint8_t buf[2048];
            int n = recv_socket(s, buf, sizeof(buf));
            if (n > 0) {
                decoder.feed(buf, static_cast<size_t>(n));
            } else if (n == 0) {
                return false;
            } else if (!socket_would_block(socket_last_error())) {
                return false;
            }
        }
    }
    return decoder.next(out, nullptr);
}

const DecodedPacket* find_packet(const std::vector<DecodedPacket>& packets, MsgType type) {
    for (const DecodedPacket& pkt : packets) {
        if (pkt.type == type) return &pkt;
    }
    return nullptr;
}

void test_persistent_host_listener() {
    const uint16_t port = reserve_free_port();
    TcpPeer host;
    std::atomic<int> connected_count{0};
    host.set_on_connected_callback([&]() { connected_count.fetch_add(1); });
    PGMP_ASSERT(host.start(make_config(Role::Host, port, "Host")));
    PGMP_ASSERT_EQ(host.listener_bind_count(), static_cast<uint64_t>(1));
    PGMP_ASSERT_EQ(host.state(), ConnState::Listening);

    for (int i = 0; i < 10; ++i) {
        const std::string client_name = "Client" + std::to_string(i);
        TcpPeer client;
        PGMP_ASSERT(client.start(make_config(Role::Client, port, client_name)));
        PGMP_ASSERT(wait_until([&]() {
            return host.is_connected() && client.is_connected();
        }, 3000));
        PGMP_ASSERT_EQ(host.peer_name(), client_name);
        PGMP_ASSERT_EQ(host.session_seed(), client.session_seed());
        PGMP_ASSERT_EQ(host.listener_bind_count(), static_cast<uint64_t>(1));

        client.stop();
        PGMP_ASSERT(wait_until([&]() {
            return !host.is_connected() && host.state() == ConnState::Listening;
        }, 2000));
        PGMP_ASSERT_EQ(host.listener_bind_count(), static_cast<uint64_t>(1));
    }

    PGMP_ASSERT_EQ(connected_count.load(), 10);
    PGMP_ASSERT_EQ(host.listener_bind_count(), static_cast<uint64_t>(1));
    host.stop();
}

void test_handshake_validation() {
    const uint16_t port = reserve_free_port();
    TcpPeer host;
    PGMP_ASSERT(host.start(make_config(Role::Host, port, "Host")));

    auto probe = [&](uint16_t version, uint32_t build, uint8_t expected_accepted) {
        NativeSocket s = connect_raw(port);
        MsgHello hello{};
        hello.protocol_version = version;
        hello.role = static_cast<uint8_t>(Role::Client);
        hello.game_build = build;
        copy_fixed_str(hello.player_name, sizeof(hello.player_name), "Probe");

        std::vector<uint8_t> frame;
        encode_frame(MsgType::Hello, 1, &hello, static_cast<uint32_t>(sizeof(hello)), frame);
        PGMP_ASSERT(send_all(s, frame.data(), frame.size()));

        StreamDecoder decoder;
        DecodedPacket pkt;
        PGMP_ASSERT(recv_packet(s, decoder, pkt, 2000));
        PGMP_ASSERT_EQ(pkt.type, MsgType::HelloAck);
        PGMP_ASSERT(pkt.payload.size() >= sizeof(MsgHelloAck));
        MsgHelloAck ack{};
        std::memcpy(&ack, pkt.payload.data(), sizeof(ack));
        PGMP_ASSERT_EQ(static_cast<unsigned>(ack.accepted),
                       static_cast<unsigned>(expected_accepted));

        close_native_socket(s);
        PGMP_ASSERT(wait_until([&]() {
            return host.state() == ConnState::Listening;
        }, 2000));
    };

    probe(1, GAME_BUILD_SIGNATURE, 0);
    probe(PROTOCOL_VERSION, 0x11223344u, 0);
    probe(PROTOCOL_VERSION, GAME_BUILD_SIGNATURE, 1);

    PGMP_ASSERT_EQ(host.listener_bind_count(), static_cast<uint64_t>(1));
    host.stop();
}

void test_concurrent_send_and_stop() {
    const uint16_t port = reserve_free_port();
    TcpPeer host;
    TcpPeer client;
    PGMP_ASSERT(host.start(make_config(Role::Host, port, "Host")));
    PGMP_ASSERT(client.start(make_config(Role::Client, port, "Client")));
    PGMP_ASSERT(wait_until([&]() {
        return host.is_connected() && client.is_connected();
    }, 3000));

    MsgChat chat{};
    copy_fixed_str(chat.text, sizeof(chat.text), "stress");
    std::atomic<bool> keep_sending{true};
    std::atomic<uint64_t> attempts{0};
    std::vector<std::thread> senders;

    for (int i = 0; i < 4; ++i) {
        senders.emplace_back([&]() {
            while (keep_sending.load()) {
                client.send_raw(MsgType::Chat, &chat, static_cast<uint32_t>(sizeof(chat)));
                attempts.fetch_add(1, std::memory_order_relaxed);
            }
        });
    }
    for (int i = 0; i < 2; ++i) {
        senders.emplace_back([&]() {
            while (keep_sending.load()) {
                host.send_raw(MsgType::Chat, &chat, static_cast<uint32_t>(sizeof(chat)));
                attempts.fetch_add(1, std::memory_order_relaxed);
            }
        });
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    client.stop();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    host.stop();
    keep_sending.store(false);
    for (std::thread& t : senders) t.join();

    PGMP_ASSERT(attempts.load() > 0);
    PGMP_ASSERT(!client.is_connected());
    PGMP_ASSERT(!host.is_connected());
    client.stop();
    host.stop();
}

void test_pgmp_v2_packet_exchange() {
    static_assert(std::is_base_of<ISyncTransport, TcpPeer>::value,
                  "TcpPeer must inherit ISyncTransport");
    static_assert(std::is_convertible<TcpPeer*, ISyncTransport*>::value,
                  "TcpPeer must be usable as ISyncTransport&");

    const uint16_t port = reserve_free_port();
    TcpPeer host;
    TcpPeer client;
    std::mutex rx_mtx;
    std::vector<DecodedPacket> host_rx;
    std::vector<DecodedPacket> client_rx;

    host.set_packet_callback([&](const DecodedPacket& pkt) {
        std::lock_guard<std::mutex> lk(rx_mtx);
        host_rx.push_back(pkt);
    });
    client.set_packet_callback([&](const DecodedPacket& pkt) {
        std::lock_guard<std::mutex> lk(rx_mtx);
        client_rx.push_back(pkt);
    });

    PGMP_ASSERT(host.start(make_config(Role::Host, port, "Host")));
    PGMP_ASSERT(client.start(make_config(Role::Client, port, "Client")));
    PGMP_ASSERT(wait_until([&]() {
        return host.is_connected() && client.is_connected();
    }, 3000));

    MsgChat chat{};
    copy_fixed_str(chat.text, sizeof(chat.text), "hello pgmp v2");
    PGMP_ASSERT(client.send_struct(MsgType::Chat, chat));

    MsgBoardSync board{};
    board.turn = 3;
    board.phase = 1;
    board.glass_count = 2;
    board.reason = 1;
    board.glasses[0].drink_id = 101;
    board.glasses[0].alcohol = 20;
    board.glasses[0].multiplier = 1.5f;
    board.glasses[0].flags = 3;
    board.glasses[1].drink_id = 102;
    board.glasses[1].alcohol = 35;
    board.glasses[1].multiplier = 2.0f;
    board.glasses[1].flags = 1;

    ISyncTransport& client_transport = client;
    PGMP_ASSERT(client_transport.send_message(MsgType::BoardSync, board));

    MsgDeckSync deck{};
    deck.turn = 7;
    for (int32_t i = 0; i < 4000; ++i) {
        deck.deck_drink_ids.push_back(1000 + i);
    }
    deck.discard_drink_ids = {5, 6, 7};
    PGMP_ASSERT(client.send_message(MsgType::DeckSync, deck));

    MsgRuleStateSync rule{};
    rule.turn = 4;
    rule.gauge = 2;
    rule.gauge_max = 6;
    rule.primary_id = 7;
    rule.partner_id = 8;
    rule.last_suggested_id = 7;
    rule.last_suggested_partner_id = 8;
    rule.reroll_cost_paid = 25;
    rule.is_reroll = 1;
    rule.active_skill_ids = {7, 8, 9};
    PGMP_ASSERT(host.send_message(MsgType::RuleStateSync, rule));

    MsgGlassSelect select{};
    select.turn = 4;
    select.glass_index = 2;
    select.drink_id = 102;
    select.seq_in_turn = 1;
    PGMP_ASSERT(host.send_struct(MsgType::GlassSelect, select));

    PGMP_ASSERT(wait_until([&]() {
        std::lock_guard<std::mutex> lk(rx_mtx);
        return host_rx.size() >= 3 && client_rx.size() >= 2;
    }, 3000));

    std::vector<DecodedPacket> host_packets;
    std::vector<DecodedPacket> client_packets;
    {
        std::lock_guard<std::mutex> lk(rx_mtx);
        host_packets = host_rx;
        client_packets = client_rx;
    }

    const DecodedPacket* chat_pkt = find_packet(host_packets, MsgType::Chat);
    PGMP_ASSERT(chat_pkt != nullptr);
    PGMP_ASSERT_EQ(chat_pkt->payload.size(), sizeof(MsgChat));
    PGMP_ASSERT(std::memcmp(chat_pkt->payload.data(), &chat, sizeof(chat)) == 0);

    const DecodedPacket* board_pkt = find_packet(host_packets, MsgType::BoardSync);
    PGMP_ASSERT(board_pkt != nullptr);
    MsgBoardSync board_got{};
    PGMP_ASSERT(decode_message(*board_pkt, MsgType::BoardSync, board_got));
    PGMP_ASSERT_EQ(board_got.turn, board.turn);
    PGMP_ASSERT_EQ(board_got.phase, board.phase);
    PGMP_ASSERT_EQ(static_cast<unsigned>(board_got.glass_count),
                   static_cast<unsigned>(board.glass_count));
    PGMP_ASSERT_EQ(board_got.glasses[0].drink_id, board.glasses[0].drink_id);
    PGMP_ASSERT_EQ(board_got.glasses[1].drink_id, board.glasses[1].drink_id);

    const DecodedPacket* deck_pkt = find_packet(host_packets, MsgType::DeckSync);
    PGMP_ASSERT(deck_pkt != nullptr);
    MsgDeckSync deck_got{};
    PGMP_ASSERT(decode_message(*deck_pkt, MsgType::DeckSync, deck_got));
    PGMP_ASSERT_EQ(deck_got.turn, deck.turn);
    PGMP_ASSERT(deck_got.deck_drink_ids == deck.deck_drink_ids);
    PGMP_ASSERT(deck_got.discard_drink_ids == deck.discard_drink_ids);

    const DecodedPacket* rule_pkt = find_packet(client_packets, MsgType::RuleStateSync);
    PGMP_ASSERT(rule_pkt != nullptr);
    MsgRuleStateSync rule_got{};
    PGMP_ASSERT(decode_message(*rule_pkt, MsgType::RuleStateSync, rule_got));
    PGMP_ASSERT_EQ(rule_got.turn, rule.turn);
    PGMP_ASSERT_EQ(rule_got.gauge, rule.gauge);
    PGMP_ASSERT(rule_got.active_skill_ids == rule.active_skill_ids);

    const DecodedPacket* select_pkt = find_packet(client_packets, MsgType::GlassSelect);
    PGMP_ASSERT(select_pkt != nullptr);
    PGMP_ASSERT_EQ(select_pkt->payload.size(), sizeof(MsgGlassSelect));
    PGMP_ASSERT(std::memcmp(select_pkt->payload.data(), &select, sizeof(select)) == 0);

    PGMP_ASSERT_EQ(host.crc_errors(), static_cast<uint64_t>(0));
    PGMP_ASSERT_EQ(client.crc_errors(), static_cast<uint64_t>(0));

    client.stop();
    host.stop();
}

} // namespace

void run_net_tcp_tests() {
    test_persistent_host_listener();
    test_handshake_validation();
    test_concurrent_send_and_stop();
    test_pgmp_v2_packet_exchange();
    std::printf("[PASS] net_tcp tests\n");
}
