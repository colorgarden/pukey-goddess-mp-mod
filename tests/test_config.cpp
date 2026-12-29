#include "../src/config.hpp"
#include "../src/game_context.hpp"
#include "test_support.hpp"

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

using namespace pgmp;

namespace {

std::string read_file(const std::string& path) {
    std::ifstream in(path);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

void test_v2_full_roundtrip() {
    pgmp_test::TempDir dir("pgmp_config_v2");
    const std::string path = dir.file("pukey_mp.ini").string();

    ModConfig cfg{};
    cfg.config_version = 2;
    cfg.net.role = Role::Client;
    cfg.net.host = "192.168.1.42";
    cfg.net.port = 31337;
    cfg.net.player_name = "RoundTrip";
    cfg.net.auto_reconnect = false;
    cfg.net.wait_timeout_ms = 12345;
    cfg.sync_board = false;
    cfg.sync_cards = false;
    cfg.sync_coins = false;
    cfg.sync_coin_flip = false;
    cfg.sync_fam_rules = false;
    cfg.sync_alcohol = false;
    cfg.sync_souls = false;
    cfg.fair_pvp = false;
    cfg.save_guard = false;
    cfg.save_mode = SaveIsolationMode::Block;
    cfg.mp_save_folder = "Custom_MP";
    cfg.fallback_ai_on_timeout = false;
    cfg.show_overlay_on_start = false;

    PGMP_ASSERT(save_config_ini(path, cfg));

    const std::string text = read_file(path);
    PGMP_ASSERT(text.find("[Meta]") != std::string::npos);
    PGMP_ASSERT(text.find("ConfigVersion=2") != std::string::npos);
    PGMP_ASSERT(text.find("[Network]") != std::string::npos);
    PGMP_ASSERT(text.find("[Gameplay]") != std::string::npos);
    PGMP_ASSERT(text.find("[Isolation]") != std::string::npos);
    PGMP_ASSERT(text.find("SyncBoard=0") != std::string::npos);
    PGMP_ASSERT(text.find("SyncCards=0") != std::string::npos);
    PGMP_ASSERT(text.find("SyncCoins=0") != std::string::npos);
    PGMP_ASSERT(text.find("SyncCoinFlip=0") != std::string::npos);
    PGMP_ASSERT(text.find("SyncFamRules=0") != std::string::npos);
    PGMP_ASSERT(text.find("SyncAlcohol=0") != std::string::npos);
    PGMP_ASSERT(text.find("SyncSouls=0") != std::string::npos);
    PGMP_ASSERT(text.find("FairPvP=0") != std::string::npos);
    PGMP_ASSERT(text.find("SaveGuard=0") != std::string::npos);
    PGMP_ASSERT(text.find("SaveMode=block") != std::string::npos);
    PGMP_ASSERT(text.find("MPSaveFolder=Custom_MP") != std::string::npos);

    const ModConfig loaded = load_config_ini(path);
    PGMP_ASSERT_EQ(loaded.config_version, 2);
    PGMP_ASSERT_EQ(loaded.net.role, Role::Client);
    PGMP_ASSERT_EQ(loaded.net.host, std::string("192.168.1.42"));
    PGMP_ASSERT_EQ(loaded.net.port, uint16_t{31337});
    PGMP_ASSERT_EQ(loaded.net.player_name, std::string("RoundTrip"));
    PGMP_ASSERT_EQ(loaded.net.auto_reconnect, false);
    PGMP_ASSERT_EQ(loaded.net.wait_timeout_ms, 12345);
    PGMP_ASSERT_EQ(loaded.sync_board, false);
    PGMP_ASSERT_EQ(loaded.sync_cards, false);
    PGMP_ASSERT_EQ(loaded.sync_coins, false);
    PGMP_ASSERT_EQ(loaded.sync_coin_flip, false);
    PGMP_ASSERT_EQ(loaded.sync_fam_rules, false);
    PGMP_ASSERT_EQ(loaded.sync_alcohol, false);
    PGMP_ASSERT_EQ(loaded.sync_souls, false);
    PGMP_ASSERT_EQ(loaded.fair_pvp, false);
    PGMP_ASSERT_EQ(loaded.save_guard, false);
    PGMP_ASSERT(loaded.save_mode == SaveIsolationMode::Block);
    PGMP_ASSERT_EQ(loaded.mp_save_folder, std::string("Custom_MP"));
    PGMP_ASSERT_EQ(loaded.fallback_ai_on_timeout, false);
    PGMP_ASSERT_EQ(loaded.show_overlay_on_start, false);
}

void test_v1_migration_preserves_old_fields() {
    pgmp_test::TempDir dir("pgmp_config_v1");
    const std::string path = dir.file("pukey_mp_v1.ini").string();

    {
        std::ofstream out(path, std::ios::trunc);
        PGMP_ASSERT(out.is_open());
        out << "; legacy v1 config\n"
            << "[Network]\n"
            << "Mode=client\n"
            << "Host=10.0.0.5\n"
            << "Port=28000\n"
            << "PlayerName=Veteran\n"
            << "AutoReconnect=0\n"
            << "WaitTimeoutMs=20000\n\n"
            << "[Gameplay]\n"
            << "SyncBoard=0\n"
            << "SyncCoinFlip=0\n"
            << "SyncFamRules=0\n"
            << "SyncAlcohol=0\n"
            << "FallbackToAIOnTimeout=0\n"
            << "ShowOverlayOnStart=0\n";
    }

    const ModConfig migrated = load_config_ini(path);
    PGMP_ASSERT_EQ(migrated.config_version, 2);
    PGMP_ASSERT_EQ(migrated.net.role, Role::Client);
    PGMP_ASSERT_EQ(migrated.net.host, std::string("10.0.0.5"));
    PGMP_ASSERT_EQ(migrated.net.port, uint16_t{28000});
    PGMP_ASSERT_EQ(migrated.net.player_name, std::string("Veteran"));
    PGMP_ASSERT_EQ(migrated.net.auto_reconnect, false);
    PGMP_ASSERT_EQ(migrated.net.wait_timeout_ms, 20000);
    PGMP_ASSERT_EQ(migrated.sync_board, false);
    PGMP_ASSERT_EQ(migrated.sync_coin_flip, false);
    PGMP_ASSERT_EQ(migrated.sync_fam_rules, false);
    PGMP_ASSERT_EQ(migrated.sync_alcohol, false);
    PGMP_ASSERT_EQ(migrated.fallback_ai_on_timeout, false);
    PGMP_ASSERT_EQ(migrated.show_overlay_on_start, false);

    PGMP_ASSERT_EQ(migrated.sync_cards, true);
    PGMP_ASSERT_EQ(migrated.sync_coins, true);
    PGMP_ASSERT_EQ(migrated.sync_souls, true);
    PGMP_ASSERT_EQ(migrated.fair_pvp, true);
    PGMP_ASSERT_EQ(migrated.save_guard, true);
    PGMP_ASSERT(migrated.save_mode == SaveIsolationMode::Redirect);
    PGMP_ASSERT_EQ(migrated.mp_save_folder, std::string("SaveGames_MP"));

    const std::string upgraded_path = dir.file("pukey_mp_v2.ini").string();
    PGMP_ASSERT(save_config_ini(upgraded_path, migrated));
    const std::string upgraded = read_file(upgraded_path);
    PGMP_ASSERT(upgraded.find("ConfigVersion=2") != std::string::npos);
    PGMP_ASSERT(upgraded.find("SaveGuard=1") != std::string::npos);
    PGMP_ASSERT(upgraded.find("SaveMode=redirect") != std::string::npos);
    PGMP_ASSERT(upgraded.find("MPSaveFolder=SaveGames_MP") != std::string::npos);
    PGMP_ASSERT(upgraded.find("SyncCards=1") != std::string::npos);
    PGMP_ASSERT(upgraded.find("SyncCoins=1") != std::string::npos);
    PGMP_ASSERT(upgraded.find("SyncSouls=1") != std::string::npos);
    PGMP_ASSERT(upgraded.find("FairPvP=1") != std::string::npos);

    const ModConfig reloaded = load_config_ini(upgraded_path);
    PGMP_ASSERT_EQ(reloaded.sync_cards, true);
    PGMP_ASSERT_EQ(reloaded.sync_coins, true);
    PGMP_ASSERT_EQ(reloaded.sync_souls, true);
    PGMP_ASSERT_EQ(reloaded.fair_pvp, true);
    PGMP_ASSERT_EQ(reloaded.save_guard, true);
    PGMP_ASSERT(reloaded.save_mode == SaveIsolationMode::Redirect);
    PGMP_ASSERT_EQ(reloaded.mp_save_folder, std::string("SaveGames_MP"));
}

void test_save_mode_roundtrip_and_legacy_defaults() {
    pgmp_test::TempDir dir("pgmp_config_save_mode");

    const std::string redirect_path = dir.file("redirect.ini").string();
    ModConfig redirect_cfg{};
    redirect_cfg.save_mode = SaveIsolationMode::Redirect;
    redirect_cfg.mp_save_folder = "SaveGames_MP";
    PGMP_ASSERT(save_config_ini(redirect_path, redirect_cfg));
    const std::string redirect_text = read_file(redirect_path);
    PGMP_ASSERT(redirect_text.find("SaveMode=redirect") != std::string::npos);
    PGMP_ASSERT(redirect_text.find("MPSaveFolder=SaveGames_MP") != std::string::npos);
    const ModConfig redirect_loaded = load_config_ini(redirect_path);
    PGMP_ASSERT(redirect_loaded.save_mode == SaveIsolationMode::Redirect);
    PGMP_ASSERT_EQ(redirect_loaded.mp_save_folder, std::string("SaveGames_MP"));

    const std::string block_path = dir.file("block.ini").string();
    ModConfig block_cfg{};
    block_cfg.save_mode = SaveIsolationMode::Block;
    block_cfg.mp_save_folder = "Alt_MP_Saves";
    PGMP_ASSERT(save_config_ini(block_path, block_cfg));
    const std::string block_text = read_file(block_path);
    PGMP_ASSERT(block_text.find("SaveMode=block") != std::string::npos);
    PGMP_ASSERT(block_text.find("MPSaveFolder=Alt_MP_Saves") != std::string::npos);
    const ModConfig block_loaded = load_config_ini(block_path);
    PGMP_ASSERT(block_loaded.save_mode == SaveIsolationMode::Block);
    PGMP_ASSERT_EQ(block_loaded.mp_save_folder, std::string("Alt_MP_Saves"));

    const std::string legacy_path = dir.file("legacy_v2.ini").string();
    {
        std::ofstream out(legacy_path, std::ios::trunc);
        PGMP_ASSERT(out.is_open());
        out << "[Meta]\nConfigVersion=2\n\n[Isolation]\nSaveGuard=1\n";
    }
    const ModConfig legacy = load_config_ini(legacy_path);
    PGMP_ASSERT(legacy.save_mode == SaveIsolationMode::Redirect);
    PGMP_ASSERT_EQ(legacy.mp_save_folder, std::string("SaveGames_MP"));
}

void test_ui_snapshot_cache_read_isolation() {
    GameContext ctx;
    ctx.set_test_mode(false);
    ctx.set_module_base(0);

    void* bogus = reinterpret_cast<void*>(static_cast<uintptr_t>(0x1000));
    ctx.set_live_pointers(bogus, bogus, bogus, bogus);
    ctx.set_net_status("connected");
    ctx.set_save_guard_active(true);
    ctx.set_fair_pvp(true);
    ctx.set_state_name("Playing");
    ctx.set_waiting_peer(true, "Waiting for peer");

    ctx.refresh_snapshot();

    const LiveGameSnapshotV2 refreshed = ctx.snapshot();
    PGMP_ASSERT_EQ(refreshed.net_status, std::string("connected"));
    PGMP_ASSERT_EQ(refreshed.save_guard_active, true);
    PGMP_ASSERT_EQ(refreshed.fair_pvp, true);
    PGMP_ASSERT_EQ(refreshed.state_name, std::string("Playing"));
    PGMP_ASSERT_EQ(refreshed.waiting_peer, true);
    PGMP_ASSERT_EQ(refreshed.waiting_reason, std::string("Waiting for peer"));
    PGMP_ASSERT_EQ(refreshed.turn, int32_t{0});
    PGMP_ASSERT_EQ(refreshed.deck_count, int32_t{0});
    PGMP_ASSERT_EQ(refreshed.soul_count, int32_t{0});
    PGMP_ASSERT(ctx.main_game_sub() == bogus);
    PGMP_ASSERT_EQ(ctx.module_base(), uintptr_t{0});

    LiveGameSnapshotV2 crafted{};
    crafted.net_status = "client";
    crafted.save_guard_active = true;
    crafted.fair_pvp = true;
    crafted.hooks_ok = true;
    crafted.turn = 4;
    crafted.state_name = "SelectGlass";
    crafted.local_coins = 111;
    crafted.peer_coins = 222;
    crafted.local_alcohol = 3;
    crafted.local_alcohol_max = 10;
    crafted.local_tp = 5;
    crafted.local_lp = 7;
    crafted.local_busted = true;
    crafted.peer_alcohol = 6;
    crafted.peer_alcohol_max = 12;
    crafted.peer_tp = 8;
    crafted.peer_lp = 9;
    crafted.peer_busted = false;
    crafted.active_fam_rule = 12;
    crafted.active_fam_rule_partner = 34;
    crafted.fam_rule_gauge = 2;
    crafted.fam_rule_gauge_max = 5;
    crafted.deck_count = 20;
    crafted.hand_count = 4;
    crafted.skill_count = 3;
    crafted.soul_count = 6;
    crafted.soul_modifiers.HandLimitBonus = 2;
    crafted.waiting_peer = false;

    ctx.publish_snapshot(crafted);
    const LiveGameSnapshotV2 read = ctx.snapshot();
    PGMP_ASSERT_EQ(read.net_status, std::string("client"));
    PGMP_ASSERT_EQ(read.turn, int32_t{4});
    PGMP_ASSERT_EQ(read.local_coins, int32_t{111});
    PGMP_ASSERT_EQ(read.peer_coins, int32_t{222});
    PGMP_ASSERT_EQ(read.local_alcohol, int32_t{3});
    PGMP_ASSERT_EQ(read.local_tp, int32_t{5});
    PGMP_ASSERT_EQ(read.local_lp, int32_t{7});
    PGMP_ASSERT_EQ(read.local_busted, true);
    PGMP_ASSERT_EQ(read.active_fam_rule, int32_t{12});
    PGMP_ASSERT_EQ(read.active_fam_rule_partner, int32_t{34});
    PGMP_ASSERT_EQ(read.deck_count, int32_t{20});
    PGMP_ASSERT_EQ(read.hand_count, int32_t{4});
    PGMP_ASSERT_EQ(read.skill_count, int32_t{3});
    PGMP_ASSERT_EQ(read.soul_count, int32_t{6});
    PGMP_ASSERT_EQ(read.soul_modifiers.HandLimitBonus, int32_t{2});

    crafted.turn = 99;
    crafted.net_status = "mutated";
    const LiveGameSnapshotV2 still = ctx.snapshot();
    PGMP_ASSERT_EQ(still.turn, int32_t{4});
    PGMP_ASSERT_EQ(still.net_status, std::string("client"));

    crafted.turn = 77;
    crafted.net_status = "cached";
    UiSnapshotCache cache;
    cache.update(crafted);
    crafted.turn = 123;
    crafted.net_status = "changed";
    const LiveGameSnapshotV2 cached = cache.get();
    PGMP_ASSERT_EQ(cached.turn, int32_t{77});
    PGMP_ASSERT_EQ(cached.net_status, std::string("cached"));
    PGMP_ASSERT(ctx.main_game_sub() == bogus);
}

void test_parse_host_port() {
    uint16_t port = 27420;
    std::string host = "colorgarden.top:25565";
    PGMP_ASSERT(parse_host_port(host, port));
    PGMP_ASSERT_EQ(host, std::string("colorgarden.top"));
    PGMP_ASSERT_EQ(port, uint16_t{25565});

    host = "  colorgarden.top  ";
    port = 25565;
    PGMP_ASSERT(!parse_host_port(host, port));
    PGMP_ASSERT_EQ(host, std::string("colorgarden.top"));
    PGMP_ASSERT_EQ(port, uint16_t{25565});

    host = "127.0.0.1";
    port = 1234;
    PGMP_ASSERT(!parse_host_port(host, port));
    PGMP_ASSERT_EQ(host, std::string("127.0.0.1"));
    PGMP_ASSERT_EQ(port, uint16_t{1234});

    host = "[::1]:30000";
    port = 1;
    PGMP_ASSERT(parse_host_port(host, port));
    PGMP_ASSERT_EQ(host, std::string("::1"));
    PGMP_ASSERT_EQ(port, uint16_t{30000});

    host = "::1";
    port = 1234;
    PGMP_ASSERT(!parse_host_port(host, port));
    PGMP_ASSERT_EQ(host, std::string("::1"));
    PGMP_ASSERT_EQ(port, uint16_t{1234});

    host = "colorgarden.top:99999";
    port = 1234;
    PGMP_ASSERT(!parse_host_port(host, port));
    PGMP_ASSERT_EQ(port, uint16_t{1234});
}

} // namespace

void run_config_tests() {
    test_v2_full_roundtrip();
    test_v1_migration_preserves_old_fields();
    test_save_mode_roundtrip_and_legacy_defaults();
    test_ui_snapshot_cache_read_isolation();
    test_parse_host_port();
    std::printf("[PASS] config tests\n");
}
