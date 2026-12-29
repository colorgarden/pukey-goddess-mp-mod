#pragma once

#include "test_support.hpp"

#include "../src/pvp/duel_hash.hpp"
#include "../src/pvp/duel_rng.hpp"
#include "../src/pvp/duel_state.hpp"
#include "../src/pvp/duel_types.hpp"

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>

namespace duel_test {

using namespace pgmp::pvp;

inline std::filesystem::path repo_root() {
    std::filesystem::path source(__FILE__);
    source = std::filesystem::absolute(source).lexically_normal();
    std::filesystem::path root = source.parent_path().parent_path();
    if (!std::filesystem::exists(root / "tools" / "gen_pvp_catalog.py")) {
        root = std::filesystem::current_path();
    }
    return root;
}

inline std::string shell_quote(const std::string& value) {
    std::string out = "'";
    for (char ch : value) {
        if (ch == '\'') {
            out += "'\\''";
        } else {
            out += ch;
        }
    }
    out += "'";
    return out;
}

inline int run_cmd(const std::string& command) {
    return std::system(command.c_str());
}

inline std::string read_text(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return std::string();
    }
    return std::string(std::istreambuf_iterator<char>(stream),
                       std::istreambuf_iterator<char>());
}

inline void write_text(const std::filesystem::path& path, const std::string& text) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream stream(path, std::ios::binary);
    stream.write(text.data(), static_cast<std::streamsize>(text.size()));
}

inline DuelState make_state() {
    DuelState s;
    s.match_id = "duel-0001";
    s.epoch = 3;
    s.revision = 7;
    s.mode = PvpMode::ModeB_ClientFam;
    s.phase = DuelPhase::CardPhaseFirst;
    s.round_number = 2;
    s.first_seat = SeatId::Host;
    s.rng.reseed(42);
    for (int i = 0; i < 4; ++i) {
        s.rng.next_u64(RngStreamId::Coin);
    }
    for (size_t i = 0; i < 2; ++i) {
        SeatState& seat = s.seats[i];
        const SeatId id = static_cast<SeatId>(i);
        const int32_t offset = static_cast<int32_t>(i);
        seat.seat = id;
        seat.name = i == 0 ? "Host" : "Client";
        seat.cap = make_seat_capability(id, s.mode);
        seat.drinker.alcohol_current = 3 + offset;
        seat.drinker.alcohol_previous = 2 + offset;
        seat.drinker.alcohol_max = 10 + offset;
        seat.drinker.total_tp = static_cast<uint8_t>(i);
        seat.drinker.total_alcohol_consumed = 5 + offset;
        seat.drinker.alcohol_state =
            classify_alcohol_state(seat.drinker.alcohol_current, seat.drinker.alcohol_max);
        seat.coins = 100 + offset * 50;
        seat.level = 1;
        seat.xp = 20;
        seat.base_hand_limit = 3;
        seat.initial_hand_count = 2;
        seat.cup_counter = 4;
        seat.unlocked_drink_ids = {10, 20, 30};
        seat.unlocked_card_ids = {1, 2, 3};
        seat.card_ranks = {{1, 2}, {2, 1}};
        seat.hand = {{1001u + static_cast<uint32_t>(i), 1u, 2u, false, false, 0u}};
        seat.discard_card_ids = {3};
        seat.played_cards_this_round = {1};
        seat.active_status_offset = 1;
        seat.glasses_drunk_this_match = 1;
        seat.free_rerolls_used_this_turn = 0;
        seat.rerolls_this_turn = 1;
        seat.locked_card_id_this_turn = 0;
    }
    s.board[0] = GlassState{0, 10, 1, 1, 1, 1, 1, false, 0};
    s.board[1] = GlassState{1, 20, 5, 5, 2, 2, 1, false, 1};
    s.board[2] = GlassState{2, 0, 0, 0, 1, 0, 0, false, 0};
    s.dish_drink_ids = {10, 20, 30};
    s.active_rules = {1, 3};
    s.pending_next_round_rules = {4};
    s.queued_rule_proposals = {6, 8};
    s.active_rule_proposal_seat = SeatId::Client;
    s.active_rule_proposal_id = 6;
    s.coin_gain_mult = 2;
    s.coin_used_mult = 2;
    s.glass_alcohol_mult = 2;
    s.fam_gauge_mult = 1;
    s.trick_tax_cost = 5;
    s.brain_fog_req_bonus = 1;
    s.pending_decision = PendingDecision{77, SeatId::Client, 5, 0x123456789abcdef0ull,
                                         {1, 2}, true};
    s.last_event_id = 99;
    s.paused = false;
    s.outcome = MatchOutcome::Ongoing;
    s.glass_commit_seat0 = 1;
    s.glass_commit_seat1 = -1;
    return s;
}

inline void expect_invalid(const DuelState& state, const char* label) {
    std::string err;
    if (validate_invariants(state, &err) || err.empty()) {
        throw pgmp_test::AssertionFailure(std::string("expected invalid state: ") + label);
    }
}

inline void expect_hash_change(const DuelState& base,
                               uint64_t base_hash,
                               const char* label,
                               const std::function<void(DuelState&)>& mutate) {
    DuelState changed = base;
    mutate(changed);
    if (compute_duel_hash(changed) == base_hash) {
        throw pgmp_test::AssertionFailure(std::string("hash unchanged for field: ") + label);
    }
}

} // namespace duel_test
