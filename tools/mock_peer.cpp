#include "../src/net_tcp.hpp"
#include "../src/sync_state.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

// ============================================================================
// Standalone PGMP v2 Mock Peer / Protocol Debugger CLI
// Usage:
//   ./pukey-mp-peer host [port]
//   ./pukey-mp-peer client <ip> [port]
// Lets you test live TCP connectivity & simulate an opponent action!
// ============================================================================

using namespace pgmp;

namespace {

std::string fixed_string(const char* data, size_t cap) {
    size_t n = 0;
    while (n < cap && data[n] != '\0') ++n;
    return std::string(data, n);
}

std::string join_list(const std::vector<int32_t>& items) {
    std::string out;
    for (size_t i = 0; i < items.size(); ++i) {
        if (i != 0) out += ",";
        out += std::to_string(items[i]);
    }
    return out;
}

void print_packet(const DecodedPacket& pkt) {
    if (pkt.type == MsgType::Hello) {
        MsgHello msg{};
        if (decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) {
            std::printf("[RX] Hello v=%u role=%u build=0x%08X name=%s\n",
                        static_cast<unsigned>(msg.protocol_version),
                        static_cast<unsigned>(msg.role),
                        static_cast<unsigned>(msg.game_build),
                        fixed_string(msg.player_name, sizeof(msg.player_name)).c_str());
            std::fflush(stdout);
            return;
        }
    } else if (pkt.type == MsgType::HelloAck) {
        MsgHelloAck msg{};
        if (decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) {
            std::printf("[RX] HelloAck accepted=%u role=%u seed=0x%08X name=%s\n",
                        static_cast<unsigned>(msg.accepted),
                        static_cast<unsigned>(msg.peer_role),
                        static_cast<unsigned>(msg.session_seed),
                        fixed_string(msg.peer_name, sizeof(msg.peer_name)).c_str());
            std::fflush(stdout);
            return;
        }
    } else if (pkt.type == MsgType::Ping || pkt.type == MsgType::Pong) {
        MsgPingPong msg{};
        if (decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) {
            std::printf("[RX] %s ts=%llu\n", pkt.type == MsgType::Ping ? "Ping" : "Pong",
                        static_cast<unsigned long long>(msg.timestamp_ms));
            std::fflush(stdout);
            return;
        }
    } else if (pkt.type == MsgType::MatchStart) {
        MsgMatchStart msg{};
        if (decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) {
            std::printf("[RX] MatchStart id=%u seed=0x%08X round=%d alc_max=%d/%d first=%u\n",
                        static_cast<unsigned>(msg.match_id),
                        static_cast<unsigned>(msg.session_seed), msg.round_num,
                        msg.host_alc_max, msg.client_alc_max,
                        static_cast<unsigned>(msg.host_goes_first));
            std::fflush(stdout);
            return;
        }
    } else if (pkt.type == MsgType::FullStateSnapshot) {
        CanonicalMatchState state{};
        if (decode_full_snapshot(pkt, state)) {
            std::printf("[RX] FullStateSnapshot match=%u rev=%u hash=0x%016llX "
                        "coins(h=%lld,c=%lld) turn=%d\n",
                        static_cast<unsigned>(state.match_id),
                        static_cast<unsigned>(state.revision),
                        static_cast<unsigned long long>(compute_state_hash(state)),
                        static_cast<long long>(state.economy.host_balance),
                        static_cast<long long>(state.economy.client_balance),
                        state.board.turn);
            std::fflush(stdout);
            return;
        }
    } else if (pkt.type == MsgType::ResyncRequest) {
        MsgResyncRequest msg{};
        if (decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) {
            std::printf("[RX] ResyncRequest match=%u rev=%u reason=%u\n",
                        static_cast<unsigned>(msg.match_id),
                        static_cast<unsigned>(msg.current_revision),
                        static_cast<unsigned>(msg.reason));
            std::fflush(stdout);
            return;
        }
    } else if (pkt.type == MsgType::DeckSync) {
        MsgDeckSync msg{};
        if (decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) {
            std::printf("[RX] DeckSync turn=%d deck=[%s] discard=[%s]\n", msg.turn,
                        join_list(msg.deck_drink_ids).c_str(),
                        join_list(msg.discard_drink_ids).c_str());
            std::fflush(stdout);
            return;
        }
    } else if (pkt.type == MsgType::BoardSync) {
        MsgBoardSync msg{};
        if (decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) {
            std::printf("[RX] BoardSync turn=%d phase=%d glasses=%u reason=%u:",
                        msg.turn, msg.phase, static_cast<unsigned>(msg.glass_count),
                        static_cast<unsigned>(msg.reason));
            const unsigned count = msg.glass_count < MAX_SYNC_GLASSES ? msg.glass_count
                                                                       : MAX_SYNC_GLASSES;
            for (unsigned i = 0; i < count; ++i) {
                const GlassSlotEntry& g = msg.glasses[i];
                std::printf(" [slot%u: id=%d alc=%d mult=%.2f flags=%u]", i, g.drink_id,
                            g.alcohol, g.multiplier, static_cast<unsigned>(g.flags));
            }
            std::printf("\n");
            std::fflush(stdout);
            return;
        }
    } else if (pkt.type == MsgType::CoinFlip) {
        MsgCoinFlip msg{};
        if (decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) {
            std::printf("[RX] CoinFlip turn=%d host_won=%u\n", msg.turn,
                        static_cast<unsigned>(msg.host_won_coin));
            std::fflush(stdout);
            return;
        }
    } else if (pkt.type == MsgType::GlassSelect) {
        MsgGlassSelect msg{};
        if (decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) {
            std::printf("[RX] GlassSelect turn=%d slot=%d drink=%d seq=%d\n", msg.turn,
                        msg.glass_index, msg.drink_id, msg.seq_in_turn);
            std::fflush(stdout);
            return;
        }
    } else if (pkt.type == MsgType::DrinkPlayed) {
        MsgDrinkPlayed msg{};
        if (decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) {
            std::printf("[RX] DrinkPlayed turn=%d drink=%d\n", msg.turn, msg.drink_id);
            std::fflush(stdout);
            return;
        }
    } else if (pkt.type == MsgType::DeckMutation) {
        MsgDeckMutation msg{};
        if (decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) {
            std::printf("[RX] DeckMutation turn=%d drink=%d kind=%s\n", msg.turn, msg.drink_id,
                        msg.is_bless != 0 ? "bless" : "ban");
            std::fflush(stdout);
            return;
        }
    } else if (pkt.type == MsgType::CardInventorySync) {
        MsgCardInventorySync msg{};
        if (decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) {
            std::printf("[RX] CardInventorySync turn=%d skills=[%s] ranks=[%s] hand=[%s]\n",
                        msg.turn, join_list(msg.equipped_skill_ids).c_str(),
                        join_list(msg.equipped_ranks).c_str(),
                        join_list(msg.drink_hand_ids).c_str());
            std::fflush(stdout);
            return;
        }
    } else if (pkt.type == MsgType::TrickUsed) {
        MsgTrickUsed msg{};
        if (decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) {
            std::printf("[RX] TrickUsed turn=%d skill=%d target=%d\n", msg.turn,
                        msg.skill_item_id, msg.target_glass_index);
            std::fflush(stdout);
            return;
        }
    } else if (pkt.type == MsgType::TrickCanceled) {
        MsgTrickCanceled msg{};
        if (decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) {
            std::printf("[RX] TrickCanceled turn=%d skill=%d reason=%u\n", msg.turn,
                        msg.skill_item_id, static_cast<unsigned>(msg.reason));
            std::fflush(stdout);
            return;
        }
    } else if (pkt.type == MsgType::CardStateSync) {
        MsgCardStateSync msg{};
        if (decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) {
            std::printf("[RX] CardStateSync turn=%d sealed=[%s] face_down=[%s]\n", msg.turn,
                        join_list(msg.sealed_skill_ids).c_str(),
                        join_list(msg.face_down_skill_ids).c_str());
            std::fflush(stdout);
            return;
        }
    } else if (pkt.type == MsgType::CoinSync) {
        MsgCoinSync msg{};
        if (decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) {
            std::printf("[RX] CoinSync slot=%u baseline=%u balance=%lld delta=%lld "
                        "reason=%u mult=%.2f/%.2f/%.2f\n",
                        static_cast<unsigned>(msg.slot),
                        static_cast<unsigned>(msg.fair_pvp_baseline),
                        static_cast<long long>(msg.balance),
                        static_cast<long long>(msg.delta), static_cast<unsigned>(msg.reason),
                        msg.coin_gain_mult, msg.coin_used_mult, msg.fam_coin_gain_mult);
            std::fflush(stdout);
            return;
        }
    } else if (pkt.type == MsgType::FamSkillSync) {
        MsgFamSkillSync msg{};
        if (decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) {
            std::printf("[RX] FamSkillSync turn=%d fam_skill=%d\n", msg.turn,
                        msg.fam_skill_id);
            std::fflush(stdout);
            return;
        }
    } else if (pkt.type == MsgType::RuleStateSync) {
        MsgRuleStateSync msg{};
        if (decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) {
            std::printf("[RX] RuleStateSync turn=%d gauge=%d/%d primary=%d partner=%d "
                        "suggested=%d/%d reroll=%u cost=%d active=[%s]\n",
                        msg.turn, msg.gauge, msg.gauge_max, msg.primary_id, msg.partner_id,
                        msg.last_suggested_id, msg.last_suggested_partner_id,
                        static_cast<unsigned>(msg.is_reroll), msg.reroll_cost_paid,
                        join_list(msg.active_skill_ids).c_str());
            std::fflush(stdout);
            return;
        }
    } else if (pkt.type == MsgType::StatusSync) {
        MsgStatusSync msg{};
        if (decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) {
            std::printf("[RX] StatusSync turn=%d sender=%d/%d tp=%d busted=%u "
                        "opp=%d/%d busted=%u\n",
                        msg.turn, msg.sender_alcohol, msg.sender_alcohol_max, msg.sender_tp,
                        static_cast<unsigned>(msg.sender_busted), msg.opp_alcohol,
                        msg.opp_alcohol_max, static_cast<unsigned>(msg.opp_busted));
            std::fflush(stdout);
            return;
        }
    } else if (pkt.type == MsgType::AlcoholFullSync) {
        MsgAlcoholFullSync msg{};
        if (decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) {
            const DrinkerState& d = msg.drinker;
            std::printf("[RX] AlcoholFullSync turn=%d slot=%u cool=%u recover=%u "
                        "reverse=%u cheer1=%u\n",
                        msg.turn, static_cast<unsigned>(msg.slot),
                        static_cast<unsigned>(msg.cool_off_override),
                        static_cast<unsigned>(msg.is_recover_coin_flip),
                        static_cast<unsigned>(msg.is_reverse_glass_select),
                        static_cast<unsigned>(msg.is_finished_1st_cheer));
            std::printf("    drinker: busted=%u state=%u alc=%d/%d prev=%d pct=%.2f "
                        "level=%d tp=%d consumed=%d power=%d lp=%d/%d\n",
                        static_cast<unsigned>(d.busted), static_cast<unsigned>(d.alcohol_state),
                        d.alcohol_current, d.alcohol_max, d.alcohol_previous,
                        d.alcohol_percent, d.level, d.total_tp, d.total_alcohol_consumed,
                        d.last_drink_power, d.lp, d.max_lp);
            std::fflush(stdout);
            return;
        }
    } else if (pkt.type == MsgType::SoulSync) {
        MsgSoulSync msg{};
        if (decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) {
            const SoulModifierTotalsState& s = msg.state;
            std::printf("[RX] SoulSync slot=%u reset=%u baseline=%u alc_max_bonus=%d "
                        "free_change=%d hand_limit=%d offset=%d coin_mult=%.2f "
                        "ids=[%s] counts=[%s]\n",
                        static_cast<unsigned>(msg.slot),
                        static_cast<unsigned>(s.is_reset),
                        static_cast<unsigned>(s.fair_pvp_baseline), s.alcohol_max_bonus,
                        s.free_change_count_bonus, s.hand_limit_bonus,
                        s.required_alcohol_offset, s.coin_gained_multiplier,
                        join_list(s.acquired_soul_ids).c_str(),
                        join_list(s.acquired_soul_counts).c_str());
            std::fflush(stdout);
            return;
        }
    } else if (pkt.type == MsgType::Chat) {
        MsgChat msg{};
        if (decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) {
            std::printf("[CHAT] %s\n", fixed_string(msg.text, sizeof(msg.text)).c_str());
            std::fflush(stdout);
            return;
        }
    } else if (pkt.type == MsgType::Disconnect) {
        MsgDisconnect msg{};
        if (decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) {
            std::printf("[RX] Disconnect reason=%u\n", static_cast<unsigned>(msg.reason));
            std::fflush(stdout);
            return;
        }
    }
    std::printf("[RX] MsgType=0x%04x len=%zu\n", static_cast<unsigned>(pkt.type),
                pkt.payload.size());
    std::fflush(stdout);
}

bool parse_i32(const std::string& text, int32_t& out) {
    if (text.empty()) return false;
    char* end = nullptr;
    const long value = std::strtol(text.c_str(), &end, 10);
    if (end == text.c_str() || (end != nullptr && *end != '\0')) return false;
    out = static_cast<int32_t>(value);
    return true;
}

bool parse_i64(const std::string& text, int64_t& out) {
    if (text.empty()) return false;
    char* end = nullptr;
    const long long value = std::strtoll(text.c_str(), &end, 10);
    if (end == text.c_str() || (end != nullptr && *end != '\0')) return false;
    out = static_cast<int64_t>(value);
    return true;
}

std::vector<std::string> split_words(const std::string& line, size_t first_space) {
    std::vector<std::string> args;
    size_t pos = first_space;
    while (pos < line.size()) {
        while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t')) ++pos;
        if (pos >= line.size()) break;
        size_t end = pos;
        while (end < line.size() && line[end] != ' ' && line[end] != '\t') ++end;
        args.push_back(line.substr(pos, end - pos));
        pos = end;
    }
    return args;
}

void print_commands() {
    std::printf("Commands: pick <0|1|2> | coin <balance> <delta> | "
                "rule <primary_id> <partner_id> <gauge> | trick <skill_id> | "
                "alc <cur> <max> <tp> | soul <bonus> | resync | chat <text> | "
                "status | quit\n");
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("Usage:\n  %s host [port]\n  %s client <ip> [port]\n", argv[0], argv[0]);
        return 1;
    }

