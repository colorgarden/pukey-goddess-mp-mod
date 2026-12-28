// allow: SIZE_OK — explicit PGMP v2 wire codecs for all message types and full snapshot
#include "protocol.hpp"
#include "sync_state.hpp"

#include <cstddef>

namespace pgmp {

namespace {

constexpr uint32_t kMaxListItems = 4096u;

void write_i32_list(ByteWriter& w, const std::vector<int32_t>& items) {
    w.write_u32(static_cast<uint32_t>(items.size()));
    for (int32_t item : items) {
        w.write_i32(item);
    }
}

bool read_i32_list(ByteReader& r, std::vector<int32_t>& out) {
    uint32_t count = 0;
    if (!r.read_u32(count)) return false;
    if (count > kMaxListItems) return false;
    if (count > r.remaining() / 4u) return false;
    out.clear();
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        int32_t item = 0;
        if (!r.read_i32(item)) return false;
        out.push_back(item);
    }
    return true;
}

void write_glass_slots(ByteWriter& w, const GlassSlotEntry* glasses) {
    for (uint32_t i = 0; i < MAX_SYNC_GLASSES; ++i) {
        const GlassSlotEntry& g = glasses[i];
        w.write_i32(g.drink_id);
        w.write_i32(g.alcohol);
        w.write_f32(g.multiplier);
        w.write_u8(g.flags);
        w.write_bytes(g.reserved, sizeof(g.reserved));
    }
}

bool read_glass_slots(ByteReader& r, GlassSlotEntry* glasses) {
    for (uint32_t i = 0; i < MAX_SYNC_GLASSES; ++i) {
        GlassSlotEntry g{};
        int32_t drink_id = 0;
        int32_t alcohol = 0;
        float multiplier = 0.0f;
        uint8_t flags = 0;
        if (!r.read_i32(drink_id)) return false;
        if (!r.read_i32(alcohol)) return false;
        if (!r.read_f32(multiplier)) return false;
        if (!r.read_u8(flags)) return false;
        if (!r.read_bytes(g.reserved, sizeof(g.reserved))) return false;
        g.drink_id = drink_id;
        g.alcohol = alcohol;
        g.multiplier = multiplier;
        g.flags = flags;
        glasses[i] = g;
    }
    return true;
}

void write_drinker_state(ByteWriter& w, const DrinkerState& d) {
    w.write_u8(d.busted);
    w.write_u8(d.alcohol_state);
    w.write_bytes(d.reserved, sizeof(d.reserved));
    w.write_i32(d.alcohol_current);
    w.write_i32(d.alcohol_previous);
    w.write_i32(d.alcohol_max);
    w.write_f32(d.alcohol_percent);
    w.write_i32(d.level);
    w.write_i32(d.total_tp);
    w.write_i32(d.total_alcohol_consumed);
    w.write_i32(d.last_drink_power);
    w.write_i32(d.lp);
    w.write_i32(d.max_lp);
}

bool read_drinker_state(ByteReader& r, DrinkerState& d) {
    if (!r.read_u8(d.busted)) return false;
    if (!r.read_u8(d.alcohol_state)) return false;
    if (!r.read_bytes(d.reserved, sizeof(d.reserved))) return false;
    if (!r.read_i32(d.alcohol_current)) return false;
    if (!r.read_i32(d.alcohol_previous)) return false;
    if (!r.read_i32(d.alcohol_max)) return false;
    if (!r.read_f32(d.alcohol_percent)) return false;
    if (!r.read_i32(d.level)) return false;
    if (!r.read_i32(d.total_tp)) return false;
    if (!r.read_i32(d.total_alcohol_consumed)) return false;
    if (!r.read_i32(d.last_drink_power)) return false;
    if (!r.read_i32(d.lp)) return false;
    if (!r.read_i32(d.max_lp)) return false;
    return true;
}

void write_soul_totals(ByteWriter& w, const SoulModifierTotalsState& s) {
    w.write_i32(s.alcohol_max_bonus);
    w.write_i32(s.free_change_count_bonus);
    w.write_i32(s.hand_limit_bonus);
    w.write_i32(s.required_alcohol_offset);
    w.write_f32(s.coin_gained_multiplier);
    w.write_bytes(s.raw_passive_bytes, sizeof(s.raw_passive_bytes));
    w.write_bytes(s.raw_round_bytes, sizeof(s.raw_round_bytes));
    write_i32_list(w, s.acquired_soul_ids);
    write_i32_list(w, s.acquired_soul_counts);
    w.write_u8(s.is_reset);
    w.write_u8(s.fair_pvp_baseline);
    w.write_bytes(s.reserved, sizeof(s.reserved));
}

bool read_soul_totals(ByteReader& r, SoulModifierTotalsState& s) {
    if (!r.read_i32(s.alcohol_max_bonus)) return false;
    if (!r.read_i32(s.free_change_count_bonus)) return false;
    if (!r.read_i32(s.hand_limit_bonus)) return false;
    if (!r.read_i32(s.required_alcohol_offset)) return false;
    if (!r.read_f32(s.coin_gained_multiplier)) return false;
    if (!r.read_bytes(s.raw_passive_bytes, sizeof(s.raw_passive_bytes))) return false;
    if (!r.read_bytes(s.raw_round_bytes, sizeof(s.raw_round_bytes))) return false;
    if (!read_i32_list(r, s.acquired_soul_ids)) return false;
    if (!read_i32_list(r, s.acquired_soul_counts)) return false;
    if (!r.read_u8(s.is_reset)) return false;
    if (!r.read_u8(s.fair_pvp_baseline)) return false;
    if (!r.read_bytes(s.reserved, sizeof(s.reserved))) return false;
    return true;
}

void write_drinker_full(ByteWriter& w, const DrinkerFullState& d) {
    w.write_bool(d.busted);
    w.write_u8(d.alcohol_state);
    w.write_i32(d.alcohol_current);
    w.write_i32(d.alcohol_previous);
    w.write_i32(d.alcohol_max);
    w.write_f32(d.alcohol_percent);
    w.write_i32(d.level);
    w.write_i32(d.total_tp);
    w.write_i32(d.total_alcohol_consumed);
    w.write_i32(d.last_drink_power);
    w.write_i32(d.lp);
    w.write_i32(d.max_lp);
}

bool read_drinker_full(ByteReader& r, DrinkerFullState& d) {
    if (!r.read_bool(d.busted)) return false;
    if (!r.read_u8(d.alcohol_state)) return false;
    if (!r.read_i32(d.alcohol_current)) return false;
    if (!r.read_i32(d.alcohol_previous)) return false;
    if (!r.read_i32(d.alcohol_max)) return false;
    if (!r.read_f32(d.alcohol_percent)) return false;
    if (!r.read_i32(d.level)) return false;
    if (!r.read_i32(d.total_tp)) return false;
    if (!r.read_i32(d.total_alcohol_consumed)) return false;
    if (!r.read_i32(d.last_drink_power)) return false;
    if (!r.read_i32(d.lp)) return false;
    if (!r.read_i32(d.max_lp)) return false;
    return true;
}

void write_soul_full(ByteWriter& w, const SoulFullState& s) {
    w.write_i32(s.alcohol_max_bonus);
    w.write_i32(s.free_change_count_bonus);
    w.write_i32(s.hand_limit_bonus);
    w.write_i32(s.required_alcohol_offset);
    w.write_f32(s.coin_gained_multiplier);
    w.write_bytes(s.raw_passive_bytes.data(), s.raw_passive_bytes.size());
    w.write_bytes(s.raw_round_bytes.data(), s.raw_round_bytes.size());
    write_i32_list(w, s.acquired_soul_ids);
    write_i32_list(w, s.acquired_soul_counts);
    w.write_bool(s.is_reset);
    w.write_bool(s.fair_pvp_baseline);
}

bool read_soul_full(ByteReader& r, SoulFullState& s) {
    if (!r.read_i32(s.alcohol_max_bonus)) return false;
    if (!r.read_i32(s.free_change_count_bonus)) return false;
    if (!r.read_i32(s.hand_limit_bonus)) return false;
    if (!r.read_i32(s.required_alcohol_offset)) return false;
    if (!r.read_f32(s.coin_gained_multiplier)) return false;
    if (!r.read_bytes(s.raw_passive_bytes.data(), s.raw_passive_bytes.size())) return false;
    if (!r.read_bytes(s.raw_round_bytes.data(), s.raw_round_bytes.size())) return false;
    if (!read_i32_list(r, s.acquired_soul_ids)) return false;
    if (!read_i32_list(r, s.acquired_soul_counts)) return false;
    if (!r.read_bool(s.is_reset)) return false;
    if (!r.read_bool(s.fair_pvp_baseline)) return false;
    return true;
}

} // namespace

