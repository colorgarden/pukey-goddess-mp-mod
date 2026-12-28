#include "sync_state.hpp"

#include <cstring>

namespace pgmp {

namespace {

uint32_t float_bits(float v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    return bits;
}

bool floats_equal(float a, float b) {
    return float_bits(a) == float_bits(b);
}

bool glass_equal(const GlassSlotEntry& a, const GlassSlotEntry& b) {
    return a.drink_id == b.drink_id &&
           a.alcohol == b.alcohol &&
           floats_equal(a.multiplier, b.multiplier) &&
           a.flags == b.flags &&
           std::memcmp(a.reserved, b.reserved, sizeof(a.reserved)) == 0;
}

uint64_t slot_key(uint32_t match_id, PlayerSlot slot) {
    return (static_cast<uint64_t>(match_id) << 8) |
           static_cast<uint64_t>(static_cast<uint8_t>(slot));
}

} // namespace

bool DrinkDeckState::operator==(const DrinkDeckState& other) const {
    return turn == other.turn &&
           deck_drink_ids == other.deck_drink_ids &&
           discard_drink_ids == other.discard_drink_ids;
}

bool BoardState::operator==(const BoardState& other) const {
    if (turn != other.turn || phase != other.phase ||
        glass_count != other.glass_count || reason != other.reason) {
        return false;
    }
    for (size_t i = 0; i < glasses.size(); ++i) {
        if (!glass_equal(glasses[i], other.glasses[i])) return false;
    }
    return true;
}

bool SkillInventoryState::operator==(const SkillInventoryState& other) const {
    return turn == other.turn &&
           equipped_skill_ids == other.equipped_skill_ids &&
           equipped_ranks == other.equipped_ranks &&
           drink_hand_ids == other.drink_hand_ids &&
           sealed_skill_ids == other.sealed_skill_ids &&
           face_down_skill_ids == other.face_down_skill_ids;
}

bool EconomyState::operator==(const EconomyState& other) const {
    return host_balance == other.host_balance &&
           client_balance == other.client_balance &&
           last_delta == other.last_delta &&
           last_slot == other.last_slot &&
           fair_pvp_baseline == other.fair_pvp_baseline &&
           last_reason == other.last_reason &&
           floats_equal(coin_gain_mult, other.coin_gain_mult) &&
           floats_equal(coin_used_mult, other.coin_used_mult) &&
           floats_equal(fam_coin_gain_mult, other.fam_coin_gain_mult);
}

bool RuleState::operator==(const RuleState& other) const {
    return turn == other.turn &&
           gauge == other.gauge &&
           gauge_max == other.gauge_max &&
           primary_id == other.primary_id &&
           partner_id == other.partner_id &&
           last_suggested_id == other.last_suggested_id &&
           last_suggested_partner_id == other.last_suggested_partner_id &&
           reroll_cost_paid == other.reroll_cost_paid &&
           is_reroll == other.is_reroll &&
           active_skill_ids == other.active_skill_ids;
}

bool DrinkerFullState::operator==(const DrinkerFullState& other) const {
    return busted == other.busted &&
           alcohol_current == other.alcohol_current &&
           alcohol_previous == other.alcohol_previous &&
           alcohol_max == other.alcohol_max &&
           floats_equal(alcohol_percent, other.alcohol_percent) &&
           level == other.level &&
           total_tp == other.total_tp &&
           total_alcohol_consumed == other.total_alcohol_consumed &&
           alcohol_state == other.alcohol_state &&
           last_drink_power == other.last_drink_power &&
           lp == other.lp &&
           max_lp == other.max_lp;
}

bool SoulFullState::operator==(const SoulFullState& other) const {
    return alcohol_max_bonus == other.alcohol_max_bonus &&
           free_change_count_bonus == other.free_change_count_bonus &&
           hand_limit_bonus == other.hand_limit_bonus &&
           required_alcohol_offset == other.required_alcohol_offset &&
           floats_equal(coin_gained_multiplier, other.coin_gained_multiplier) &&
           raw_passive_bytes == other.raw_passive_bytes &&
           raw_round_bytes == other.raw_round_bytes &&
           acquired_soul_ids == other.acquired_soul_ids &&
           acquired_soul_counts == other.acquired_soul_counts &&
           is_reset == other.is_reset &&
           fair_pvp_baseline == other.fair_pvp_baseline;
}

bool CanonicalMatchState::operator==(const CanonicalMatchState& other) const {
    return match_id == other.match_id &&
           revision == other.revision &&
           session_seed == other.session_seed &&
           round_num == other.round_num &&
           host_alc_max == other.host_alc_max &&
           client_alc_max == other.client_alc_max &&
           host_goes_first == other.host_goes_first &&
           coin_flip_host_won == other.coin_flip_host_won &&
           cool_off_override == other.cool_off_override &&
           is_recover_coin_flip == other.is_recover_coin_flip &&
           is_reverse_glass_select == other.is_reverse_glass_select &&
           is_finished_1st_cheer == other.is_finished_1st_cheer &&
           deck == other.deck &&
           board == other.board &&
           inventory == other.inventory &&
           economy == other.economy &&
           rule == other.rule &&
           host_drinker == other.host_drinker &&
           client_drinker == other.client_drinker &&
           host_soul == other.host_soul &&
           client_soul == other.client_soul;
}

uint64_t compute_state_hash(const CanonicalMatchState& state) {
    const std::vector<uint8_t> encoded = encode_full_snapshot(state);
    uint64_t hash = 14695981039346656037ull;
    for (uint8_t byte : encoded) {
        hash ^= static_cast<uint64_t>(byte);
        hash *= 1099511628211ull;
    }
    return hash;
}

bool validate_hello(const MsgHello& msg) {
    return msg.protocol_version == PROTOCOL_VERSION &&
           msg.game_build == GAME_BUILD_SIGNATURE;
}

bool EventDeduplicator::accept(uint32_t match_id, PlayerSlot slot, uint32_t seq) {
    const uint64_t key = slot_key(match_id, slot);
    auto it = last_seq_.find(key);
    if (it != last_seq_.end() && it->second.seen && seq <= it->second.last) {
        return false;
    }
    SeqTracker& tracker = last_seq_[key];
    tracker.last = seq;
    tracker.seen = true;
    return true;
}

bool EventDeduplicator::accept_revision(uint32_t match_id, uint32_t revision) {
    auto it = last_revision_.find(match_id);
    if (it != last_revision_.end() && it->second.seen && revision <= it->second.last) {
        return false;
    }
    RevisionTracker& tracker = last_revision_[match_id];
    tracker.last = revision;
    tracker.seen = true;
    return true;
}

bool EventDeduplicator::is_stale(uint32_t match_id, PlayerSlot slot, uint32_t seq) const {
    const uint64_t key = slot_key(match_id, slot);
    auto it = last_seq_.find(key);
    return it != last_seq_.end() && it->second.seen && seq <= it->second.last;
}

uint32_t EventDeduplicator::last_seq(uint32_t match_id, PlayerSlot slot) const {
    const uint64_t key = slot_key(match_id, slot);
    auto it = last_seq_.find(key);
    return (it != last_seq_.end() && it->second.seen) ? it->second.last : 0u;
}

uint32_t EventDeduplicator::last_revision(uint32_t match_id) const {
    auto it = last_revision_.find(match_id);
    return (it != last_revision_.end() && it->second.seen) ? it->second.last : 0u;
}

void EventDeduplicator::reset() {
    last_seq_.clear();
    last_revision_.clear();
}

} // namespace pgmp