    NetConfig cfg{};
    cfg.player_name = "CLI_Peer";
    cfg.port = DEFAULT_PORT;

    std::string mode = argv[1];
    if (mode == "host") {
        cfg.role = Role::Host;
        if (argc >= 3) cfg.port = static_cast<uint16_t>(std::atoi(argv[2]));
    } else if (mode == "client") {
        cfg.role = Role::Client;
        if (argc >= 3) cfg.host = argv[2];
        if (argc >= 4) cfg.port = static_cast<uint16_t>(std::atoi(argv[3]));
    } else {
        std::fprintf(stderr, "Unknown mode: %s (expected host|client)\n", mode.c_str());
        return 1;
    }

    TcpPeer peer;
    std::atomic<int32_t> last_turn{0};
    std::atomic<int32_t> last_glasses{3};
    std::atomic<int32_t> last_gauge_max{0};
    std::atomic<uint32_t> last_match_id{0};
    std::atomic<uint32_t> last_revision{0};

    peer.set_log_callback([](const std::string& s) {
        std::printf("%s\n", s.c_str());
        std::fflush(stdout);
    });

    peer.set_packet_callback([&](const DecodedPacket& pkt) {
        switch (pkt.type) {
            case MsgType::MatchStart: {
                MsgMatchStart msg{};
                if (decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) {
                    last_match_id.store(msg.match_id);
                }
                break;
            }
            case MsgType::FullStateSnapshot: {
                CanonicalMatchState state{};
                if (decode_full_snapshot(pkt, state)) {
                    last_match_id.store(state.match_id);
                    last_revision.store(state.revision);
                }
                break;
            }
            case MsgType::ResyncRequest: {
                MsgResyncRequest msg{};
                if (decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) {
                    last_match_id.store(msg.match_id);
                    last_revision.store(msg.current_revision);
                }
                break;
            }
            case MsgType::BoardSync: {
                MsgBoardSync msg{};
                if (decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) {
                    last_turn.store(msg.turn);
                    last_glasses.store(msg.glass_count);
                }
                break;
            }
            case MsgType::GlassSelect: {
                MsgGlassSelect msg{};
                if (decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) {
                    last_turn.store(msg.turn);
                }
                break;
            }
            case MsgType::RuleStateSync: {
                MsgRuleStateSync msg{};
                if (decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) {
                    last_turn.store(msg.turn);
                    if (msg.gauge_max > 0) last_gauge_max.store(msg.gauge_max);
                }
                break;
            }
            default:
                break;
        }
        print_packet(pkt);
    });