std::vector<uint8_t> encode_payload(const MsgHello& msg) {
    ByteWriter w;
    w.write_u16(msg.protocol_version);
    w.write_u8(msg.role);
    w.write_u8(msg.reserved);
    w.write_u32(msg.game_build);
    w.write_bytes(msg.player_name, sizeof(msg.player_name));
    return w.take();
}

bool decode_payload(const uint8_t* data, size_t len, MsgHello& out) {
    ByteReader r(data, len);
    MsgHello tmp{};
    if (!r.read_u16(tmp.protocol_version)) return false;
    if (!r.read_u8(tmp.role)) return false;
    if (!r.read_u8(tmp.reserved)) return false;
    if (!r.read_u32(tmp.game_build)) return false;
    if (!r.read_bytes(tmp.player_name, sizeof(tmp.player_name))) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const MsgHelloAck& msg) {
    ByteWriter w;
    w.write_u8(msg.accepted);
    w.write_u8(msg.peer_role);
    w.write_u16(msg.reserved);
    w.write_u32(msg.session_seed);
    w.write_bytes(msg.peer_name, sizeof(msg.peer_name));
    return w.take();
}

bool decode_payload(const uint8_t* data, size_t len, MsgHelloAck& out) {
    ByteReader r(data, len);
    MsgHelloAck tmp{};
    if (!r.read_u8(tmp.accepted)) return false;
    if (!r.read_u8(tmp.peer_role)) return false;
    if (!r.read_u16(tmp.reserved)) return false;
    if (!r.read_u32(tmp.session_seed)) return false;
    if (!r.read_bytes(tmp.peer_name, sizeof(tmp.peer_name))) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const MsgPingPong& msg) {
    ByteWriter w;
    w.write_u64(msg.timestamp_ms);
    return w.take();
}

