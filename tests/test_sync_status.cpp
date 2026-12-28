#include "../src/remote_apply_guard.hpp"
#include "../src/sync_status.hpp"
#include "../src/ue_types.hpp"
#include "test_support.hpp"

#include <cstring>
#include <functional>
#include <vector>

using namespace pgmp;

namespace {

class FakeTransport : public ISyncTransport {
public:
    bool send_raw(MsgType type, const void* payload, uint32_t len) override {
        last_type = type;
        ++send_count;
        if (type == MsgType::AlcoholFullSync && payload != nullptr && len > 0) {
            const auto* bytes = static_cast<const uint8_t*>(payload);
            MsgAlcoholFullSync decoded{};
            if (decode_payload(bytes, len, decoded)) {
                sent_alcohol.push_back(decoded);
            }
        }
        return true;
    }

    bool is_connected() const override { return connected; }
    Role role() const override { return role_value; }
    uint32_t session_seed() const override { return 0x12345678u; }

    bool connected = true;
    Role role_value = Role::Host;
    int send_count = 0;
    MsgType last_type{};
    std::vector<MsgAlcoholFullSync> sent_alcohol;
};

struct SyntheticGame {
    std::vector<uint8_t> main_game;
    std::vector<uint8_t> progress;
    std::vector<uint8_t> player;
    std::vector<uint8_t> bartender;
    std::vector<uint8_t> local_status;
    std::vector<uint8_t> peer_status;