    if (!peer.start(cfg)) {
        std::fprintf(stderr, "Failed to start TCP peer\n");
        return 1;
    }

    print_commands();
    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line == "quit" || line == "exit") break;
        if (line.empty()) continue;
        if (line == "status") {
            std::printf("%s\n", peer.status_summary().c_str());
            std::fflush(stdout);
            continue;
        }
        if (line == "resync") {
            MsgResyncRequest msg{};
            msg.match_id = last_match_id.load();
            msg.current_revision = last_revision.load();
            msg.reason = 2;
            if (peer.send_message(MsgType::ResyncRequest, msg)) {
                std::printf("[TX] Sent ResyncRequest match=%u rev=%u\n",
                            static_cast<unsigned>(msg.match_id),
                            static_cast<unsigned>(msg.current_revision));
            } else {
                std::printf("[ERR] Not connected\n");
            }
            std::fflush(stdout);
            continue;
        }
        if (line == "help" || line == "?") {
            print_commands();
            continue;
        }

        const size_t space = line.find(' ');
        const std::string cmd = space == std::string::npos ? line : line.substr(0, space);
        const std::vector<std::string> args =
            space == std::string::npos ? std::vector<std::string>() : split_words(line, space);

        if (cmd == "chat") {
            MsgChat mc{};
            const std::string text = space == std::string::npos ? std::string()
                                                                 : line.substr(space + 1);
            copy_fixed_str(mc.text, sizeof(mc.text), text);
            if (peer.send_message(MsgType::Chat, mc)) {
                std::printf("[TX] Sent Chat\n");
            } else {
                std::printf("[ERR] Not connected\n");
            }
        } else if (cmd == "pick") {
            int32_t idx = 0;
            if (args.size() != 1 || !parse_i32(args[0], idx) || idx < 0 || idx > 2) {
                std::printf("[ERR] Usage: pick <0|1|2> (glasses=%d)\n", last_glasses.load());
            } else {
                MsgGlassSelect gs{};
                gs.turn = last_turn.load();
                gs.glass_index = idx;
                gs.drink_id = 0;
                gs.seq_in_turn = 0;
                if (peer.send_message(MsgType::GlassSelect, gs)) {
                    std::printf("[TX] Sent GlassSelect slot #%d turn=%d\n", idx, gs.turn);
                } else {
                    std::printf("[ERR] Not connected\n");
                }
            }
        } else if (cmd == "coin") {
            int64_t balance = 0;
            int64_t delta = 0;
            if (args.size() != 2 || !parse_i64(args[0], balance) || !parse_i64(args[1], delta)) {
                std::printf("[ERR] Usage: coin <balance> <delta>\n");
            } else {
                MsgCoinSync msg{};
                msg.slot = static_cast<uint8_t>(
                    peer.role() == Role::Client ? PlayerSlot::Client : PlayerSlot::Host);
                msg.balance = balance;
                msg.delta = delta;
                msg.coin_gain_mult = 1.0f;
                msg.coin_used_mult = 1.0f;
                msg.fam_coin_gain_mult = 1.0f;
                if (peer.send_message(MsgType::CoinSync, msg)) {
                    std::printf("[TX] Sent CoinSync balance=%lld delta=%lld\n",
                                static_cast<long long>(balance),
                                static_cast<long long>(delta));
                } else {
                    std::printf("[ERR] Not connected\n");
                }
            }
        } else if (cmd == "rule") {
            int32_t primary = 0;
            int32_t partner = 0;
            int32_t gauge = 0;
            if (args.size() != 3 || !parse_i32(args[0], primary) ||
                !parse_i32(args[1], partner) || !parse_i32(args[2], gauge)) {
                std::printf("[ERR] Usage: rule <primary_id> <partner_id> <gauge>\n");
            } else {
                MsgRuleStateSync msg{};
                msg.turn = last_turn.load();
                msg.gauge = gauge;
                msg.gauge_max = last_gauge_max.load() > 0 ? last_gauge_max.load() : gauge;
                msg.primary_id = primary;
                msg.partner_id = partner;
                msg.last_suggested_id = primary;
                msg.last_suggested_partner_id = partner;
                if (primary != 0) msg.active_skill_ids.push_back(primary);
                if (partner != 0 && partner != primary) msg.active_skill_ids.push_back(partner);
                if (peer.send_message(MsgType::RuleStateSync, msg)) {
                    std::printf("[TX] Sent RuleStateSync primary=%d partner=%d gauge=%d\n",
                                primary, partner, gauge);
                } else {
                    std::printf("[ERR] Not connected\n");
                }
            }
        } else if (cmd == "trick") {
            int32_t skill_id = 0;
            if (args.size() != 1 || !parse_i32(args[0], skill_id)) {
                std::printf("[ERR] Usage: trick <skill_id>\n");
            } else {
                MsgTrickUsed msg{};
                msg.turn = last_turn.load();
                msg.skill_item_id = skill_id;
                msg.target_glass_index = -1;
                if (peer.send_message(MsgType::TrickUsed, msg)) {
                    std::printf("[TX] Sent TrickUsed skill=%d turn=%d\n", skill_id, msg.turn);
                } else {
                    std::printf("[ERR] Not connected\n");
                }
            }
        } else if (cmd == "alc") {
            int32_t cur = 0;
            int32_t max = 0;
            int32_t tp = 0;
            if (args.size() != 3 || !parse_i32(args[0], cur) ||
                !parse_i32(args[1], max) || !parse_i32(args[2], tp)) {
                std::printf("[ERR] Usage: alc <cur> <max> <tp>\n");
            } else {
                MsgAlcoholFullSync msg{};
                msg.turn = last_turn.load();
                msg.slot = static_cast<uint8_t>(
                    peer.role() == Role::Client ? PlayerSlot::Client : PlayerSlot::Host);
                msg.drinker.alcohol_current = cur;
                msg.drinker.alcohol_previous = cur;
                msg.drinker.alcohol_max = max;
                msg.drinker.alcohol_percent =
                    max > 0 ? (static_cast<float>(cur) * 100.0f / static_cast<float>(max)) : 0.0f;
                msg.drinker.total_tp = tp;
                if (peer.send_message(MsgType::AlcoholFullSync, msg)) {
                    std::printf("[TX] Sent AlcoholFullSync cur=%d max=%d tp=%d\n", cur, max, tp);
                } else {
                    std::printf("[ERR] Not connected\n");
                }
            }
        } else if (cmd == "soul") {
            int32_t bonus = 0;
            if (args.size() != 1 || !parse_i32(args[0], bonus)) {
                std::printf("[ERR] Usage: soul <bonus>\n");
            } else {
                MsgSoulSync msg{};
                msg.slot = static_cast<uint8_t>(
                    peer.role() == Role::Client ? PlayerSlot::Client : PlayerSlot::Host);
                msg.state.alcohol_max_bonus = bonus;
                msg.state.coin_gained_multiplier = 1.0f;
                if (peer.send_message(MsgType::SoulSync, msg)) {
                    std::printf("[TX] Sent SoulSync bonus=%d\n", bonus);
                } else {
                    std::printf("[ERR] Not connected\n");
                }
            }
        } else {
            std::printf("[ERR] Unknown command: %s\n", cmd.c_str());
            print_commands();
        }
        std::fflush(stdout);
    }

    peer.stop();
    return 0;
}
