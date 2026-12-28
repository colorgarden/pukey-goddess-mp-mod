#include "../src/sync_souls.hpp"
#include "./test_support.hpp"

#include <cstdio>
#include <cstring>
#include <vector>

using namespace pgmp;

namespace {

constexpr size_t kSoulBufferSize = 0x340;

class FakeTransport : public ISyncTransport {
public:
    explicit FakeTransport(Role role, bool connected = true)
        : role_(role), connected_(connected) {}

    bool send_raw(MsgType type, const void* payload, uint32_t len) override {
        if (!connected_) return false;
        ++send_count;
        last_type = type;
        last_payload.assign(static_cast<const uint8_t*>(payload),
                            static_cast<const uint8_t*>(payload) + len);
        return true;
    }

    bool is_connected() const override { return connected_; }
    Role role() const override { return role_; }
    uint32_t session_seed() const override { return 0x12345678u; }

    int send_count = 0;
    MsgType last_type{};
    std::vector<uint8_t> last_payload;

private:
    Role role_ = Role::Host;
    bool connected_ = true;
};

struct SoulBuffer {
    std::vector<uint8_t> bytes;
    std::vector<int32_t> pairs;

    SoulBuffer() : bytes(kSoulBufferSize, 0) {}

    void write_pairs(const std::vector<int32_t>& new_pairs) {
        pairs = new_pairs;
        ue::TArray<int32_t> arr{};
        arr.Data = pairs.empty() ? nullptr : pairs.data();
        arr.Num = static_cast<int32_t>(pairs.size());
        arr.Max = arr.Num;
        ue::write_mem<ue::TArray<int32_t>>(bytes.data(),
                                           ue::off::Soul_AcquiredSoulCounts, arr);
    }

    void set_passive(const ue::FBCS_SoulModifierTotals& t) {
        ue::write_mem<ue::FBCS_SoulModifierTotals>(
            bytes.data(), ue::off::Soul_CachedPassiveTotals, t);
    }

    void set_active(const ue::FBCS_SoulModifierTotals& t) {
        ue::write_mem<ue::FBCS_SoulModifierTotals>(
            bytes.data(), ue::off::Soul_ActiveRoundTotals, t);
    }

    ue::FBCS_SoulModifierTotals passive() const {
        return ue::read_mem<ue::FBCS_SoulModifierTotals>(
            bytes.data(), ue::off::Soul_CachedPassiveTotals);
    }