    SyntheticGame()
        : main_game(0x700, 0),
          progress(0x400, 0),
          player(0x380, 0),
          bartender(0x380, 0),
          local_status(0x200, 0),
          peer_status(0x200, 0) {
        ue::write_mem<void*>(main_game.data(), ue::off::MGS_Player, player.data());
        ue::write_mem<void*>(main_game.data(), ue::off::MGS_Bartender, bartender.data());
        ue::write_mem<void*>(player.data(), ue::off::Drinker_StatusComp, local_status.data());
        ue::write_mem<void*>(bartender.data(), ue::off::Drinker_StatusComp, peer_status.data());
    }
};

void write_drinker_memory(void* status_comp, const DrinkerState& d) {
    ue::write_mem<uint8_t>(status_comp, ue::off::Status_bBusted, d.busted);
    ue::write_mem<uint8_t>(status_comp, ue::off::Status_AlcoholState, d.alcohol_state);
    ue::write_mem<int32_t>(status_comp, ue::off::Status_AlcoholCurrent, d.alcohol_current);
    ue::write_mem<int32_t>(status_comp, ue::off::Status_AlcoholPrevious, d.alcohol_previous);
    ue::write_mem<int32_t>(status_comp, ue::off::Status_AlcoholMax, d.alcohol_max);
    ue::write_mem<float>(status_comp, ue::off::Status_AlcoholPercent, d.alcohol_percent);
    ue::write_mem<int32_t>(status_comp, ue::off::Status_Level, d.level);
    ue::write_mem<int32_t>(status_comp, ue::off::Status_TotalTP, d.total_tp);
    ue::write_mem<int32_t>(status_comp, ue::off::Status_TotalAlcoholConsumed, d.total_alcohol_consumed);
    ue::write_mem<uint8_t>(status_comp, ue::off::Status_LastDrinkAlcoholPower,
                           static_cast<uint8_t>(d.last_drink_power));
}

DrinkerState read_drinker_memory(void* status_comp) {
    DrinkerState d{};
    d.busted = ue::read_mem<uint8_t>(status_comp, ue::off::Status_bBusted) != 0 ? 1u : 0u;
    d.alcohol_state = ue::read_mem<uint8_t>(status_comp, ue::off::Status_AlcoholState);
    d.alcohol_current = ue::read_mem<int32_t>(status_comp, ue::off::Status_AlcoholCurrent);
    d.alcohol_previous = ue::read_mem<int32_t>(status_comp, ue::off::Status_AlcoholPrevious);
    d.alcohol_max = ue::read_mem<int32_t>(status_comp, ue::off::Status_AlcoholMax);
    d.alcohol_percent = ue::read_mem<float>(status_comp, ue::off::Status_AlcoholPercent);
    d.level = ue::read_mem<int32_t>(status_comp, ue::off::Status_Level);
    d.total_tp = ue::read_mem<int32_t>(status_comp, ue::off::Status_TotalTP);
    d.total_alcohol_consumed =
        ue::read_mem<int32_t>(status_comp, ue::off::Status_TotalAlcoholConsumed);
    d.last_drink_power =
        static_cast<int32_t>(ue::read_mem<uint8_t>(status_comp, ue::off::Status_LastDrinkAlcoholPower));
    return d;
}

void assert_drinker_eq(const DrinkerState& actual, const DrinkerState& expected) {
    PGMP_ASSERT_EQ(actual.busted, expected.busted);
    PGMP_ASSERT_EQ(actual.alcohol_state, expected.alcohol_state);
    PGMP_ASSERT_EQ(actual.alcohol_current, expected.alcohol_current);
    PGMP_ASSERT_EQ(actual.alcohol_previous, expected.alcohol_previous);
    PGMP_ASSERT_EQ(actual.alcohol_max, expected.alcohol_max);
    PGMP_ASSERT_EQ(actual.alcohol_percent, expected.alcohol_percent);
    PGMP_ASSERT_EQ(actual.level, expected.level);
    PGMP_ASSERT_EQ(actual.total_tp, expected.total_tp);
    PGMP_ASSERT_EQ(actual.total_alcohol_consumed, expected.total_alcohol_consumed);
    PGMP_ASSERT_EQ(actual.last_drink_power, expected.last_drink_power);
    PGMP_ASSERT_EQ(actual.lp, expected.lp);
    PGMP_ASSERT_EQ(actual.max_lp, expected.max_lp);
}

DrinkerState make_local_drinker() {
    DrinkerState d{};
    d.busted = 0;
    d.alcohol_state = 3;
    d.alcohol_current = 72;
    d.alcohol_previous = 60;
    d.alcohol_max = 110;
    d.alcohol_percent = 65.5f;
    d.level = 4;
    d.total_tp = 38;
    d.total_alcohol_consumed = 155;
    d.last_drink_power = 14;
    return d;
}

DrinkerState make_peer_drinker() {
    DrinkerState d{};
    d.busted = 0;
    d.alcohol_state = 5;
    d.alcohol_current = 48;
    d.alcohol_previous = 41;
    d.alcohol_max = 130;
    d.alcohol_percent = 36.25f;
    d.level = 2;
    d.total_tp = 27;
    d.total_alcohol_consumed = 96;
    d.last_drink_power = 9;
    d.lp = 17;
    d.max_lp = 25;
    return d;
}

struct Fixture {
    GameContext ctx;
    FakeTransport transport;
    SyncStatus sync;
    SyntheticGame game;