bool decode_payload(const uint8_t* data, size_t len, MsgPingPong& out) {
    ByteReader r(data, len);
    MsgPingPong tmp{};
    if (!r.read_u64(tmp.timestamp_ms)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const MsgDisconnect& msg) {
    ByteWriter w;
    w.write_u32(msg.reason);
    return w.take();
}

bool decode_payload(const uint8_t* data, size_t len, MsgDisconnect& out) {
    ByteReader r(data, len);
    MsgDisconnect tmp{};
    if (!r.read_u32(tmp.reason)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const MsgChat& msg) {
    ByteWriter w;
    w.write_bytes(msg.text, sizeof(msg.text));
    return w.take();
}

bool decode_payload(const uint8_t* data, size_t len, MsgChat& out) {
    ByteReader r(data, len);
    MsgChat tmp{};
    if (!r.read_bytes(tmp.text, sizeof(tmp.text))) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const MsgMatchStart& msg) {
    ByteWriter w;
    w.write_u32(msg.match_id);
    w.write_u32(msg.session_seed);
    w.write_i32(msg.round_num);
    w.write_i32(msg.host_alc_max);
    w.write_i32(msg.client_alc_max);
    w.write_u8(msg.host_goes_first);
    w.write_bytes(msg.reserved, sizeof(msg.reserved));
    return w.take();
}

bool decode_payload(const uint8_t* data, size_t len, MsgMatchStart& out) {
    ByteReader r(data, len);
    MsgMatchStart tmp{};
    if (!r.read_u32(tmp.match_id)) return false;
    if (!r.read_u32(tmp.session_seed)) return false;
    if (!r.read_i32(tmp.round_num)) return false;
    if (!r.read_i32(tmp.host_alc_max)) return false;
    if (!r.read_i32(tmp.client_alc_max)) return false;
    if (!r.read_u8(tmp.host_goes_first)) return false;
    if (!r.read_bytes(tmp.reserved, sizeof(tmp.reserved))) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const MsgResyncRequest& msg) {
    ByteWriter w;
    w.write_u32(msg.match_id);
    w.write_u32(msg.current_revision);
    w.write_u32(msg.reason);
    return w.take();
}

bool decode_payload(const uint8_t* data, size_t len, MsgResyncRequest& out) {
    ByteReader r(data, len);
    MsgResyncRequest tmp{};
    if (!r.read_u32(tmp.match_id)) return false;
    if (!r.read_u32(tmp.current_revision)) return false;
    if (!r.read_u32(tmp.reason)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const MsgDeckSync& msg) {
    ByteWriter w;
    w.write_i32(msg.turn);
    write_i32_list(w, msg.deck_drink_ids);
    write_i32_list(w, msg.discard_drink_ids);
    return w.take();
}

bool decode_payload(const uint8_t* data, size_t len, MsgDeckSync& out) {
    ByteReader r(data, len);
    MsgDeckSync tmp{};
    if (!r.read_i32(tmp.turn)) return false;
    if (!read_i32_list(r, tmp.deck_drink_ids)) return false;
    if (!read_i32_list(r, tmp.discard_drink_ids)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const MsgBoardSync& msg) {
    ByteWriter w;
    w.write_i32(msg.turn);
    w.write_i32(msg.phase);
    w.write_u8(msg.glass_count);
    w.write_u8(msg.reason);
    w.write_bytes(msg.reserved, sizeof(msg.reserved));
    write_glass_slots(w, msg.glasses);
    return w.take();
}

bool decode_payload(const uint8_t* data, size_t len, MsgBoardSync& out) {
    ByteReader r(data, len);
    MsgBoardSync tmp{};
    if (!r.read_i32(tmp.turn)) return false;
    if (!r.read_i32(tmp.phase)) return false;
    if (!r.read_u8(tmp.glass_count)) return false;
    if (!r.read_u8(tmp.reason)) return false;
    if (!r.read_bytes(tmp.reserved, sizeof(tmp.reserved))) return false;
    if (!read_glass_slots(r, tmp.glasses)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const MsgCoinFlip& msg) {
    ByteWriter w;
    w.write_i32(msg.turn);
    w.write_u8(msg.host_won_coin);
    w.write_bytes(msg.reserved, sizeof(msg.reserved));
    return w.take();
}

bool decode_payload(const uint8_t* data, size_t len, MsgCoinFlip& out) {
    ByteReader r(data, len);
    MsgCoinFlip tmp{};
    if (!r.read_i32(tmp.turn)) return false;
    if (!r.read_u8(tmp.host_won_coin)) return false;
    if (!r.read_bytes(tmp.reserved, sizeof(tmp.reserved))) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const MsgGlassSelect& msg) {
    ByteWriter w;
    w.write_i32(msg.turn);
    w.write_i32(msg.glass_index);
    w.write_i32(msg.drink_id);
    w.write_i32(msg.seq_in_turn);
    return w.take();
}

bool decode_payload(const uint8_t* data, size_t len, MsgGlassSelect& out) {
    ByteReader r(data, len);
    MsgGlassSelect tmp{};
    if (!r.read_i32(tmp.turn)) return false;
    if (!r.read_i32(tmp.glass_index)) return false;
    if (!r.read_i32(tmp.drink_id)) return false;
    if (!r.read_i32(tmp.seq_in_turn)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const MsgDrinkPlayed& msg) {
    ByteWriter w;
    w.write_i32(msg.turn);
    w.write_i32(msg.drink_id);
    return w.take();
}

bool decode_payload(const uint8_t* data, size_t len, MsgDrinkPlayed& out) {
    ByteReader r(data, len);
    MsgDrinkPlayed tmp{};
    if (!r.read_i32(tmp.turn)) return false;
    if (!r.read_i32(tmp.drink_id)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const MsgTrickUsed& msg) {
    ByteWriter w;
    w.write_i32(msg.turn);
    w.write_i32(msg.skill_item_id);
    w.write_i32(msg.target_glass_index);
    return w.take();
}

bool decode_payload(const uint8_t* data, size_t len, MsgTrickUsed& out) {
    ByteReader r(data, len);
    MsgTrickUsed tmp{};
    if (!r.read_i32(tmp.turn)) return false;
    if (!r.read_i32(tmp.skill_item_id)) return false;
    if (!r.read_i32(tmp.target_glass_index)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const MsgTrickCanceled& msg) {
    ByteWriter w;
    w.write_i32(msg.turn);
    w.write_i32(msg.skill_item_id);
    w.write_u32(msg.reason);
    return w.take();
}

bool decode_payload(const uint8_t* data, size_t len, MsgTrickCanceled& out) {
    ByteReader r(data, len);
    MsgTrickCanceled tmp{};
    if (!r.read_i32(tmp.turn)) return false;
    if (!r.read_i32(tmp.skill_item_id)) return false;
    if (!r.read_u32(tmp.reason)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const MsgFamSkillSync& msg) {
    ByteWriter w;
    w.write_i32(msg.turn);
    w.write_i32(msg.fam_skill_id);
    return w.take();
}

bool decode_payload(const uint8_t* data, size_t len, MsgFamSkillSync& out) {
    ByteReader r(data, len);
    MsgFamSkillSync tmp{};
    if (!r.read_i32(tmp.turn)) return false;
    if (!r.read_i32(tmp.fam_skill_id)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const MsgStatusSync& msg) {
    ByteWriter w;
    w.write_i32(msg.turn);
    w.write_i32(msg.sender_alcohol);
    w.write_i32(msg.sender_alcohol_max);
    w.write_i32(msg.sender_tp);
    w.write_i32(msg.opp_alcohol);
    w.write_i32(msg.opp_alcohol_max);
    w.write_u8(msg.sender_busted);
    w.write_u8(msg.opp_busted);
    w.write_bytes(msg.reserved, sizeof(msg.reserved));
    return w.take();
}

bool decode_payload(const uint8_t* data, size_t len, MsgStatusSync& out) {
    ByteReader r(data, len);
    MsgStatusSync tmp{};
    if (!r.read_i32(tmp.turn)) return false;
    if (!r.read_i32(tmp.sender_alcohol)) return false;
    if (!r.read_i32(tmp.sender_alcohol_max)) return false;
    if (!r.read_i32(tmp.sender_tp)) return false;
    if (!r.read_i32(tmp.opp_alcohol)) return false;
    if (!r.read_i32(tmp.opp_alcohol_max)) return false;
    if (!r.read_u8(tmp.sender_busted)) return false;
    if (!r.read_u8(tmp.opp_busted)) return false;
    if (!r.read_bytes(tmp.reserved, sizeof(tmp.reserved))) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const MsgDeckMutation& msg) {
    ByteWriter w;
    w.write_i32(msg.turn);
    w.write_i32(msg.drink_id);
    w.write_u8(msg.is_bless);
    w.write_bytes(msg.reserved, sizeof(msg.reserved));
    return w.take();
}

bool decode_payload(const uint8_t* data, size_t len, MsgDeckMutation& out) {
    ByteReader r(data, len);
    MsgDeckMutation tmp{};
    if (!r.read_i32(tmp.turn)) return false;
    if (!r.read_i32(tmp.drink_id)) return false;
    if (!r.read_u8(tmp.is_bless)) return false;
    if (!r.read_bytes(tmp.reserved, sizeof(tmp.reserved))) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const MsgCardInventorySync& msg) {
    ByteWriter w;
    w.write_i32(msg.turn);
    write_i32_list(w, msg.equipped_skill_ids);
    write_i32_list(w, msg.equipped_ranks);
    write_i32_list(w, msg.drink_hand_ids);
    return w.take();
}

bool decode_payload(const uint8_t* data, size_t len, MsgCardInventorySync& out) {
    ByteReader r(data, len);
    MsgCardInventorySync tmp{};
    if (!r.read_i32(tmp.turn)) return false;
    if (!read_i32_list(r, tmp.equipped_skill_ids)) return false;
    if (!read_i32_list(r, tmp.equipped_ranks)) return false;
    if (!read_i32_list(r, tmp.drink_hand_ids)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const MsgCardStateSync& msg) {
    ByteWriter w;
    w.write_i32(msg.turn);
    write_i32_list(w, msg.sealed_skill_ids);
    write_i32_list(w, msg.face_down_skill_ids);
    return w.take();
}

bool decode_payload(const uint8_t* data, size_t len, MsgCardStateSync& out) {
    ByteReader r(data, len);
    MsgCardStateSync tmp{};
    if (!r.read_i32(tmp.turn)) return false;
    if (!read_i32_list(r, tmp.sealed_skill_ids)) return false;
    if (!read_i32_list(r, tmp.face_down_skill_ids)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const MsgCoinSync& msg) {
    ByteWriter w;
    w.write_u8(msg.slot);
    w.write_u8(msg.fair_pvp_baseline);
    w.write_bytes(msg.reserved, sizeof(msg.reserved));
    w.write_i64(msg.balance);
    w.write_i64(msg.delta);
    w.write_u32(msg.reason);
    w.write_f32(msg.coin_gain_mult);
    w.write_f32(msg.coin_used_mult);
    w.write_f32(msg.fam_coin_gain_mult);
    return w.take();
}

bool decode_payload(const uint8_t* data, size_t len, MsgCoinSync& out) {
    ByteReader r(data, len);
    MsgCoinSync tmp{};
    if (!r.read_u8(tmp.slot)) return false;
    if (!r.read_u8(tmp.fair_pvp_baseline)) return false;
    if (!r.read_bytes(tmp.reserved, sizeof(tmp.reserved))) return false;
    if (!r.read_i64(tmp.balance)) return false;
    if (!r.read_i64(tmp.delta)) return false;
    if (!r.read_u32(tmp.reason)) return false;
    if (!r.read_f32(tmp.coin_gain_mult)) return false;
    if (!r.read_f32(tmp.coin_used_mult)) return false;
    if (!r.read_f32(tmp.fam_coin_gain_mult)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const MsgRuleStateSync& msg) {
    ByteWriter w;
    w.write_i32(msg.turn);
    w.write_i32(msg.gauge);
    w.write_i32(msg.gauge_max);
    w.write_i32(msg.primary_id);
    w.write_i32(msg.partner_id);
    w.write_i32(msg.last_suggested_id);
    w.write_i32(msg.last_suggested_partner_id);
    w.write_i32(msg.reroll_cost_paid);
    w.write_u8(msg.is_reroll);
    w.write_bytes(msg.reserved, sizeof(msg.reserved));
    write_i32_list(w, msg.active_skill_ids);
    return w.take();
}

bool decode_payload(const uint8_t* data, size_t len, MsgRuleStateSync& out) {
    ByteReader r(data, len);
    MsgRuleStateSync tmp{};
    if (!r.read_i32(tmp.turn)) return false;
    if (!r.read_i32(tmp.gauge)) return false;
    if (!r.read_i32(tmp.gauge_max)) return false;
    if (!r.read_i32(tmp.primary_id)) return false;
    if (!r.read_i32(tmp.partner_id)) return false;
    if (!r.read_i32(tmp.last_suggested_id)) return false;
    if (!r.read_i32(tmp.last_suggested_partner_id)) return false;
    if (!r.read_i32(tmp.reroll_cost_paid)) return false;
    if (!r.read_u8(tmp.is_reroll)) return false;
    if (!r.read_bytes(tmp.reserved, sizeof(tmp.reserved))) return false;
    if (!read_i32_list(r, tmp.active_skill_ids)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const MsgAlcoholFullSync& msg) {
    ByteWriter w;
    w.write_i32(msg.turn);
    w.write_u8(msg.slot);
    w.write_u8(msg.cool_off_override);
    w.write_u8(msg.is_recover_coin_flip);
    w.write_u8(msg.is_reverse_glass_select);
    w.write_u8(msg.is_finished_1st_cheer);
    w.write_bytes(msg.reserved, sizeof(msg.reserved));
    write_drinker_state(w, msg.drinker);
    return w.take();
}

bool decode_payload(const uint8_t* data, size_t len, MsgAlcoholFullSync& out) {
    ByteReader r(data, len);
    MsgAlcoholFullSync tmp{};
    if (!r.read_i32(tmp.turn)) return false;
    if (!r.read_u8(tmp.slot)) return false;
    if (!r.read_u8(tmp.cool_off_override)) return false;
    if (!r.read_u8(tmp.is_recover_coin_flip)) return false;
    if (!r.read_u8(tmp.is_reverse_glass_select)) return false;
    if (!r.read_u8(tmp.is_finished_1st_cheer)) return false;
    if (!r.read_bytes(tmp.reserved, sizeof(tmp.reserved))) return false;
    if (!read_drinker_state(r, tmp.drinker)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_payload(const MsgSoulSync& msg) {
    ByteWriter w;
    w.write_u8(msg.slot);
    w.write_bytes(msg.reserved, sizeof(msg.reserved));
    write_soul_totals(w, msg.state);
    return w.take();
}

bool decode_payload(const uint8_t* data, size_t len, MsgSoulSync& out) {
    ByteReader r(data, len);
    MsgSoulSync tmp{};
    if (!r.read_u8(tmp.slot)) return false;
    if (!r.read_bytes(tmp.reserved, sizeof(tmp.reserved))) return false;
    if (!read_soul_totals(r, tmp.state)) return false;
    if (r.remaining() != 0) return false;
    out = tmp;
    return true;
}

std::vector<uint8_t> encode_full_snapshot(const CanonicalMatchState& s) {
    ByteWriter w;
    w.write_u32(s.match_id);
    w.write_u32(s.revision);
    w.write_u32(s.session_seed);
    w.write_i32(s.round_num);
    w.write_i32(s.host_alc_max);
    w.write_i32(s.client_alc_max);
    w.write_u8(s.host_goes_first);
    w.write_u8(s.coin_flip_host_won);
    w.write_u8(s.cool_off_override);
    w.write_u8(s.is_recover_coin_flip);
    w.write_u8(s.is_reverse_glass_select);
    w.write_u8(s.is_finished_1st_cheer);

    w.write_i32(s.deck.turn);
    write_i32_list(w, s.deck.deck_drink_ids);
    write_i32_list(w, s.deck.discard_drink_ids);

    w.write_i32(s.board.turn);
    w.write_i32(s.board.phase);
    w.write_u8(s.board.glass_count);
    w.write_u8(s.board.reason);
    write_glass_slots(w, s.board.glasses.data());

    w.write_i32(s.inventory.turn);
    write_i32_list(w, s.inventory.equipped_skill_ids);
    write_i32_list(w, s.inventory.equipped_ranks);
    write_i32_list(w, s.inventory.drink_hand_ids);
    write_i32_list(w, s.inventory.sealed_skill_ids);
    write_i32_list(w, s.inventory.face_down_skill_ids);

    w.write_u8(s.economy.last_slot);
    w.write_u8(s.economy.fair_pvp_baseline);
    w.write_u16(0);
    w.write_i64(s.economy.host_balance);
    w.write_i64(s.economy.client_balance);
    w.write_i64(s.economy.last_delta);
    w.write_u32(s.economy.last_reason);
    w.write_f32(s.economy.coin_gain_mult);
    w.write_f32(s.economy.coin_used_mult);
    w.write_f32(s.economy.fam_coin_gain_mult);

    w.write_i32(s.rule.turn);
    w.write_i32(s.rule.gauge);
    w.write_i32(s.rule.gauge_max);
    w.write_i32(s.rule.primary_id);
    w.write_i32(s.rule.partner_id);
    w.write_i32(s.rule.last_suggested_id);
    w.write_i32(s.rule.last_suggested_partner_id);
    w.write_i32(s.rule.reroll_cost_paid);
    w.write_u8(s.rule.is_reroll ? 1u : 0u);
    w.write_u8(0);
    w.write_u8(0);
    w.write_u8(0);
    write_i32_list(w, s.rule.active_skill_ids);

    write_drinker_full(w, s.host_drinker);
    write_drinker_full(w, s.client_drinker);

    write_soul_full(w, s.host_soul);
    write_soul_full(w, s.client_soul);
    return w.take();
}

bool decode_full_snapshot(const uint8_t* data, size_t len, CanonicalMatchState& out) {
    ByteReader r(data, len);
    CanonicalMatchState s{};
    if (!r.read_u32(s.match_id)) return false;
    if (!r.read_u32(s.revision)) return false;
    if (!r.read_u32(s.session_seed)) return false;
    if (!r.read_i32(s.round_num)) return false;
    if (!r.read_i32(s.host_alc_max)) return false;
    if (!r.read_i32(s.client_alc_max)) return false;
    if (!r.read_u8(s.host_goes_first)) return false;
    if (!r.read_u8(s.coin_flip_host_won)) return false;
    if (!r.read_u8(s.cool_off_override)) return false;
    if (!r.read_u8(s.is_recover_coin_flip)) return false;
    if (!r.read_u8(s.is_reverse_glass_select)) return false;
    if (!r.read_u8(s.is_finished_1st_cheer)) return false;

    if (!r.read_i32(s.deck.turn)) return false;
    if (!read_i32_list(r, s.deck.deck_drink_ids)) return false;
    if (!read_i32_list(r, s.deck.discard_drink_ids)) return false;

    if (!r.read_i32(s.board.turn)) return false;
    if (!r.read_i32(s.board.phase)) return false;
    if (!r.read_u8(s.board.glass_count)) return false;
    if (!r.read_u8(s.board.reason)) return false;
    if (!read_glass_slots(r, s.board.glasses.data())) return false;

    if (!r.read_i32(s.inventory.turn)) return false;
    if (!read_i32_list(r, s.inventory.equipped_skill_ids)) return false;
    if (!read_i32_list(r, s.inventory.equipped_ranks)) return false;
    if (!read_i32_list(r, s.inventory.drink_hand_ids)) return false;
    if (!read_i32_list(r, s.inventory.sealed_skill_ids)) return false;
    if (!read_i32_list(r, s.inventory.face_down_skill_ids)) return false;

    if (!r.read_u8(s.economy.last_slot)) return false;
    if (!r.read_u8(s.economy.fair_pvp_baseline)) return false;
    uint16_t econ_reserved = 0;
    if (!r.read_u16(econ_reserved)) return false;
    if (!r.read_i64(s.economy.host_balance)) return false;
    if (!r.read_i64(s.economy.client_balance)) return false;
    if (!r.read_i64(s.economy.last_delta)) return false;
    if (!r.read_u32(s.economy.last_reason)) return false;
    if (!r.read_f32(s.economy.coin_gain_mult)) return false;
    if (!r.read_f32(s.economy.coin_used_mult)) return false;
    if (!r.read_f32(s.economy.fam_coin_gain_mult)) return false;

    if (!r.read_i32(s.rule.turn)) return false;
    if (!r.read_i32(s.rule.gauge)) return false;
    if (!r.read_i32(s.rule.gauge_max)) return false;
    if (!r.read_i32(s.rule.primary_id)) return false;
    if (!r.read_i32(s.rule.partner_id)) return false;
    if (!r.read_i32(s.rule.last_suggested_id)) return false;
    if (!r.read_i32(s.rule.last_suggested_partner_id)) return false;
    if (!r.read_i32(s.rule.reroll_cost_paid)) return false;
    bool is_reroll = false;
    if (!r.read_bool(is_reroll)) return false;
    s.rule.is_reroll = is_reroll;
    uint8_t rule_reserved[3] = {0, 0, 0};
    if (!r.read_bytes(rule_reserved, sizeof(rule_reserved))) return false;
    if (!read_i32_list(r, s.rule.active_skill_ids)) return false;

    if (!read_drinker_full(r, s.host_drinker)) return false;
    if (!read_drinker_full(r, s.client_drinker)) return false;

    if (!read_soul_full(r, s.host_soul)) return false;
    if (!read_soul_full(r, s.client_soul)) return false;

    if (r.remaining() != 0) return false;
    out = s;
    return true;
}

} // namespace pgmp