    ue::FBCS_SoulModifierTotals active() const {
        return ue::read_mem<ue::FBCS_SoulModifierTotals>(
            bytes.data(), ue::off::Soul_ActiveRoundTotals);
    }
};

ue::FBCS_SoulModifierTotals make_pattern_totals(int32_t seed, float multiplier) {
    ue::FBCS_SoulModifierTotals t{};
    t.AlcoholMaxBonus = seed;
    t.FreeChangeCountBonus = seed + 1;
    t.HandLimitBonus = seed + 2;
    t.RequiredAlcoholOffset = -seed;
    t.CoinGainedMultiplier = multiplier;
    t.Pad = static_cast<uint32_t>(0xA5000000u | static_cast<uint32_t>(seed & 0xFFFF));
    for (size_t i = 0; i < sizeof(t.SpecialDrinkRateMultipliersRaw); ++i) {
        t.SpecialDrinkRateMultipliersRaw[i] =
            static_cast<uint8_t>((seed * 13u + i * 7u + 5u) & 0xFFu);
    }
    return t;
}

ue::FBCS_SoulModifierTotals neutral_totals() {
    ue::FBCS_SoulModifierTotals t{};
    t.CoinGainedMultiplier = 1.0f;
    return t;
}

std::vector<uint8_t> raw_of(const ue::FBCS_SoulModifierTotals& t) {
    std::vector<uint8_t> raw(SOUL_RAW_STATE_BYTES, 0);
    std::memcpy(raw.data(), &t, SOUL_RAW_STATE_BYTES);
    return raw;
}

void assert_totals_eq(const ue::FBCS_SoulModifierTotals& a,
                      const ue::FBCS_SoulModifierTotals& b) {
    PGMP_ASSERT_EQ(a.AlcoholMaxBonus, b.AlcoholMaxBonus);
    PGMP_ASSERT_EQ(a.FreeChangeCountBonus, b.FreeChangeCountBonus);
    PGMP_ASSERT_EQ(a.HandLimitBonus, b.HandLimitBonus);
    PGMP_ASSERT_EQ(a.RequiredAlcoholOffset, b.RequiredAlcoholOffset);
    PGMP_ASSERT(a.CoinGainedMultiplier == b.CoinGainedMultiplier);
    PGMP_ASSERT_EQ(a.Pad, b.Pad);
    PGMP_ASSERT(std::memcmp(a.SpecialDrinkRateMultipliersRaw,
                            b.SpecialDrinkRateMultipliersRaw,
                            sizeof(a.SpecialDrinkRateMultipliersRaw)) == 0);
}

void assert_raw_eq(const uint8_t* wire, const ue::FBCS_SoulModifierTotals& expected) {
    const std::vector<uint8_t> raw = raw_of(expected);
    PGMP_ASSERT(std::memcmp(wire, raw.data(), SOUL_RAW_STATE_BYTES) == 0);
}

void reset_game_context(void* soul_sub = nullptr) {
    GameContext& ctx = GameContext::instance();
    ctx.set_test_mode(true);
    ctx.set_live_pointers(nullptr, nullptr, soul_sub, nullptr);
}

DecodedPacket make_packet(const std::vector<uint8_t>& payload, uint32_t seq = 1) {
    DecodedPacket pkt{};
    pkt.type = MsgType::SoulSync;
    pkt.seq = seq;
    pkt.payload = payload;
    return pkt;
}

void test_byte_exact_totals_capture_apply() {
    reset_game_context();
    SoulBuffer source;
    const ue::FBCS_SoulModifierTotals passive = make_pattern_totals(7, 1.75f);
    const ue::FBCS_SoulModifierTotals active = make_pattern_totals(19, 0.5f);
    source.set_passive(passive);
    source.set_active(active);
    source.write_pairs({11001, 2, 11002, 1});

    SyncSouls sync;
    const SoulModifierTotalsState state = sync.capture_soul_state(source.bytes.data());
    PGMP_ASSERT_EQ(state.alcohol_max_bonus, active.AlcoholMaxBonus);
    PGMP_ASSERT_EQ(state.free_change_count_bonus, active.FreeChangeCountBonus);
    PGMP_ASSERT_EQ(state.hand_limit_bonus, active.HandLimitBonus);
    PGMP_ASSERT_EQ(state.required_alcohol_offset, active.RequiredAlcoholOffset);
    PGMP_ASSERT(state.coin_gained_multiplier == active.CoinGainedMultiplier);
    assert_raw_eq(state.raw_passive_bytes, passive);
    assert_raw_eq(state.raw_round_bytes, active);
    PGMP_ASSERT(state.acquired_soul_ids == (std::vector<int32_t>{11001, 11002}));
    PGMP_ASSERT(state.acquired_soul_counts == (std::vector<int32_t>{2, 1}));

    MsgSoulSync msg{};
    msg.slot = static_cast<uint8_t>(PlayerSlot::Client);
    msg.state = state;
    const std::vector<uint8_t> payload = encode_payload(msg);
    MsgSoulSync decoded{};
    PGMP_ASSERT(decode_payload(payload.data(), payload.size(), decoded));
    PGMP_ASSERT_EQ(decoded.state.alcohol_max_bonus, active.AlcoholMaxBonus);
    assert_raw_eq(decoded.state.raw_passive_bytes, passive);
    assert_raw_eq(decoded.state.raw_round_bytes, active);
    PGMP_ASSERT(decoded.state.acquired_soul_ids == state.acquired_soul_ids);
    PGMP_ASSERT(decoded.state.acquired_soul_counts == state.acquired_soul_counts);

    SoulBuffer target;
    PGMP_ASSERT(sync.apply_soul_state(target.bytes.data(), decoded.state));
    assert_totals_eq(target.passive(), passive);
    assert_totals_eq(target.active(), active);
    const uint8_t* target_ptr = target.bytes.data();
    PGMP_ASSERT(std::memcmp(target_ptr + ue::off::Soul_CachedPassiveTotals,
                            raw_of(passive).data(), SOUL_RAW_STATE_BYTES) == 0);
    PGMP_ASSERT(std::memcmp(target_ptr + ue::off::Soul_ActiveRoundTotals,
                            raw_of(active).data(), SOUL_RAW_STATE_BYTES) == 0);
}

void test_fair_pvp_baseline_host_client_parity() {
    SoulBuffer host_soul;
    SoulBuffer client_soul;
    const ue::FBCS_SoulModifierTotals host_passive = make_pattern_totals(3, 2.0f);
    const ue::FBCS_SoulModifierTotals host_active = make_pattern_totals(5, 1.5f);
    const ue::FBCS_SoulModifierTotals client_passive = make_pattern_totals(11, 0.75f);
    const ue::FBCS_SoulModifierTotals client_active = make_pattern_totals(17, 1.25f);
    host_soul.set_passive(host_passive);
    host_soul.set_active(host_active);
    host_soul.write_pairs({31001, 1});
    client_soul.set_passive(client_passive);
    client_soul.set_active(client_active);
    client_soul.write_pairs({41001, 2});

    FakeTransport host_tx(Role::Host);
    FakeTransport client_tx(Role::Client);
    SyncSouls host(&host_tx);
    SyncSouls client(&client_tx);

    reset_game_context(host_soul.bytes.data());
    PGMP_ASSERT(host.begin_new_match(77));
    PGMP_ASSERT(client.begin_new_match(77));
    PGMP_ASSERT_EQ(host.current_match_id(), 77u);
    PGMP_ASSERT_EQ(client.current_match_id(), 77u);

    PGMP_ASSERT(host.apply_fair_pvp_baseline(host_soul.bytes.data(), 77));
    PGMP_ASSERT(host.fair_pvp_baseline_applied());
    PGMP_ASSERT(host.has_saved_originals());
    PGMP_ASSERT_EQ(host_tx.send_count, 1);
    PGMP_ASSERT(host_tx.last_type == MsgType::SoulSync);
    MsgSoulSync sent{};
    PGMP_ASSERT(decode_payload(host_tx.last_payload.data(),
                               host_tx.last_payload.size(), sent));
    PGMP_ASSERT_EQ(sent.slot, static_cast<uint8_t>(PlayerSlot::Host));
    PGMP_ASSERT_EQ(sent.state.fair_pvp_baseline, static_cast<uint8_t>(1));
    PGMP_ASSERT_EQ(sent.state.alcohol_max_bonus, 0);
    PGMP_ASSERT_EQ(sent.state.free_change_count_bonus, 0);
    PGMP_ASSERT_EQ(sent.state.hand_limit_bonus, 0);
    PGMP_ASSERT_EQ(sent.state.required_alcohol_offset, 0);
    PGMP_ASSERT(sent.state.coin_gained_multiplier == 1.0f);
    const ue::FBCS_SoulModifierTotals neutral = neutral_totals();
    assert_totals_eq(host_soul.passive(), neutral);
    assert_totals_eq(host_soul.active(), neutral);
    assert_raw_eq(sent.state.raw_passive_bytes, neutral);
    assert_raw_eq(sent.state.raw_round_bytes, neutral);
    PGMP_ASSERT_EQ(remote_apply_depth(), 0);

    CanonicalMatchState canonical{};
    const DecodedPacket pkt = make_packet(host_tx.last_payload, 1);
    reset_game_context(client_soul.bytes.data());
    PGMP_ASSERT(client.handle_packet(pkt, canonical));
    PGMP_ASSERT_EQ(client_tx.send_count, 0);
    PGMP_ASSERT(client.fair_pvp_baseline_applied());
    PGMP_ASSERT(client.fair_pvp_baseline_active());
    PGMP_ASSERT(client.has_saved_originals());
    assert_totals_eq(client_soul.passive(), neutral);
    assert_totals_eq(client_soul.active(), neutral);
    PGMP_ASSERT_EQ(canonical.host_soul.alcohol_max_bonus, 0);
    PGMP_ASSERT_EQ(canonical.client_soul.alcohol_max_bonus, 0);
    PGMP_ASSERT(canonical.host_soul.raw_passive_bytes ==
                canonical.client_soul.raw_passive_bytes);
    PGMP_ASSERT(canonical.host_soul.raw_round_bytes ==
                canonical.client_soul.raw_round_bytes);
    PGMP_ASSERT(canonical.host_soul.fair_pvp_baseline);
    PGMP_ASSERT(canonical.client_soul.fair_pvp_baseline);

    PGMP_ASSERT(!host.begin_new_match(77));
    PGMP_ASSERT(!host.apply_fair_pvp_baseline(host_soul.bytes.data(), 77));
    PGMP_ASSERT_EQ(host_tx.send_count, 1);
    PGMP_ASSERT(!client.begin_new_match(77));
    PGMP_ASSERT(!client.apply_fair_pvp_baseline(client_soul.bytes.data(), 77));

    PGMP_ASSERT(host.restore_local_originals(host_soul.bytes.data()));
    PGMP_ASSERT(!host.has_saved_originals());
    assert_totals_eq(host_soul.passive(), host_passive);
    assert_totals_eq(host_soul.active(), host_active);
    PGMP_ASSERT(client.restore_local_originals(client_soul.bytes.data()));
    assert_totals_eq(client_soul.passive(), client_passive);
    assert_totals_eq(client_soul.active(), client_active);
    PGMP_ASSERT(!host.fair_pvp_baseline_applied());
}

void test_acquire_soul_emission_dedupe_and_zero_echo() {
    reset_game_context();
    SoulBuffer soul;
    soul.set_passive(make_pattern_totals(2, 1.0f));
    soul.set_active(make_pattern_totals(4, 1.25f));
    soul.write_pairs({});

    FakeTransport tx(Role::Host);
    SyncSouls sync(&tx);
    PGMP_ASSERT(sync.begin_new_match(10));

    soul.write_pairs({11001, 1});
    PGMP_ASSERT(sync.on_local_acquire_soul(soul.bytes.data()));
    PGMP_ASSERT_EQ(tx.send_count, 1);
    PGMP_ASSERT(tx.last_type == MsgType::SoulSync);
    MsgSoulSync msg{};
    PGMP_ASSERT(decode_payload(tx.last_payload.data(), tx.last_payload.size(), msg));
    PGMP_ASSERT_EQ(msg.slot, static_cast<uint8_t>(PlayerSlot::Host));
    PGMP_ASSERT_EQ(msg.state.fair_pvp_baseline, static_cast<uint8_t>(0));
    PGMP_ASSERT(msg.state.acquired_soul_ids == (std::vector<int32_t>{11001}));
    PGMP_ASSERT(msg.state.acquired_soul_counts == (std::vector<int32_t>{1}));
    assert_raw_eq(msg.state.raw_passive_bytes, soul.passive());
    assert_raw_eq(msg.state.raw_round_bytes, soul.active());

    PGMP_ASSERT(!sync.on_local_acquire_soul(soul.bytes.data()));
    PGMP_ASSERT_EQ(tx.send_count, 1);

    soul.write_pairs({11001, 1, 11002, 3});
    PGMP_ASSERT(sync.on_local_acquire_soul(soul.bytes.data()));
    PGMP_ASSERT_EQ(tx.send_count, 2);
    msg = MsgSoulSync{};
    PGMP_ASSERT(decode_payload(tx.last_payload.data(), tx.last_payload.size(), msg));
    PGMP_ASSERT(msg.state.acquired_soul_ids == (std::vector<int32_t>{11001, 11002}));
    PGMP_ASSERT(msg.state.acquired_soul_counts == (std::vector<int32_t>{1, 3}));

    {
        RemoteApplyGuard guard;
        PGMP_ASSERT(!sync.on_local_acquire_soul(soul.bytes.data()));
        PGMP_ASSERT(!sync.on_local_reset_run_state(soul.bytes.data()));
    }
    PGMP_ASSERT_EQ(tx.send_count, 2);

    MsgSoulSync remote{};
    remote.slot = static_cast<uint8_t>(PlayerSlot::Client);
    remote.state.acquired_soul_ids = {22001};
    remote.state.acquired_soul_counts = {1};
    remote.state.raw_passive_bytes[0] = 0x12;
    remote.state.is_reset = 0;
    remote.state.fair_pvp_baseline = 0;
    CanonicalMatchState canonical{};
    const DecodedPacket pkt = make_packet(encode_payload(remote), 2);
    PGMP_ASSERT(sync.handle_packet(pkt, canonical));
    PGMP_ASSERT_EQ(tx.send_count, 2);
    PGMP_ASSERT(canonical.client_soul.acquired_soul_ids ==
                (std::vector<int32_t>{22001}));
    PGMP_ASSERT(canonical.client_soul.acquired_soul_counts ==
                (std::vector<int32_t>{1}));

    SoulBuffer fallback_soul;
    fallback_soul.set_passive(make_pattern_totals(6, 1.0f));
    fallback_soul.set_active(make_pattern_totals(8, 1.0f));
    FakeTransport fallback_tx(Role::Client);
    SyncSouls fallback(&fallback_tx);
    PGMP_ASSERT(fallback.begin_new_match(11));
    PGMP_ASSERT(fallback.on_local_acquire_soul(fallback_soul.bytes.data(), 55001));
    PGMP_ASSERT_EQ(fallback_tx.send_count, 1);
    PGMP_ASSERT(!fallback.on_local_acquire_soul(fallback_soul.bytes.data(), 55001));
    PGMP_ASSERT_EQ(fallback_tx.send_count, 1);
    PGMP_ASSERT(fallback.on_local_acquire_soul(fallback_soul.bytes.data(), 55001, 2));
    PGMP_ASSERT_EQ(fallback_tx.send_count, 2);
    MsgSoulSync fallback_msg{};
    PGMP_ASSERT(decode_payload(fallback_tx.last_payload.data(),
                               fallback_tx.last_payload.size(), fallback_msg));
    PGMP_ASSERT_EQ(fallback_msg.slot, static_cast<uint8_t>(PlayerSlot::Client));
    PGMP_ASSERT(fallback_msg.state.acquired_soul_ids ==
                (std::vector<int32_t>{55001}));
    PGMP_ASSERT(fallback_msg.state.acquired_soul_counts ==
                (std::vector<int32_t>{2}));
}

void test_reset_run_state_clears_active_preserves_passive() {
    reset_game_context();
    SoulBuffer soul;
    const ue::FBCS_SoulModifierTotals passive = make_pattern_totals(21, 1.5f);
    const ue::FBCS_SoulModifierTotals active = make_pattern_totals(33, 2.0f);
    soul.set_passive(passive);
    soul.set_active(active);
    soul.write_pairs({61001, 2, 61002, 1});

    FakeTransport tx(Role::Host);
    SyncSouls sync(&tx);
    PGMP_ASSERT(sync.begin_new_match(33));

    PGMP_ASSERT(sync.on_local_reset_run_state(soul.bytes.data()));
    PGMP_ASSERT_EQ(tx.send_count, 1);
    PGMP_ASSERT(tx.last_type == MsgType::SoulSync);
    MsgSoulSync msg{};
    PGMP_ASSERT(decode_payload(tx.last_payload.data(), tx.last_payload.size(), msg));
    PGMP_ASSERT_EQ(msg.slot, static_cast<uint8_t>(PlayerSlot::Host));
    PGMP_ASSERT_EQ(msg.state.is_reset, static_cast<uint8_t>(1));
    PGMP_ASSERT_EQ(msg.state.alcohol_max_bonus, 0);
    PGMP_ASSERT(msg.state.coin_gained_multiplier == 1.0f);
    assert_raw_eq(msg.state.raw_passive_bytes, passive);
    const ue::FBCS_SoulModifierTotals neutral = neutral_totals();
    assert_raw_eq(msg.state.raw_round_bytes, neutral);
    PGMP_ASSERT(msg.state.acquired_soul_ids == (std::vector<int32_t>{61001, 61002}));
    PGMP_ASSERT(msg.state.acquired_soul_counts == (std::vector<int32_t>{2, 1}));

    assert_totals_eq(soul.passive(), passive);
    assert_totals_eq(soul.active(), neutral);
    PGMP_ASSERT(std::memcmp(soul.bytes.data() + ue::off::Soul_CachedPassiveTotals,
                            raw_of(passive).data(), SOUL_RAW_STATE_BYTES) == 0);

    {
        RemoteApplyGuard guard;
        PGMP_ASSERT(!sync.on_local_reset_run_state(soul.bytes.data()));
    }
    PGMP_ASSERT_EQ(tx.send_count, 1);

    SoulBuffer target;
    target.set_passive(make_pattern_totals(1, 3.0f));
    target.set_active(active);
    PGMP_ASSERT(sync.apply_soul_state(target.bytes.data(), msg.state));
    assert_totals_eq(target.passive(), passive);
    assert_totals_eq(target.active(), neutral);

    CanonicalMatchState canonical{};
    const DecodedPacket pkt = make_packet(tx.last_payload, 3);
    PGMP_ASSERT(sync.handle_packet(pkt, canonical));
    PGMP_ASSERT(canonical.host_soul.is_reset);
    size_t passive_diff = 0;
    for (size_t i = 0; i < SOUL_RAW_STATE_BYTES; ++i) {
        if (canonical.host_soul.raw_passive_bytes[i] != raw_of(passive)[i]) {
            ++passive_diff;
        }
    }
    PGMP_ASSERT_EQ(passive_diff, static_cast<size_t>(0));
    PGMP_ASSERT_EQ(canonical.host_soul.alcohol_max_bonus, 0);
    PGMP_ASSERT(canonical.host_soul.coin_gained_multiplier == 1.0f);
}

void test_reconnect_state_convergence() {
    reset_game_context();
    CanonicalMatchState canonical{};
    SoulFullState converged{};
    const ue::FBCS_SoulModifierTotals passive = make_pattern_totals(41, 1.25f);
    const ue::FBCS_SoulModifierTotals active = make_pattern_totals(45, 0.875f);
    converged.alcohol_max_bonus = active.AlcoholMaxBonus;
    converged.free_change_count_bonus = active.FreeChangeCountBonus;
    converged.hand_limit_bonus = active.HandLimitBonus;
    converged.required_alcohol_offset = active.RequiredAlcoholOffset;
    converged.coin_gained_multiplier = active.CoinGainedMultiplier;
    std::memcpy(converged.raw_passive_bytes.data(), &passive, SOUL_RAW_STATE_BYTES);
    std::memcpy(converged.raw_round_bytes.data(), &active, SOUL_RAW_STATE_BYTES);
    converged.acquired_soul_ids = {71001, 71002};
    converged.acquired_soul_counts = {2, 1};
    converged.is_reset = false;
    converged.fair_pvp_baseline = true;
    canonical.host_soul = converged;
    canonical.client_soul = converged;
    PGMP_ASSERT(canonical.host_soul == canonical.client_soul);

    SoulBuffer client_soul;
    FakeTransport client_tx(Role::Client);
    SyncSouls client(&client_tx);
    reset_game_context(client_soul.bytes.data());
    PGMP_ASSERT(client.begin_new_match(55));
    PGMP_ASSERT(client.reconcile_from_snapshot(client_soul.bytes.data(), canonical));
    PGMP_ASSERT(client.fair_pvp_baseline_applied());
    PGMP_ASSERT(client.fair_pvp_baseline_active());
    PGMP_ASSERT(client.has_saved_originals());
    PGMP_ASSERT_EQ(client_tx.send_count, 0);
    assert_totals_eq(client_soul.passive(), passive);
    assert_totals_eq(client_soul.active(), active);
    PGMP_ASSERT(std::memcmp(client_soul.bytes.data() + ue::off::Soul_CachedPassiveTotals,
                            raw_of(passive).data(), SOUL_RAW_STATE_BYTES) == 0);

    PGMP_ASSERT(client.reconcile_from_snapshot(client_soul.bytes.data(), canonical));
    PGMP_ASSERT_EQ(client_tx.send_count, 0);
    PGMP_ASSERT(!client.begin_new_match(55));
    PGMP_ASSERT(!client.apply_fair_pvp_baseline(client_soul.bytes.data(), 55));
    PGMP_ASSERT_EQ(client_tx.send_count, 0);
    assert_totals_eq(client_soul.passive(), passive);
    assert_totals_eq(client_soul.active(), active);

    MsgSoulSync update{};
    update.slot = static_cast<uint8_t>(PlayerSlot::Host);
    const ue::FBCS_SoulModifierTotals new_passive = make_pattern_totals(51, 1.5f);
    const ue::FBCS_SoulModifierTotals new_active = make_pattern_totals(61, 1.75f);
    update.state.alcohol_max_bonus = new_active.AlcoholMaxBonus;
    update.state.free_change_count_bonus = new_active.FreeChangeCountBonus;
    update.state.hand_limit_bonus = new_active.HandLimitBonus;
    update.state.required_alcohol_offset = new_active.RequiredAlcoholOffset;
    update.state.coin_gained_multiplier = new_active.CoinGainedMultiplier;
    std::memcpy(update.state.raw_passive_bytes, &new_passive, SOUL_RAW_STATE_BYTES);
    std::memcpy(update.state.raw_round_bytes, &new_active, SOUL_RAW_STATE_BYTES);
    update.state.acquired_soul_ids = {71001, 71002, 71003};
    update.state.acquired_soul_counts = {2, 1, 4};
    update.state.fair_pvp_baseline = 1;
    const std::vector<uint8_t> payload = encode_payload(update);
    const DecodedPacket pkt = make_packet(payload, 9);
    PGMP_ASSERT(client.handle_packet(pkt, canonical));
    PGMP_ASSERT(client.handle_packet(pkt, canonical));
    PGMP_ASSERT_EQ(client_tx.send_count, 0);
    assert_totals_eq(client_soul.passive(), new_passive);
    assert_totals_eq(client_soul.active(), new_active);
    PGMP_ASSERT_EQ(canonical.host_soul.alcohol_max_bonus, new_active.AlcoholMaxBonus);
    PGMP_ASSERT_EQ(canonical.host_soul.free_change_count_bonus,
                   new_active.FreeChangeCountBonus);
    PGMP_ASSERT(canonical.host_soul.acquired_soul_ids ==
                (std::vector<int32_t>{71001, 71002, 71003}));

    SoulBuffer host_soul;
    FakeTransport host_tx(Role::Host);
    SyncSouls host(&host_tx);
    reset_game_context(host_soul.bytes.data());
    PGMP_ASSERT(host.begin_new_match(55));
    PGMP_ASSERT(host.reconcile_from_snapshot(host_soul.bytes.data(), canonical));
    PGMP_ASSERT_EQ(host_tx.send_count, 0);
    assert_totals_eq(host_soul.passive(), new_passive);
    assert_totals_eq(host_soul.active(), new_active);
    PGMP_ASSERT(!host.begin_new_match(55));
    PGMP_ASSERT(!host.apply_fair_pvp_baseline(host_soul.bytes.data(), 55));
    PGMP_ASSERT_EQ(host_tx.send_count, 0);
}

} // namespace

void run_sync_souls_tests() {
    test_byte_exact_totals_capture_apply();
    test_fair_pvp_baseline_host_client_parity();
    test_acquire_soul_emission_dedupe_and_zero_echo();
    test_reset_run_state_clears_active_preserves_passive();
    test_reconnect_state_convergence();
    std::printf("[PASS] sync_souls tests\n");
}
