#include "../src/sync_economy.hpp"
#include "test_support.hpp"

#include <cstdio>
#include <vector>

using namespace pgmp;

namespace {

constexpr size_t kProgressSize = 0x340;
constexpr size_t kMainGameSize = 0x700;

class FakeTransport : public ISyncTransport {
public:
    FakeTransport(Role role, bool connected = true) : role_(role), connected_(connected) {}
    bool send_raw(MsgType type, const void* payload, uint32_t len) override {
        if (!connected_) return false;
        ++send_count;
        last_type = type;
        const auto* bytes = static_cast<const uint8_t*>(payload);
        last_payload.assign(bytes, bytes + len);
        return true;
    }
    bool is_connected() const override { return connected_; }
    Role role() const override { return role_; }
    uint32_t session_seed() const override { return 0x12345678u; }

    int send_count = 0;
    MsgType last_type{};
    std::vector<uint8_t> last_payload;

private:
    Role role_;
    bool connected_;
};

void reset_game_context() {
    GameContext& ctx = GameContext::instance();
    ctx.set_test_mode(true);
    ctx.set_live_pointers(nullptr, nullptr, nullptr, nullptr);
    ctx.set_peer_coins(0);
}

EconomyState economy_state(int64_t host, int64_t client) {
    EconomyState state{};
    state.host_balance = host;
    state.client_balance = client;
    return state;
}

void set_coins(std::vector<uint8_t>& p, int32_t coins) {
    ue::write_mem<int32_t>(p.data(), ue::off::Progress_CurrentCoins, coins);
}
int32_t coins_of(const std::vector<uint8_t>& p) {
    return ue::read_mem<int32_t>(p.data(), ue::off::Progress_CurrentCoins);
}
void set_mults(std::vector<uint8_t>& m, float gain, float used, float fam) {
    ue::write_mem<float>(m.data(), ue::off::MGS_CoinGainedMultiplier, gain);
    ue::write_mem<float>(m.data(), ue::off::MGS_CoinUsedMultiplier, used);
    ue::write_mem<float>(m.data(), ue::off::MGS_FamCoinGainedMultiplier, fam);
}
void check_mults(const std::vector<uint8_t>& m, float gain, float used, float fam) {
    PGMP_ASSERT(ue::read_mem<float>(m.data(), ue::off::MGS_CoinGainedMultiplier) == gain);
    PGMP_ASSERT(ue::read_mem<float>(m.data(), ue::off::MGS_CoinUsedMultiplier) == used);
    PGMP_ASSERT(ue::read_mem<float>(m.data(), ue::off::MGS_FamCoinGainedMultiplier) == fam);
}

MsgCoinSync expect_coin_sync(const FakeTransport& t, int expected_count) {
    PGMP_ASSERT_EQ(t.send_count, expected_count);
    PGMP_ASSERT(t.last_type == MsgType::CoinSync);
    MsgCoinSync msg{};
    PGMP_ASSERT(decode_payload(t.last_payload.data(), t.last_payload.size(), msg));
    return msg;
}

DecodedPacket coin_packet(const MsgCoinSync& msg) {
    DecodedPacket pkt{};
    pkt.type = MsgType::CoinSync;
    pkt.payload = encode_payload(msg);
    return pkt;
}

MsgCoinSync peer_coin_msg(int64_t balance, int64_t delta) {
    MsgCoinSync msg{};
    msg.slot = static_cast<uint8_t>(PlayerSlot::Client);
    msg.balance = balance;
    msg.delta = delta;
    msg.coin_gain_mult = 1.25f;
    msg.coin_used_mult = 0.75f;
    msg.fam_coin_gain_mult = 2.0f;
    return msg;
}

void test_set_coin_emission() {
    reset_game_context();
    FakeTransport transport(Role::Host);
    SyncEconomy economy(&transport);
    economy.begin_new_match(1);
    PGMP_ASSERT(economy.reconcile_from_snapshot(economy_state(100, 40)));
    PGMP_ASSERT_EQ(transport.send_count, 0);

    std::vector<uint8_t> progress(kProgressSize, 0);
    std::vector<uint8_t> main_game(kMainGameSize, 0);
    set_coins(progress, 125);
    set_mults(main_game, 1.5f, 0.75f, 2.0f);

    PGMP_ASSERT(economy.on_local_coin_changed(progress.data(), main_game.data(), 0));
    const MsgCoinSync msg = expect_coin_sync(transport, 1);
    PGMP_ASSERT(msg.slot == static_cast<uint8_t>(PlayerSlot::Host) && msg.fair_pvp_baseline == 0 && msg.balance == 125 && msg.delta == 25 && msg.reason == 0u && msg.coin_gain_mult == 1.5f && msg.coin_used_mult == 0.75f && msg.fam_coin_gain_mult == 2.0f);
    PGMP_ASSERT(economy.local_balance() == 125 && !economy.on_local_coin_changed(progress.data(), main_game.data(), 9) && transport.send_count == 1);

    set_coins(progress, 120);
    PGMP_ASSERT(economy.on_local_coin_changed(progress.data(), main_game.data(), 3));
    const MsgCoinSync second = expect_coin_sync(transport, 2);
    PGMP_ASSERT(second.balance == 120 && second.delta == -5 && second.reason == 3u);
}

void test_nested_pay_rule_cost_coalescing() {
    reset_game_context();
    FakeTransport transport(Role::Host);
    SyncEconomy economy(&transport);
    economy.begin_new_match(2);
    PGMP_ASSERT(economy.reconcile_from_snapshot(economy_state(100, 80)));

    std::vector<uint8_t> progress(kProgressSize, 0);
    std::vector<uint8_t> main_game(kMainGameSize, 0);
    set_coins(progress, 85);

    {
        CoinTransactionScope scope(economy, 7);
        PGMP_ASSERT(SyncEconomy::local_transaction_depth() == 1 && !economy.on_local_coin_changed(progress.data(), main_game.data(), 1) && transport.send_count == 0 && economy.local_balance() == 85);
        set_coins(progress, 70);
        PGMP_ASSERT(!economy.on_local_coin_changed(progress.data(), main_game.data(), 1) && transport.send_count == 0);
    }
    PGMP_ASSERT(SyncEconomy::local_transaction_depth() == 0);
    const MsgCoinSync msg = expect_coin_sync(transport, 1);
    PGMP_ASSERT(msg.balance == 70 && msg.delta == -30 && msg.reason == 7u);
    { CoinTransactionScope empty_scope(economy, 7); }
    PGMP_ASSERT_EQ(transport.send_count, 1);
}

void test_fair_pvp_baseline_and_multipliers() {
    reset_game_context();
    FakeTransport transport(Role::Client);
    SyncEconomy economy(&transport);
    economy.begin_new_match(42);

    std::vector<uint8_t> progress(kProgressSize, 0);
    std::vector<uint8_t> main_game(kMainGameSize, 0);
    set_coins(progress, 999);
    set_mults(main_game, 9.0f, 9.0f, 9.0f);

    PGMP_ASSERT(economy.apply_fair_pvp_baseline(progress.data(), main_game.data(), 500, 1.25f, 0.5f, 2.0f));
    PGMP_ASSERT(economy.fair_pvp_baseline_applied() && coins_of(progress) == 500);
    check_mults(main_game, 1.25f, 0.5f, 2.0f);
    PGMP_ASSERT_EQ(transport.send_count, 0);

    const EconomyState captured = economy.capture_economy_state(progress.data(), main_game.data());
    PGMP_ASSERT(captured.client_balance == 500 && captured.fair_pvp_baseline == 1 && captured.coin_gain_mult == 1.25f && captured.coin_used_mult == 0.5f && captured.fam_coin_gain_mult == 2.0f);

    set_coins(progress, 400);
    economy.begin_new_match(42);
    PGMP_ASSERT(economy.fair_pvp_baseline_applied());
    PGMP_ASSERT(!economy.apply_fair_pvp_baseline(progress.data(), main_game.data(), 999, 3.0f, 3.0f, 3.0f));
    PGMP_ASSERT(coins_of(progress) == 400 && transport.send_count == 0);
    check_mults(main_game, 1.25f, 0.5f, 2.0f);

    economy.begin_new_match(43);
    PGMP_ASSERT(!economy.fair_pvp_baseline_applied());
    PGMP_ASSERT(economy.apply_fair_pvp_baseline(progress.data(), main_game.data(), 300, 1.0f, 1.0f, 1.0f));
    PGMP_ASSERT(coins_of(progress) == 300 && economy.local_balance() == 300);

    set_coins(progress, 320);
    PGMP_ASSERT(economy.on_local_coin_changed(progress.data(), main_game.data(), 0));
    const MsgCoinSync msg = expect_coin_sync(transport, 1);
    PGMP_ASSERT(msg.slot == static_cast<uint8_t>(PlayerSlot::Client) && msg.fair_pvp_baseline == 1 && msg.balance == 320 && msg.delta == 20);
}

void test_remote_apply_no_echo() {
    reset_game_context();
    GameContext& ctx = GameContext::instance();
    std::vector<uint8_t> progress(kProgressSize, 0);
    std::vector<uint8_t> main_game(kMainGameSize, 0);
    set_mults(main_game, 1.0f, 1.0f, 1.0f);
    ctx.set_live_pointers(nullptr, progress.data(), nullptr, nullptr);
    ctx.set_main_game_sub(main_game.data());

    FakeTransport transport(Role::Host);
    SyncEconomy economy(&transport);
    economy.begin_new_match(50);
    PGMP_ASSERT(economy.reconcile_from_snapshot(economy_state(100, 200)));
    PGMP_ASSERT_EQ(transport.send_count, 0);

    set_coins(progress, 140);
    {
        RemoteApplyGuard guard;
        PGMP_ASSERT(is_remote_apply_active());
        PGMP_ASSERT(!economy.on_local_coin_changed(nullptr, nullptr, 0));
        PGMP_ASSERT(economy.reconcile_from_snapshot(economy_state(140, 180)));
    }
    PGMP_ASSERT(!is_remote_apply_active() && transport.send_count == 0);

    MsgCoinSync peer = peer_coin_msg(150, -30);
    peer.reason = 4;
    peer.fair_pvp_baseline = 1;
    DecodedPacket pkt = coin_packet(peer);
    pkt.seq = 1;

    CanonicalMatchState state{};
    PGMP_ASSERT(economy.handle_packet(pkt, state));
    PGMP_ASSERT(state.economy.client_balance == 150 && state.economy.last_delta == -30 && state.economy.last_slot == static_cast<uint8_t>(PlayerSlot::Client) && state.economy.last_reason == 4u && state.economy.fair_pvp_baseline == 1 && state.economy.coin_gain_mult == 1.25f && state.economy.coin_used_mult == 0.75f && state.economy.fam_coin_gain_mult == 2.0f);
    PGMP_ASSERT(economy.peer_balance() == 150 && transport.send_count == 0);
    check_mults(main_game, 1.25f, 0.75f, 2.0f);

    ctx.refresh_snapshot();
    PGMP_ASSERT(ctx.snapshot().peer_coins == 150 && economy.local_balance() == 140);

    set_coins(progress, 145);
    PGMP_ASSERT(economy.on_local_coin_changed(nullptr, nullptr, 0));
    PGMP_ASSERT_EQ(transport.send_count, 1);
}

void test_reconnect_snapshot_without_double_deduction() {
    reset_game_context();
    GameContext& ctx = GameContext::instance();
    std::vector<uint8_t> progress(kProgressSize, 0);
    std::vector<uint8_t> main_game(kMainGameSize, 0);
    ctx.set_live_pointers(nullptr, progress.data(), nullptr, nullptr);
    ctx.set_main_game_sub(main_game.data());

    FakeTransport transport(Role::Host);
    SyncEconomy economy(&transport);
    economy.begin_new_match(99);

    EconomyState first = economy_state(500, 300);
    first.fair_pvp_baseline = 1;
    PGMP_ASSERT(economy.reconcile_from_snapshot(first));
    PGMP_ASSERT(transport.send_count == 0 && economy.local_balance() == 500 && economy.peer_balance() == 300 && coins_of(progress) == 500);

    EconomyState reconnect = economy_state(450, 280);
    reconnect.last_delta = -50;
    reconnect.last_slot = static_cast<uint8_t>(PlayerSlot::Host);
    reconnect.fair_pvp_baseline = 1;
    reconnect.coin_gain_mult = 1.25f;
    reconnect.coin_used_mult = 0.75f;
    reconnect.fam_coin_gain_mult = 2.0f;
    PGMP_ASSERT(economy.reconcile_from_snapshot(reconnect));
    PGMP_ASSERT(economy.reconcile_from_snapshot(reconnect));
    PGMP_ASSERT(transport.send_count == 0 && economy.local_balance() == 450 && economy.peer_balance() == 280 && coins_of(progress) == 450);
    check_mults(main_game, 1.25f, 0.75f, 2.0f);

    ctx.refresh_snapshot();
    PGMP_ASSERT_EQ(ctx.snapshot().peer_coins, 280);

    PGMP_ASSERT(economy.fair_pvp_baseline_applied());
    PGMP_ASSERT(!economy.apply_fair_pvp_baseline(progress.data(), main_game.data(), 999, 3.0f, 3.0f, 3.0f));
    PGMP_ASSERT(coins_of(progress) == 450 && transport.send_count == 0);

    set_coins(progress, 440);
    PGMP_ASSERT(economy.on_local_coin_changed(progress.data(), main_game.data(), 1));
    const MsgCoinSync msg = expect_coin_sync(transport, 1);
    PGMP_ASSERT(msg.balance == 440 && msg.delta == -10 && msg.slot == 0);

    const DecodedPacket pkt = coin_packet(peer_coin_msg(260, -20));
    CanonicalMatchState state{};
    PGMP_ASSERT(economy.handle_packet(pkt, state));
    PGMP_ASSERT(economy.handle_packet(pkt, state));
    PGMP_ASSERT(state.economy.client_balance == 260 && economy.peer_balance() == 260 && transport.send_count == 1);
    ctx.set_live_pointers(nullptr, nullptr, nullptr, nullptr);
}

} // namespace

void run_sync_economy_tests() {
    test_set_coin_emission();
    test_nested_pay_rule_cost_coalescing();
    test_fair_pvp_baseline_and_multipliers();
    test_remote_apply_no_echo();
    test_reconnect_snapshot_without_double_deduction();
    std::printf("[PASS] sync_economy tests\n");
}
