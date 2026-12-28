#include "../src/game_context.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

using namespace pgmp;

namespace {

void test_require(bool cond, const char* what) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] game context test: %s\n", what);
        std::abort();
    }
}

template <typename T>
void put(std::vector<uint8_t>& buf, size_t offset, const T& value) {
    test_require(offset + sizeof(T) <= buf.size(), "synthetic write within buffer");
    std::memcpy(buf.data() + offset, &value, sizeof(T));
}

void put_ptr(std::vector<uint8_t>& buf, size_t offset, void* ptr) {
    put(buf, offset, ptr);
}

void test_command_queue_drain() {
    GameContext ctx;
    ctx.set_test_mode(true);
    test_require(ctx.test_mode(), "test mode setter");

    test_require(ctx.pending_game_thread_commands() == 0, "queue starts empty");
    test_require(ctx.drain_game_thread_commands() == 0, "drain empty queue returns 0");

    std::vector<int> order;
    ctx.enqueue_game_thread([&]() { order.push_back(1); });
    ctx.enqueue_game_thread([&]() { order.push_back(2); });
    ctx.enqueue_game_thread(std::function<void()>());
    ctx.enqueue_game_thread([&]() { order.push_back(3); });
    test_require(ctx.pending_game_thread_commands() == 3, "three commands queued");
    test_require(ctx.drain_game_thread_commands() == 3, "drain executes three commands");
    test_require(ctx.pending_game_thread_commands() == 0, "queue empty after drain");
    test_require(order.size() == 3 && order[0] == 1 && order[1] == 2 && order[2] == 3,
                 "commands execute in FIFO order");

    int nested = 0;
    ctx.enqueue_game_thread([&]() {
        ctx.enqueue_game_thread([&]() { ++nested; });
    });
    test_require(ctx.drain_game_thread_commands() == 1, "drain executes outer command only");
    test_require(nested == 0, "command enqueued during drain waits for next drain");
    test_require(ctx.pending_game_thread_commands() == 1, "nested command remains queued");
    test_require(ctx.drain_game_thread_commands() == 1, "second drain executes nested command");
    test_require(nested == 1, "nested command ran");

    std::atomic<int> count{0};
    constexpr int kThreads = 4;
    constexpr int kPerThread = 100;
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&]() {
            for (int i = 0; i < kPerThread; ++i) {
                ctx.enqueue_game_thread([&]() { count.fetch_add(1); });
            }
        });
    }
    for (auto& th : threads) th.join();
    test_require(ctx.pending_game_thread_commands() == kThreads * kPerThread,
                 "all concurrent enqueues recorded");
    test_require(ctx.drain_game_thread_commands() == kThreads * kPerThread,
                 "drain executes all concurrent commands");
    test_require(count.load() == kThreads * kPerThread, "all commands ran once");
}

void test_ui_snapshot_cache_isolation() {
    UiSnapshotCache cache;
    const LiveGameSnapshotV2 empty = cache.get();
    test_require(empty.turn == 0 && empty.net_status.empty(), "cache starts default");

    LiveGameSnapshotV2 src{};
    src.net_status = "connected";
    src.turn = 12;
    src.local_coins = 500;
    src.peer_coins = 600;
    src.state_name = "Playing";
    src.local_alcohol = 33;
    src.peer_busted = true;
    src.soul_count = 4;
    src.soul_modifiers.HandLimitBonus = 2;
    src.waiting_peer = true;
    src.waiting_reason = "Waiting for peer";
    cache.update(src);

    src.net_status = "offline";
    src.turn = 99;
    src.local_coins = 0;
    src.state_name = "Mutated";
    src.soul_modifiers.HandLimitBonus = 0;

    const LiveGameSnapshotV2 first = cache.get();
    test_require(first.net_status == "connected", "cached string isolated from source mutation");
    test_require(first.turn == 12, "cached scalar isolated from source mutation");
    test_require(first.local_coins == 500, "cached coins isolated");
    test_require(first.state_name == "Playing", "cached state name isolated");
    test_require(first.soul_modifiers.HandLimitBonus == 2, "cached modifiers isolated");
    test_require(first.peer_busted, "cached bool isolated");
    test_require(first.waiting_peer && first.waiting_reason == "Waiting for peer", "cached waiting fields isolated");

    LiveGameSnapshotV2 copy = cache.get();
    copy.turn = 77;
    copy.net_status = "changed";
    const LiveGameSnapshotV2 second = cache.get();
    test_require(second.turn == 12 && second.net_status == "connected",
                 "returned snapshot copy isolated from cache");
}

