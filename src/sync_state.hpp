#pragma once

#include "protocol.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace pgmp {

struct DrinkDeckState {
    int32_t turn = 0;
    std::vector<int32_t> deck_drink_ids;
    std::vector<int32_t> discard_drink_ids;

    bool operator==(const DrinkDeckState& other) const;
};

struct BoardState {
    int32_t turn = 0;
    int32_t phase = 0;
    uint8_t glass_count = 0;
    uint8_t reason = 0;
    std::array<GlassSlotEntry, MAX_SYNC_GLASSES> glasses{};

    bool operator==(const BoardState& other) const;
};

struct SkillInventoryState {
    int32_t turn = 0;
    std::vector<int32_t> equipped_skill_ids;
    std::vector<int32_t> equipped_ranks;
    std::vector<int32_t> drink_hand_ids;
    std::vector<int32_t> sealed_skill_ids;
    std::vector<int32_t> face_down_skill_ids;

    bool operator==(const SkillInventoryState& other) const;
};

struct EconomyState {
    int64_t host_balance = 0;
    int64_t client_balance = 0;
    int64_t last_delta = 0;
    uint8_t last_slot = 0; // PlayerSlot
    uint8_t fair_pvp_baseline = 0;
    uint32_t last_reason = 0;
    float coin_gain_mult = 1.0f;
    float coin_used_mult = 1.0f;
    float fam_coin_gain_mult = 1.0f;

    bool operator==(const EconomyState& other) const;
};

struct RuleState {
    int32_t turn = 0;
    int32_t gauge = 0;
    int32_t gauge_max = 0;
    int32_t primary_id = 0;
    int32_t partner_id = 0;
    int32_t last_suggested_id = 0;
    int32_t last_suggested_partner_id = 0;
    int32_t reroll_cost_paid = 0;
    bool is_reroll = false;
    std::vector<int32_t> active_skill_ids;

    bool operator==(const RuleState& other) const;
};

struct DrinkerFullState {
    bool busted = false;
    int32_t alcohol_current = 0;
    int32_t alcohol_previous = 0;
    int32_t alcohol_max = 0;
    float alcohol_percent = 0.0f;
    int32_t level = 0;
    int32_t total_tp = 0;
    int32_t total_alcohol_consumed = 0;
    uint8_t alcohol_state = 0;
    int32_t last_drink_power = 0;
    int32_t lp = 0;
    int32_t max_lp = 0;

    bool operator==(const DrinkerFullState& other) const;
};

struct SoulFullState {
    int32_t alcohol_max_bonus = 0;
    int32_t free_change_count_bonus = 0;
    int32_t hand_limit_bonus = 0;
    int32_t required_alcohol_offset = 0;
    float coin_gained_multiplier = 1.0f;
    std::array<uint8_t, SOUL_RAW_STATE_BYTES> raw_passive_bytes{};
    std::array<uint8_t, SOUL_RAW_STATE_BYTES> raw_round_bytes{};
    std::vector<int32_t> acquired_soul_ids;
    std::vector<int32_t> acquired_soul_counts;
    bool is_reset = false;
    bool fair_pvp_baseline = false;

    bool operator==(const SoulFullState& other) const;
};

struct CanonicalMatchState {
    uint32_t match_id = 0;
    uint32_t revision = 0;
    uint32_t session_seed = 0;
    int32_t round_num = 0;
    int32_t host_alc_max = 0;
    int32_t client_alc_max = 0;
    uint8_t host_goes_first = 0;
    uint8_t coin_flip_host_won = 0;
    uint8_t cool_off_override = 0;
    uint8_t is_recover_coin_flip = 0;
    uint8_t is_reverse_glass_select = 0;
    uint8_t is_finished_1st_cheer = 0;

    DrinkDeckState deck;
    BoardState board;
    SkillInventoryState inventory;
    EconomyState economy;
    RuleState rule;
    DrinkerFullState host_drinker;
    DrinkerFullState client_drinker;
    SoulFullState host_soul;
    SoulFullState client_soul;

    bool operator==(const CanonicalMatchState& other) const;
};

uint64_t compute_state_hash(const CanonicalMatchState& state);
bool validate_hello(const MsgHello& msg);

std::vector<uint8_t> encode_full_snapshot(const CanonicalMatchState& state);
bool decode_full_snapshot(const uint8_t* data, size_t len, CanonicalMatchState& out);

inline bool decode_full_snapshot(const DecodedPacket& pkt, CanonicalMatchState& out) {
    if (pkt.type != MsgType::FullStateSnapshot) return false;
    return decode_full_snapshot(pkt.payload.data(), pkt.payload.size(), out);
}

class EventDeduplicator {
public:
    bool accept(uint32_t match_id, PlayerSlot slot, uint32_t seq);
    bool accept_revision(uint32_t match_id, uint32_t revision);
    bool is_stale(uint32_t match_id, PlayerSlot slot, uint32_t seq) const;
    uint32_t last_seq(uint32_t match_id, PlayerSlot slot) const;
    uint32_t last_revision(uint32_t match_id) const;
    void reset();

private:
    struct SeqTracker {
        uint32_t last = 0;
        bool seen = false;
    };
    struct RevisionTracker {
        uint32_t last = 0;
        bool seen = false;
    };

    std::unordered_map<uint64_t, SeqTracker> last_seq_;
    std::unordered_map<uint32_t, RevisionTracker> last_revision_;
};

} // namespace pgmp