    Fixture() : sync(ctx, transport) {
        ctx.set_test_mode(true);
        ctx.set_live_pointers(game.main_game.data(), game.progress.data(), nullptr, nullptr);
    }
};

void test_capture_all_fields() {
    Fixture f;
    const DrinkerState local = make_local_drinker();
    write_drinker_memory(f.game.local_status.data(), local);
    ue::write_mem<int32_t>(f.game.progress.data(), ue::off::Progress_CurrentLP, 6);
    ue::write_mem<int32_t>(f.game.progress.data(), ue::off::Progress_CurrentMaxLP, 8);
    ue::write_mem<int32_t>(f.game.main_game.data(), ue::off::MGS_CurrentTurn, 15);
    ue::write_mem<int32_t>(f.game.main_game.data(), ue::off::MGS_CoolOffAlcoholOverride, 7);
    ue::write_mem<uint8_t>(f.game.main_game.data(), ue::off::MGS_bIsRecoverCoinFlip, 1);
    ue::write_mem<uint8_t>(f.game.main_game.data(), ue::off::MGS_bIsReverseGlassSelect, 1);
    ue::write_mem<uint8_t>(f.game.main_game.data(), ue::off::MGS_bIsFinished1stCheer, 1);

    DrinkerState expected = local;
    expected.lp = 6;
    expected.max_lp = 8;

    const MsgAlcoholFullSync captured =
        f.sync.capture_alcohol_full_sync(f.game.main_game.data(), f.game.progress.data());
    PGMP_ASSERT_EQ(captured.turn, 15);
    PGMP_ASSERT_EQ(static_cast<int>(captured.slot), static_cast<int>(PlayerSlot::Host));
    PGMP_ASSERT_EQ(static_cast<int>(captured.cool_off_override), 7);
    PGMP_ASSERT_EQ(static_cast<int>(captured.is_recover_coin_flip), 1);
    PGMP_ASSERT_EQ(static_cast<int>(captured.is_reverse_glass_select), 1);
    PGMP_ASSERT_EQ(static_cast<int>(captured.is_finished_1st_cheer), 1);
    assert_drinker_eq(captured.drinker, expected);

    PGMP_ASSERT(f.sync.send_full_sync(f.game.main_game.data(), f.game.progress.data()));
    PGMP_ASSERT_EQ(f.transport.send_count, 1);
    PGMP_ASSERT(f.transport.last_type == MsgType::AlcoholFullSync);
    PGMP_ASSERT_EQ(f.transport.sent_alcohol.size(), static_cast<size_t>(1));
    assert_drinker_eq(f.transport.sent_alcohol.back().drinker, expected);
    PGMP_ASSERT_EQ(f.transport.sent_alcohol.back().turn, 15);
}

void test_reconciliation_all_fields() {
    Fixture f;
    ue::write_mem<int32_t>(f.game.main_game.data(), ue::off::MGS_CurrentTurn, 21);
    ue::write_mem<int32_t>(f.game.progress.data(), ue::off::Progress_CurrentLP, 5);
    ue::write_mem<int32_t>(f.game.progress.data(), ue::off::Progress_CurrentMaxLP, 10);

    DrinkerState peer = make_peer_drinker();
    MsgAlcoholFullSync msg{};
    msg.turn = 21;
    msg.slot = static_cast<uint8_t>(PlayerSlot::Client);
    msg.cool_off_override = 9;
    msg.is_recover_coin_flip = 1;
    msg.is_reverse_glass_select = 1;
    msg.is_finished_1st_cheer = 1;
    msg.drinker = peer;

    f.sync.on_alcohol_full_sync(msg);
    PGMP_ASSERT_EQ(f.sync.pending_alcohol_syncs(), static_cast<size_t>(1));
    PGMP_ASSERT_EQ(ue::read_mem<int32_t>(f.game.peer_status.data(), ue::off::Status_AlcoholCurrent), 0);

    const size_t applied =
        f.sync.apply_pending_reconciliation(f.game.main_game.data(), f.game.progress.data());
    PGMP_ASSERT_EQ(applied, static_cast<size_t>(1));
    PGMP_ASSERT_EQ(f.sync.pending_alcohol_syncs(), static_cast<size_t>(0));

    DrinkerState actual = read_drinker_memory(f.game.peer_status.data());
    actual.lp = peer.lp;
    actual.max_lp = peer.max_lp;
    assert_drinker_eq(actual, peer);

    PGMP_ASSERT_EQ(
        ue::read_mem<int32_t>(f.game.main_game.data(), ue::off::MGS_CoolOffAlcoholOverride), 9);
    PGMP_ASSERT_EQ(
        static_cast<int>(ue::read_mem<uint8_t>(f.game.main_game.data(), ue::off::MGS_bIsRecoverCoinFlip)), 1);
    PGMP_ASSERT_EQ(
        static_cast<int>(ue::read_mem<uint8_t>(f.game.main_game.data(), ue::off::MGS_bIsReverseGlassSelect)), 1);
    PGMP_ASSERT_EQ(
        static_cast<int>(ue::read_mem<uint8_t>(f.game.main_game.data(), ue::off::MGS_bIsFinished1stCheer)), 1);

    PGMP_ASSERT_EQ(ue::read_mem<int32_t>(f.game.progress.data(), ue::off::Progress_CurrentLP), 5);
    PGMP_ASSERT_EQ(ue::read_mem<int32_t>(f.game.progress.data(), ue::off::Progress_CurrentMaxLP), 10);
    f.ctx.refresh_snapshot();
    PGMP_ASSERT_EQ(f.ctx.snapshot().peer_lp, 17);
}

void test_bust_propagation_and_status_sync() {
    Fixture f;
    ue::write_mem<uint8_t>(f.game.peer_status.data(), ue::off::Status_bBusted, 0);

    bool handler_called = false;
    int handler_depth = -1;
    void* handler_comp = nullptr;
    f.sync.set_bust_handler([&](void* comp) {
        handler_called = true;
        handler_depth = remote_apply_depth();
        handler_comp = comp;
        f.sync.on_set_alcohol(comp, 999, false);
    });

    MsgAlcoholFullSync msg{};
    msg.turn = 3;
    msg.slot = static_cast<uint8_t>(PlayerSlot::Client);
    msg.drinker = make_peer_drinker();
    msg.drinker.busted = 1;
    f.sync.on_alcohol_full_sync(msg);
    PGMP_ASSERT_EQ(
        f.sync.apply_pending_reconciliation(f.game.main_game.data(), f.game.progress.data()),
        static_cast<size_t>(1));

    PGMP_ASSERT(handler_called);
    PGMP_ASSERT(handler_comp == f.game.peer_status.data());
    PGMP_ASSERT_EQ(handler_depth, 1);
    PGMP_ASSERT_EQ(remote_apply_depth(), 0);
    PGMP_ASSERT_EQ(f.transport.send_count, 0);
    PGMP_ASSERT_EQ(
        static_cast<int>(ue::read_mem<uint8_t>(f.game.peer_status.data(), ue::off::Status_bBusted)), 1);
    PGMP_ASSERT_EQ(ue::read_mem<int32_t>(f.game.peer_status.data(), ue::off::Status_AlcoholCurrent), 48);

    handler_called = false;
    handler_depth = -1;
    f.sync.on_alcohol_full_sync(msg);
    PGMP_ASSERT_EQ(
        f.sync.apply_pending_reconciliation(f.game.main_game.data(), f.game.progress.data()),
        static_cast<size_t>(1));
    PGMP_ASSERT(!handler_called);

    ue::write_mem<uint8_t>(f.game.peer_status.data(), ue::off::Status_bBusted, 0);
    MsgStatusSync status_msg{};
    status_msg.turn = 4;
    status_msg.sender_alcohol = 66;
    status_msg.sender_alcohol_max = 120;
    status_msg.sender_tp = 31;
    status_msg.sender_busted = 1;
    status_msg.opp_alcohol = 12;
    status_msg.opp_alcohol_max = 90;
    status_msg.opp_busted = 0;

    f.sync.on_status_sync(status_msg);
    PGMP_ASSERT_EQ(f.sync.pending_status_syncs(), static_cast<size_t>(1));
    PGMP_ASSERT_EQ(
        f.sync.apply_pending_reconciliation(f.game.main_game.data(), f.game.progress.data()),
        static_cast<size_t>(1));
    PGMP_ASSERT(handler_called);
    PGMP_ASSERT_EQ(handler_depth, 1);
    PGMP_ASSERT_EQ(remote_apply_depth(), 0);
    PGMP_ASSERT_EQ(ue::read_mem<int32_t>(f.game.peer_status.data(), ue::off::Status_AlcoholCurrent), 66);
    PGMP_ASSERT_EQ(ue::read_mem<int32_t>(f.game.peer_status.data(), ue::off::Status_AlcoholMax), 120);
    PGMP_ASSERT_EQ(ue::read_mem<int32_t>(f.game.peer_status.data(), ue::off::Status_TotalTP), 31);
    PGMP_ASSERT_EQ(
        static_cast<int>(ue::read_mem<uint8_t>(f.game.peer_status.data(), ue::off::Status_bBusted)), 1);
}

void test_reentrancy_queue_and_echo_suppression() {
    Fixture f;
    ue::write_mem<int32_t>(f.game.local_status.data(), ue::off::Status_AlcoholCurrent, 10);

    MsgAlcoholFullSync peer_msg{};
    peer_msg.turn = 6;
    peer_msg.slot = static_cast<uint8_t>(PlayerSlot::Client);
    peer_msg.drinker = make_peer_drinker();
    peer_msg.drinker.alcohol_current = 55;
    f.sync.on_alcohol_full_sync(peer_msg);
    PGMP_ASSERT_EQ(f.sync.pending_alcohol_syncs(), static_cast<size_t>(1));

    f.sync.on_drink(f.game.local_status.data(), nullptr, nullptr);
    PGMP_ASSERT_EQ(f.transport.send_count, 1);
    PGMP_ASSERT_EQ(f.sync.pending_alcohol_syncs(), static_cast<size_t>(1));
    PGMP_ASSERT_EQ(ue::read_mem<int32_t>(f.game.peer_status.data(), ue::off::Status_AlcoholCurrent), 0);

    f.sync.on_add_alcohol(f.game.local_status.data(), 10);
    f.sync.on_set_alcohol(f.game.local_status.data(), 20, false);
    f.sync.on_set_alc_max(f.game.local_status.data(), 100);
    f.sync.on_set_total_tp(f.game.local_status.data(), 5);
    f.sync.on_bust(f.game.local_status.data());
    f.sync.on_add_alcohol_max(f.game.progress.data(), 10);
    PGMP_ASSERT_EQ(f.transport.send_count, 7);
    PGMP_ASSERT_EQ(f.sync.pending_alcohol_syncs(), static_cast<size_t>(1));
    PGMP_ASSERT_EQ(ue::read_mem<int32_t>(f.game.peer_status.data(), ue::off::Status_AlcoholCurrent), 0);

    PGMP_ASSERT_EQ(
        f.sync.apply_pending_reconciliation(f.game.main_game.data(), f.game.progress.data()),
        static_cast<size_t>(1));
    PGMP_ASSERT_EQ(ue::read_mem<int32_t>(f.game.peer_status.data(), ue::off::Status_AlcoholCurrent), 55);
    PGMP_ASSERT_EQ(f.sync.pending_alcohol_syncs(), static_cast<size_t>(0));

    const int sends_before = f.transport.send_count;
    {
        RemoteApplyGuard guard;
        f.sync.on_drink(f.game.local_status.data(), nullptr, nullptr);
        f.sync.on_add_alcohol(f.game.local_status.data(), 1);
        f.sync.on_set_alcohol(f.game.local_status.data(), 1, false);
        f.sync.on_set_alc_max(f.game.local_status.data(), 1);
        f.sync.on_set_total_tp(f.game.local_status.data(), 1);
        f.sync.on_bust(f.game.local_status.data());
        f.sync.on_add_alcohol_max(f.game.progress.data(), 1);
        PGMP_ASSERT(!f.sync.send_full_sync(f.game.main_game.data(), f.game.progress.data()));
    }
    PGMP_ASSERT_EQ(f.transport.send_count, sends_before);

    f.transport.connected = false;
    f.sync.on_drink(f.game.local_status.data(), nullptr, nullptr);
    PGMP_ASSERT(!f.sync.send_full_sync(f.game.main_game.data(), f.game.progress.data()));
    PGMP_ASSERT_EQ(f.transport.send_count, sends_before);
}

void test_canonical_host_client_mapping() {
    Fixture f;
    DrinkerState local = make_local_drinker();
    write_drinker_memory(f.game.local_status.data(), local);
    ue::write_mem<int32_t>(f.game.progress.data(), ue::off::Progress_CurrentLP, 11);
    ue::write_mem<int32_t>(f.game.progress.data(), ue::off::Progress_CurrentMaxLP, 13);

    f.transport.role_value = Role::Host;
    MsgAlcoholFullSync host_capture =
        f.sync.capture_alcohol_full_sync(f.game.main_game.data(), f.game.progress.data());
    PGMP_ASSERT_EQ(static_cast<int>(host_capture.slot), static_cast<int>(PlayerSlot::Host));
    PGMP_ASSERT_EQ(host_capture.drinker.lp, 11);
    PGMP_ASSERT_EQ(host_capture.drinker.max_lp, 13);

    f.transport.role_value = Role::Client;
    MsgAlcoholFullSync client_capture =
        f.sync.capture_alcohol_full_sync(f.game.main_game.data(), f.game.progress.data());
    PGMP_ASSERT_EQ(static_cast<int>(client_capture.slot), static_cast<int>(PlayerSlot::Client));

    f.transport.role_value = Role::Host;
    MsgAlcoholFullSync own_echo{};
    own_echo.slot = static_cast<uint8_t>(PlayerSlot::Host);
    own_echo.drinker = make_peer_drinker();
    f.sync.on_alcohol_full_sync(own_echo);
    PGMP_ASSERT_EQ(f.sync.pending_alcohol_syncs(), static_cast<size_t>(0));

    MsgAlcoholFullSync peer_msg{};
    peer_msg.turn = 8;
    peer_msg.slot = static_cast<uint8_t>(PlayerSlot::Client);
    peer_msg.drinker = make_peer_drinker();
    peer_msg.drinker.alcohol_current = 42;
    f.sync.on_alcohol_full_sync(peer_msg);
    PGMP_ASSERT_EQ(f.sync.pending_alcohol_syncs(), static_cast<size_t>(1));
    PGMP_ASSERT_EQ(
        f.sync.apply_pending_reconciliation(f.game.main_game.data(), f.game.progress.data()),
        static_cast<size_t>(1));
    PGMP_ASSERT_EQ(ue::read_mem<int32_t>(f.game.peer_status.data(), ue::off::Status_AlcoholCurrent), 42);
    PGMP_ASSERT_EQ(ue::read_mem<int32_t>(f.game.progress.data(), ue::off::Progress_CurrentLP), 11);

    f.transport.role_value = Role::Client;
    f.sync.on_alcohol_full_sync(peer_msg);
    PGMP_ASSERT_EQ(f.sync.pending_alcohol_syncs(), static_cast<size_t>(0));

    MsgAlcoholFullSync host_peer_msg{};
    host_peer_msg.slot = static_cast<uint8_t>(PlayerSlot::Host);
    host_peer_msg.drinker = make_peer_drinker();
    host_peer_msg.drinker.alcohol_current = 64;
    f.sync.on_alcohol_full_sync(host_peer_msg);
    PGMP_ASSERT_EQ(f.sync.pending_alcohol_syncs(), static_cast<size_t>(1));
    PGMP_ASSERT_EQ(
        f.sync.apply_pending_reconciliation(f.game.main_game.data(), f.game.progress.data()),
        static_cast<size_t>(1));
    PGMP_ASSERT_EQ(ue::read_mem<int32_t>(f.game.peer_status.data(), ue::off::Status_AlcoholCurrent), 64);

    f.ctx.refresh_snapshot();
    PGMP_ASSERT_EQ(f.ctx.snapshot().peer_lp, 17);

    f.transport.sent_alcohol.clear();
    f.transport.send_count = 0;
    f.sync.on_bust(f.game.peer_status.data());
    PGMP_ASSERT_EQ(f.transport.sent_alcohol.size(), static_cast<size_t>(1));
    PGMP_ASSERT_EQ(static_cast<int>(f.transport.sent_alcohol.back().slot),
                   static_cast<int>(PlayerSlot::Host));
    f.sync.on_bust(f.game.local_status.data());
    PGMP_ASSERT_EQ(f.transport.sent_alcohol.size(), static_cast<size_t>(2));
    PGMP_ASSERT_EQ(static_cast<int>(f.transport.sent_alcohol.back().slot),
                   static_cast<int>(PlayerSlot::Client));
}

} // namespace

void run_sync_status_tests() {
    test_capture_all_fields();
    test_reconciliation_all_fields();
    test_bust_propagation_and_status_sync();
    test_reentrancy_queue_and_echo_suppression();
    test_canonical_host_client_mapping();
    std::printf("[PASS] sync_status tests\n");
}