void test_live_pointers_and_asset_cache() {
    GameContext ctx;
    int a = 0, b = 0, c = 0, d = 0;
    ctx.set_live_pointers(&a, &b, &c, &d);
    test_require(ctx.main_game_sub() == &a, "main_game_sub pointer cached");
    test_require(ctx.progress_sub() == &b, "progress_sub pointer cached");
    test_require(ctx.soul_sub() == &c, "soul_sub pointer cached");
    test_require(ctx.glass_handler() == &d, "glass_handler pointer cached");

    ctx.set_main_game_sub(nullptr);
    test_require(ctx.main_game_sub() == nullptr, "individual setter updates main_game_sub");

    ctx.clear_asset_caches();
    ctx.cache_drink(101, &a);
    ctx.cache_skill(202, &b);
    ctx.cache_fam_skill(303, &c);
    test_require(ctx.find_drink(101) == &a && ctx.find_skill(202) == &b &&
                 ctx.find_fam_skill(303) == &c, "assets cached by id");
    test_require(ctx.find_drink(999) == nullptr, "unknown drink id returns null");
    ctx.cache_drink(0, &a);
    test_require(ctx.find_drink(0) == nullptr, "zero id ignored");
    ctx.clear_asset_caches();
    test_require(ctx.find_drink(101) == nullptr && ctx.find_skill(202) == nullptr &&
                 ctx.find_fam_skill(303) == nullptr, "clear removes all asset caches");
}

void test_refresh_snapshot_value_only() {
    GameContext ctx;
    ctx.set_test_mode(true);

    std::vector<uint8_t> main_game(0x800, 0);
    std::vector<uint8_t> progress(0x500, 0);
    std::vector<uint8_t> soul(0x340, 0);
    std::vector<uint8_t> glass_handler(0x400, 0);
    std::vector<uint8_t> player(0x400, 0);
    std::vector<uint8_t> bartender(0x400, 0);
    std::vector<uint8_t> local_status(0x200, 0);
    std::vector<uint8_t> peer_status(0x200, 0);
    std::vector<uint8_t> skill_item(0x400, 0);
    std::vector<uint8_t> skill_asset(0x100, 0);
    std::vector<uint8_t> partner_asset(0x400, 0);

    put<int32_t>(main_game, ue::off::MGS_CurrentTurn, 7);
    put_ptr(main_game, ue::off::MGS_Player, player.data());
    put_ptr(main_game, ue::off::MGS_Bartender, bartender.data());
    put_ptr(main_game, ue::off::MGS_GlassHandler, glass_handler.data());
    ue::TArray<void*> deck{};
    deck.Data = nullptr;
    deck.Num = 5;
    deck.Max = 5;
    put(main_game, ue::off::MGS_DrinkDeck, deck);
    ue::TArray<void*> hand{};
    hand.Data = nullptr;
    hand.Num = 2;
    hand.Max = 2;
    put(main_game, ue::off::MGS_PlayerDrinkHand, hand);
    put<int32_t>(main_game, ue::off::MGS_FamRuleGauge, 3);
    put_ptr(main_game, ue::off::MGS_CurrentFamSkill, skill_item.data());
    put_ptr(main_game, ue::off::MGS_LastSuggestedFamSkillPartner, partner_asset.data());

    put_ptr(player, ue::off::Drinker_StatusComp, local_status.data());
    put_ptr(bartender, ue::off::Drinker_StatusComp, peer_status.data());

    put<uint8_t>(local_status, ue::off::Status_bBusted, 0);
    put<int32_t>(local_status, ue::off::Status_AlcoholCurrent, 10);
    put<int32_t>(local_status, ue::off::Status_AlcoholMax, 50);
    put<int32_t>(local_status, ue::off::Status_TotalTP, 3);
    put<uint8_t>(local_status, ue::off::Status_AlcoholState, 2);

    put<uint8_t>(peer_status, ue::off::Status_bBusted, 1);
    put<int32_t>(peer_status, ue::off::Status_AlcoholCurrent, 20);
    put<int32_t>(peer_status, ue::off::Status_AlcoholMax, 60);
    put<int32_t>(peer_status, ue::off::Status_TotalTP, 4);
    put<uint8_t>(peer_status, ue::off::Status_AlcoholState, 4);

    put<int32_t>(progress, ue::off::Progress_CurrentCoins, 123);
    put<int32_t>(progress, ue::off::Progress_CurrentLP, 45);
    put<int32_t>(progress, ue::off::Progress_CurrentSoulVariety, 6);
    ue::TArray<void*> skills{};
    skills.Data = nullptr;
    skills.Num = 4;
    skills.Max = 4;
    put(progress, ue::off::Progress_CurrentSkillItems, skills);

    ue::FBCS_SoulModifierTotals mods{};
    mods.AlcoholMaxBonus = 10;
    mods.FreeChangeCountBonus = 2;
    mods.HandLimitBonus = 1;
    mods.RequiredAlcoholOffset = -5;
    mods.CoinGainedMultiplier = 1.5f;
    mods.Pad = 0x1234u;
    mods.SpecialDrinkRateMultipliersRaw[3] = 9;
    put(soul, ue::off::Soul_ActiveRoundTotals, mods);

    put_ptr(skill_item, ue::off::SkillItem_DataAsset, skill_asset.data());
    put<int32_t>(skill_asset, ue::off::SkillData_SkillItemID, 42);
    put<int32_t>(partner_asset, ue::off::SkillData_SkillItemID, 77);

    ctx.set_live_pointers(main_game.data(), progress.data(), soul.data(), glass_handler.data());
    ctx.set_net_status("connected");
    ctx.set_save_guard_active(true);
    ctx.set_fair_pvp(true);
    ctx.set_hooks_ok(true);
    ctx.set_state_name("SelectGlass");
    ctx.set_peer_coins(77);
    ctx.set_peer_lp(30);
    ctx.set_fam_rule_gauge_max(5);
    ctx.set_waiting_peer(true, "Waiting for Host...");

    ctx.refresh_snapshot();
    LiveGameSnapshotV2 snap = ctx.snapshot();

    test_require(snap.net_status == "connected" && snap.save_guard_active &&
                 snap.fair_pvp && snap.hooks_ok, "snapshot session flags");
    test_require(snap.turn == 7, "snapshot turn");
    test_require(snap.state_name == "SelectGlass", "snapshot state name");
    test_require(snap.local_coins == 123 && snap.peer_coins == 77, "snapshot coins");
    test_require(snap.local_alcohol == 10 && snap.local_alcohol_max == 50 &&
                 snap.local_tp == 3 && snap.local_alcohol_state == 2 &&
                 snap.local_lp == 45 && !snap.local_busted, "snapshot local drinker");
    test_require(snap.peer_alcohol == 20 && snap.peer_alcohol_max == 60 &&
                 snap.peer_tp == 4 && snap.peer_alcohol_state == 4 &&
                 snap.peer_lp == 30 && snap.peer_busted, "snapshot peer drinker");
    test_require(snap.active_fam_rule == 42 && snap.active_fam_rule_partner == 77,
                 "snapshot active fam rule and partner");
    test_require(snap.fam_rule_gauge == 3 && snap.fam_rule_gauge_max == 5,
                 "snapshot fam rule gauge");
    test_require(snap.deck_count == 5 && snap.hand_count == 2 && snap.skill_count == 4,
                 "snapshot deck/hand/skills counts");
    test_require(snap.soul_count == 6, "snapshot soul count");
    test_require(snap.soul_modifiers.AlcoholMaxBonus == 10 &&
                 snap.soul_modifiers.FreeChangeCountBonus == 2 &&
                 snap.soul_modifiers.HandLimitBonus == 1 &&
                 snap.soul_modifiers.RequiredAlcoholOffset == -5 &&
                 snap.soul_modifiers.CoinGainedMultiplier == 1.5f &&
                 snap.soul_modifiers.Pad == 0x1234u &&
                 snap.soul_modifiers.SpecialDrinkRateMultipliersRaw[3] == 9,
                 "snapshot soul modifiers");
    test_require(snap.waiting_peer && snap.waiting_reason == "Waiting for Host...",
                 "snapshot waiting fields");

    // Destroy all synthetic backing memory; cached snapshot must remain intact.
    ctx.set_live_pointers(nullptr, nullptr, nullptr, nullptr);
    std::fill(main_game.begin(), main_game.end(), 0xCCu);
    std::fill(progress.begin(), progress.end(), 0xCCu);
    std::fill(soul.begin(), soul.end(), 0xCCu);
    const LiveGameSnapshotV2 after_free = ctx.snapshot();
    test_require(after_free.turn == 7 && after_free.local_alcohol == 10 &&
                 after_free.net_status == "connected" && after_free.state_name == "SelectGlass",
                 "cached snapshot survives pointer/buffer invalidation");

    ctx.refresh_snapshot();
    const LiveGameSnapshotV2 cleared = ctx.snapshot();
    test_require(cleared.turn == 0 && cleared.local_alcohol == 0 && cleared.soul_count == 0,
                 "refresh with null pointers clears live-coded fields");
    test_require(cleared.net_status == "connected" && cleared.state_name == "SelectGlass",
                 "refresh retains meta fields");

    ctx.set_waiting_peer(false, "ignored");
    ctx.refresh_snapshot();
    const LiveGameSnapshotV2 not_waiting = ctx.snapshot();
    test_require(!not_waiting.waiting_peer && not_waiting.waiting_reason.empty(),
                 "clearing waiting_peer clears reason");
}

} // namespace

void run_game_context_tests() {
    test_command_queue_drain();
    test_ui_snapshot_cache_isolation();
    test_live_pointers_and_asset_cache();
    test_refresh_snapshot_value_only();
    std::printf("[PASS] game context tests\n");
}
