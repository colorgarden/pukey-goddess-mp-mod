// allow: SIZE_OK — S1-S4 reusable end-to-end scenarios share synthetic UE fixtures and real TCP helpers.
#include "scenarios.hpp"
#include "test_support.hpp"

#include "../src/game_context.hpp"
#include "../src/hook.hpp"
#include "../src/hook_manifest.hpp"
#include "../src/net_tcp.hpp"
#include "../src/protocol.hpp"
#include "../src/remote_apply_guard.hpp"
#include "../src/save_isolation.hpp"
#include "../src/save_path.hpp"
#include "../src/save_sandbox.hpp"
#include "../src/socket_ops.hpp"
#include "../src/stream_decoder.hpp"
#include "../src/sync_cards.hpp"
#include "../src/sync_economy.hpp"
#include "../src/sync_rules.hpp"
#include "../src/sync_souls.hpp"
#include "../src/sync_state.hpp"
#include "../src/sync_status.hpp"
#include "../src/ue_types.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace pgmp;

namespace {

constexpr int kConnectTimeoutMs = 4000;
constexpr int kPacketTimeoutMs = 4000;

uint64_t scenario_now_ms() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

template <typename Predicate>
bool wait_until(Predicate pred, int timeout_ms) {
    const uint64_t deadline = scenario_now_ms() + static_cast<uint64_t>(timeout_ms);
    while (scenario_now_ms() < deadline) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return pred();
}

uint16_t reserve_free_port() {
    int s = ::socket(AF_INET, SOCK_STREAM, 0);
    PGMP_ASSERT(s >= 0);
    int one = 1;
    (void)setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    PGMP_ASSERT(::bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
    socklen_t len = sizeof(addr);
    PGMP_ASSERT(::getsockname(s, reinterpret_cast<sockaddr*>(&addr), &len) == 0);
    const uint16_t port = ntohs(addr.sin_port);
    ::close(s);
    return port;
}

NativeSocket connect_raw(uint16_t port) {
    std::atomic<bool> running{true};
    std::string err;
    NativeSocket s = connect_tcp("127.0.0.1", port, 2000, running, &err);
    PGMP_ASSERT(s != kInvalidSocket);
    return s;
}

bool send_all_raw(NativeSocket s, const void* data, size_t len) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    size_t sent = 0;
    const uint64_t deadline = scenario_now_ms() + 3000;
    while (sent < len && scenario_now_ms() < deadline) {
        int n = send_socket(s, bytes + sent, len - sent);
        if (n > 0) {
            sent += static_cast<size_t>(n);
        } else if (n < 0 && socket_would_block(socket_last_error())) {
            if (wait_writable(s, 50) < 0) return false;
        } else {
            return false;
        }
    }
    return sent == len;
}

bool recv_packet_raw(NativeSocket s, StreamDecoder& decoder, DecodedPacket& out, int timeout_ms) {
    const uint64_t deadline = scenario_now_ms() + static_cast<uint64_t>(timeout_ms);
    while (scenario_now_ms() < deadline) {
        if (decoder.next(out, nullptr)) return true;
        int ready = wait_readable(s, 50);
        if (ready < 0) return false;
        if (ready > 0) {
            uint8_t buf[4096];
            int n = recv_socket(s, buf, sizeof(buf));
            if (n > 0) {
                decoder.feed(buf, static_cast<size_t>(n));
            } else if (n == 0) {
                return false;
            } else if (!socket_would_block(socket_last_error())) {
                return false;
            }
        }
    }
    return decoder.next(out, nullptr);
}

class Inbox {
public:
    void push(const DecodedPacket& pkt) {
        {
            std::lock_guard<std::mutex> lk(mtx_);
            queue_.push_back(pkt);
        }
        cv_.notify_one();
    }

    bool wait_pop(DecodedPacket& out, int timeout_ms) {
        std::unique_lock<std::mutex> lk(mtx_);
        if (!cv_.wait_for(lk, std::chrono::milliseconds(timeout_ms),
                          [&]() { return !queue_.empty(); })) {
            return false;
        }
        out = queue_.front();
        queue_.pop_front();
        return true;
    }

    size_t size() const {
        std::lock_guard<std::mutex> lk(mtx_);
        return queue_.size();
    }

    void clear() {
        std::lock_guard<std::mutex> lk(mtx_);
        queue_.clear();
    }

private:
    mutable std::mutex mtx_;
    std::condition_variable cv_;
    std::deque<DecodedPacket> queue_;
};

void reset_global_context() {
    GameContext& ctx = GameContext::instance();
    ctx.drain_game_thread_commands();
    ctx.set_test_mode(true);
    ctx.set_module_base(0);
    ctx.clear_asset_caches();
    ctx.set_live_pointers(nullptr, nullptr, nullptr, nullptr);
    ctx.set_save_guard_active(false);
    ctx.set_net_status("offline");
    ctx.set_fair_pvp(false);
    ctx.set_hooks_ok(false);
    ctx.set_waiting_peer(false, "");
    ctx.set_state_name("");
    ctx.set_peer_coins(0);
    ctx.set_peer_lp(0);
    ctx.set_fam_rule_gauge_max(0);
    ctx.refresh_snapshot();
    PGMP_ASSERT(!is_remote_apply_active());
    PGMP_ASSERT_EQ(remote_apply_depth(), 0);
}

template <typename T>
void put_array_raw(uint8_t* base, uintptr_t offset, T* data, int32_t num) {
    ue::TArray<T> arr{};
    arr.Data = data;
    arr.Num = num;
    arr.Max = num;
    ue::write_mem<ue::TArray<T>>(base, offset, arr);
}

void set_main_game_flags(std::vector<uint8_t>& main_game, int32_t cool_off, uint8_t recover,
                         uint8_t reverse, uint8_t cheer) {
    ue::write_mem<int32_t>(main_game.data(), ue::off::MGS_CoolOffAlcoholOverride, cool_off);
    ue::write_mem<uint8_t>(main_game.data(), ue::off::MGS_bIsRecoverCoinFlip, recover);
    ue::write_mem<uint8_t>(main_game.data(), ue::off::MGS_bIsReverseGlassSelect, reverse);
    ue::write_mem<uint8_t>(main_game.data(), ue::off::MGS_bIsFinished1stCheer, cheer);
}

ue::FBCS_SoulModifierTotals make_soul_totals(int32_t seed, float multiplier) {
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

ue::FBCS_SoulModifierTotals neutral_soul_totals() {
    ue::FBCS_SoulModifierTotals t{};
    t.CoinGainedMultiplier = 1.0f;
    return t;
}

void write_soul_totals(std::vector<uint8_t>& soul, uint32_t passive_seed, float passive_mult,
                       uint32_t active_seed, float active_mult) {
    const ue::FBCS_SoulModifierTotals passive =
        make_soul_totals(static_cast<int32_t>(passive_seed), passive_mult);
    const ue::FBCS_SoulModifierTotals active =
        make_soul_totals(static_cast<int32_t>(active_seed), active_mult);
    ue::write_mem<ue::FBCS_SoulModifierTotals>(soul.data(), ue::off::Soul_CachedPassiveTotals,
                                               passive);
    ue::write_mem<ue::FBCS_SoulModifierTotals>(soul.data(), ue::off::Soul_ActiveRoundTotals,
                                               active);
}

void write_soul_pairs(std::vector<uint8_t>& soul, std::vector<int32_t>& storage,
                      const std::vector<int32_t>& pairs) {
    storage = pairs;
    ue::TArray<int32_t> arr{};
    arr.Data = storage.empty() ? nullptr : storage.data();
    arr.Num = static_cast<int32_t>(storage.size());
    arr.Max = arr.Num;
    ue::write_mem<ue::TArray<int32_t>>(soul.data(), ue::off::Soul_AcquiredSoulCounts, arr);
}

void write_drinker_status(std::vector<uint8_t>& status, const DrinkerState& d) {
    ue::write_mem<uint8_t>(status.data(), ue::off::Status_bBusted, d.busted);
    ue::write_mem<uint8_t>(status.data(), ue::off::Status_AlcoholState, d.alcohol_state);
    ue::write_mem<int32_t>(status.data(), ue::off::Status_AlcoholCurrent, d.alcohol_current);
    ue::write_mem<int32_t>(status.data(), ue::off::Status_AlcoholPrevious, d.alcohol_previous);
    ue::write_mem<int32_t>(status.data(), ue::off::Status_AlcoholMax, d.alcohol_max);
    ue::write_mem<float>(status.data(), ue::off::Status_AlcoholPercent, d.alcohol_percent);
    ue::write_mem<int32_t>(status.data(), ue::off::Status_Level, d.level);
    ue::write_mem<int32_t>(status.data(), ue::off::Status_TotalTP, d.total_tp);
    ue::write_mem<int32_t>(status.data(), ue::off::Status_TotalAlcoholConsumed,
                           d.total_alcohol_consumed);
    ue::write_mem<uint8_t>(status.data(), ue::off::Status_LastDrinkAlcoholPower,
                           static_cast<uint8_t>(d.last_drink_power));
}

DrinkerState read_drinker_status(const std::vector<uint8_t>& status) {
    DrinkerState d{};
    d.busted = ue::read_mem<uint8_t>(status.data(), ue::off::Status_bBusted) != 0 ? 1u : 0u;
    d.alcohol_state = ue::read_mem<uint8_t>(status.data(), ue::off::Status_AlcoholState);
    d.alcohol_current = ue::read_mem<int32_t>(status.data(), ue::off::Status_AlcoholCurrent);
    d.alcohol_previous = ue::read_mem<int32_t>(status.data(), ue::off::Status_AlcoholPrevious);
    d.alcohol_max = ue::read_mem<int32_t>(status.data(), ue::off::Status_AlcoholMax);
    d.alcohol_percent = ue::read_mem<float>(status.data(), ue::off::Status_AlcoholPercent);
    d.level = ue::read_mem<int32_t>(status.data(), ue::off::Status_Level);
    d.total_tp = ue::read_mem<int32_t>(status.data(), ue::off::Status_TotalTP);
    d.total_alcohol_consumed =
        ue::read_mem<int32_t>(status.data(), ue::off::Status_TotalAlcoholConsumed);
    d.last_drink_power = static_cast<int32_t>(
        ue::read_mem<uint8_t>(status.data(), ue::off::Status_LastDrinkAlcoholPower));
    return d;
}

void write_progress_lp(std::vector<uint8_t>& progress, int32_t lp, int32_t max_lp) {
    ue::write_mem<int32_t>(progress.data(), ue::off::Progress_CurrentLP, lp);
    ue::write_mem<int32_t>(progress.data(), ue::off::Progress_CurrentMaxLP, max_lp);
}

void write_progress_coins(std::vector<uint8_t>& progress, int32_t coins) {
    ue::write_mem<int32_t>(progress.data(), ue::off::Progress_CurrentCoins, coins);
}

int32_t read_progress_coins(const std::vector<uint8_t>& progress) {
    return ue::read_mem<int32_t>(progress.data(), ue::off::Progress_CurrentCoins);
}

int32_t read_soul_bonus(const std::vector<uint8_t>& soul) {
    return ue::read_mem<int32_t>(soul.data(), ue::off::Soul_ActiveRoundTotals);
}


struct SharedAssets {
    std::vector<uint8_t> drinks[4];
    std::vector<uint8_t> skill_assets[2];
    std::vector<uint8_t> skill_items[2];
    std::vector<uint8_t> fam_assets[2];

    SharedAssets() {
        for (int i = 0; i < 4; ++i) {
            drinks[i].assign(0x80, 0);
            ue::write_mem<int32_t>(drinks[i].data(), ue::off::DrinkData_DrinkID, 101 + i);
            ue::write_mem<int32_t>(drinks[i].data(), ue::off::DrinkData_Alcohol, 10 + i * 10);
        }
        for (int i = 0; i < 2; ++i) {
            skill_assets[i].assign(0x80, 0);
            ue::write_mem<int32_t>(skill_assets[i].data(), ue::off::SkillData_SkillItemID,
                                   501 + i);
            skill_items[i].assign(0x320, 0);
            ue::write_mem<void*>(skill_items[i].data(), ue::off::SkillItem_DataAsset,
                                 skill_assets[i].data());
            fam_assets[i].assign(0x400, 0);
            ue::write_mem<int32_t>(fam_assets[i].data(), ue::off::SkillData_SkillItemID,
                                   701 + i);
        }
    }

    void cache_in_context() {
        GameContext& ctx = GameContext::instance();
        for (int i = 0; i < 4; ++i) ctx.cache_drink(101 + i, drinks[i].data());
        for (int i = 0; i < 2; ++i) ctx.cache_skill(501 + i, skill_items[i].data());
        for (int i = 0; i < 2; ++i) ctx.cache_fam_skill(701 + i, fam_assets[i].data());
    }
};

void init_glass_fixture(std::vector<uint8_t>& glass, void* drink, float multiplier,
                        uint8_t flags) {
    ue::write_mem<void*>(glass.data(), ue::off::Glass_DrinkData, drink);
    ue::write_mem<float>(glass.data(), ue::off::Glass_EffectToDrink, multiplier);
    ue::write_mem<uint8_t>(glass.data(), ue::off::Glass_bIsOpenedToPlayer,
                           (flags & 1u) != 0 ? 1u : 0u);
    ue::write_mem<uint8_t>(glass.data(), ue::off::Glass_bIsKnownToPlayer,
                           (flags & 2u) != 0 ? 1u : 0u);
    ue::write_mem<uint8_t>(glass.data(), ue::off::Glass_bIsKnownToBartender,
                           (flags & 4u) != 0 ? 1u : 0u);
    ue::write_mem<void*>(glass.data(), ue::off::Glass_SelectedBy, nullptr);
}

int32_t drink_id_of_ptr(const void* ptr) {
    return ue::read_mem<int32_t>(ptr, ue::off::DrinkData_DrinkID);
}

int32_t skill_id_of_item(const void* item) {
    void* asset = ue::read_mem<void*>(item, ue::off::SkillItem_DataAsset);
    return asset ? ue::read_mem<int32_t>(asset, ue::off::SkillData_SkillItemID) : 0;
}

class ScenarioSide {
public:
    ScenarioSide(Role in_role, uint16_t port, std::string in_name, SharedAssets& in_assets)
        : assets_(&in_assets),
          role_(in_role),
          cards_(&peer_),
          economy_(&peer_),
          rules_(&peer_),
          status_(status_ctx_, peer_),
          souls_(&peer_) {
        init_memory(in_assets);
        cfg_.role = in_role;
        cfg_.host = "127.0.0.1";
        cfg_.port = port;
        cfg_.player_name = std::move(in_name);
        cfg_.auto_reconnect = false;
        peer_.set_packet_callback([this](const DecodedPacket& pkt) { inbox_.push(pkt); });
    }

    void activate() {
        GameContext& ctx = GameContext::instance();
        ctx.set_test_mode(true);
        ctx.set_module_base(0);
        ctx.set_live_pointers(main_game.data(), progress.data(), soul.data(),
                              glass_handler.data());
    }

    bool start() { return peer_.start(cfg_); }
    void stop() { peer_.stop(); }

    void apply_packet(const DecodedPacket& pkt) {
        activate();
        GameContext& global = GameContext::instance();
        switch (pkt.type) {
            case MsgType::DeckSync:
            case MsgType::BoardSync:
            case MsgType::CoinFlip:
            case MsgType::GlassSelect:
            case MsgType::DrinkPlayed:
            case MsgType::DeckMutation:
            case MsgType::CardInventorySync:
            case MsgType::TrickUsed:
            case MsgType::TrickCanceled:
            case MsgType::CardStateSync:
                cards_.handle_packet(pkt, canonical);
                global.drain_game_thread_commands();
                break;
            case MsgType::CoinSync:
                economy_.handle_packet(pkt, canonical);
                break;
            case MsgType::RuleStateSync:
            case MsgType::FamSkillSync:
                rules_.handle_packet(pkt, canonical);
                break;
            case MsgType::SoulSync:
                souls_.handle_packet(pkt, canonical);
                break;
            case MsgType::AlcoholFullSync: {
                MsgAlcoholFullSync msg{};
                if (decode_message(pkt, MsgType::AlcoholFullSync, msg)) {
                    status_.on_alcohol_full_sync(msg);
                    status_.apply_pending_reconciliation(main_game.data(), progress.data());
                    update_canonical_alcohol(msg);
                }
                break;
            }
            case MsgType::StatusSync: {
                MsgStatusSync msg{};
                if (decode_message(pkt, MsgType::StatusSync, msg)) {
                    status_.on_status_sync(msg);
                    status_.apply_pending_reconciliation(main_game.data(), progress.data());
                    update_canonical_status(msg, PlayerSlot::Client);
                }
                break;
            }
            case MsgType::FullStateSnapshot: {
                CanonicalMatchState snap{};
                if (decode_full_snapshot(pkt, snap)) {
                    received_snapshot = snap;
                    has_received_snapshot = true;
                    canonical = snap;
                }
                break;
            }
            default:
                break;
        }
    }

    void update_canonical_alcohol(const MsgAlcoholFullSync& msg) {
        DrinkerFullState d{};
        d.busted = msg.drinker.busted != 0;
        d.alcohol_current = msg.drinker.alcohol_current;
        d.alcohol_previous = msg.drinker.alcohol_previous;
        d.alcohol_max = msg.drinker.alcohol_max;
        d.alcohol_percent = msg.drinker.alcohol_percent;
        d.level = msg.drinker.level;
        d.total_tp = msg.drinker.total_tp;
        d.total_alcohol_consumed = msg.drinker.total_alcohol_consumed;
        d.alcohol_state = msg.drinker.alcohol_state;
        d.last_drink_power = msg.drinker.last_drink_power;
        d.lp = msg.drinker.lp;
        d.max_lp = msg.drinker.max_lp;
        if (msg.slot == static_cast<uint8_t>(PlayerSlot::Host)) {
            canonical.host_drinker = d;
        } else {
            canonical.client_drinker = d;
        }
        canonical.cool_off_override = msg.cool_off_override;
        canonical.is_recover_coin_flip = msg.is_recover_coin_flip;
        canonical.is_reverse_glass_select = msg.is_reverse_glass_select;
        canonical.is_finished_1st_cheer = msg.is_finished_1st_cheer;
    }

    static void update_canonical_status(CanonicalMatchState& canonical, const MsgStatusSync& msg,
                                        PlayerSlot sender) {
        DrinkerFullState& d = sender == PlayerSlot::Host ? canonical.host_drinker
                                                          : canonical.client_drinker;
        d.alcohol_current = msg.sender_alcohol;
        d.alcohol_max = msg.sender_alcohol_max;
        d.total_tp = msg.sender_tp;
        d.busted = msg.sender_busted != 0;
    }

    void update_canonical_status(const MsgStatusSync& msg, PlayerSlot sender) {
        update_canonical_status(canonical, msg, sender);
    }

    SharedAssets* assets_ = nullptr;
    Role role_ = Role::Host;
    GameContext status_ctx_;
    TcpPeer peer_;
    Inbox inbox_;
    SyncCards cards_;
    SyncEconomy economy_;
    SyncRules rules_;
    SyncStatus status_;
    SyncSouls souls_;
    NetConfig cfg_{};

    std::vector<uint8_t> main_game;
    std::vector<uint8_t> progress;
    std::vector<uint8_t> soul;
    std::vector<uint8_t> glass_handler;
    std::vector<uint8_t> player;
    std::vector<uint8_t> bartender;
    std::vector<uint8_t> local_status;
    std::vector<uint8_t> peer_status;
    std::vector<uint8_t> glasses[3];
    std::array<void*, 4> deck_slots{};
    std::array<void*, 3> hand_slots{};
    std::array<void*, 2> skill_slots{};
    std::array<void*, 3> glass_slots{};
    std::array<int32_t, 2> ranks{{1, 3}};
    std::array<void*, 4> active_fam_slots{};
    std::vector<int32_t> soul_pairs;

    CanonicalMatchState canonical{};
    CanonicalMatchState received_snapshot{};
    bool has_received_snapshot = false;
    int bust_calls = 0;
    void* bust_comp = nullptr;
    int bust_depth = -1;

private:
    void init_memory(SharedAssets& assets) {
        main_game.assign(0x800, 0);
        progress.assign(0x400, 0);
        soul.assign(0x340, 0);
        glass_handler.assign(0x400, 0);
        player.assign(0x400, 0);
        bartender.assign(0x400, 0);
        local_status.assign(0x200, 0);
        peer_status.assign(0x200, 0);
        for (auto& g : glasses) g.assign(0x340, 0);

        ue::write_mem<void*>(main_game.data(), ue::off::MGS_Player, player.data());
        ue::write_mem<void*>(main_game.data(), ue::off::MGS_Bartender, bartender.data());
        ue::write_mem<void*>(main_game.data(), ue::off::MGS_GlassHandler, glass_handler.data());
        ue::write_mem<int32_t>(main_game.data(), ue::off::MGS_CurrentPhase, 2);
        ue::write_mem<int32_t>(main_game.data(), ue::off::MGS_CurrentTurn, 5);

        ue::write_mem<void*>(player.data(), ue::off::Drinker_StatusComp, local_status.data());
        ue::write_mem<void*>(bartender.data(), ue::off::Drinker_StatusComp, peer_status.data());

        for (int i = 0; i < 4; ++i) deck_slots[static_cast<size_t>(i)] = assets.drinks[i].data();
        put_array_raw<void*>(main_game.data(), ue::off::MGS_DrinkDeck, deck_slots.data(), 4);

        for (int i = 0; i < 3; ++i) {
            hand_slots[static_cast<size_t>(i)] = assets.drinks[i].data();
            glass_slots[static_cast<size_t>(i)] = glasses[i].data();
        }
        put_array_raw<void*>(main_game.data(), ue::off::MGS_PlayerDrinkHand, hand_slots.data(),
                             3);

        for (int i = 0; i < 2; ++i) skill_slots[static_cast<size_t>(i)] = assets.skill_items[i].data();
        put_array_raw<void*>(progress.data(), ue::off::Progress_CurrentSkillItems,
                             skill_slots.data(), 2);
        put_array_raw<int32_t>(progress.data(), ue::off::Progress_SkillItemRanks, ranks.data(), 2);

        const float mults[3] = {1.5f, 2.0f, 0.75f};
        const uint8_t flags[3] = {1, 2, 4};
        for (int i = 0; i < 3; ++i) {
            init_glass_fixture(glasses[i], assets.drinks[i].data(), mults[i], flags[i]);
        }
        put_array_raw<void*>(glass_handler.data(), ue::off::GPH_GlassesOnBoard, glass_slots.data(),
                             3);

        {
            ue::TArray<void*> fam_arr{};
            fam_arr.Data = active_fam_slots.data();
            fam_arr.Num = 0;
            fam_arr.Max = static_cast<int32_t>(active_fam_slots.size());
            ue::write_mem<ue::TArray<void*>>(main_game.data(),
                                             ue::off::MGS_CurrentFamSkills, fam_arr);
        }
        write_progress_lp(progress, 6, 8);
        write_soul_pairs(soul, soul_pairs, {});

        status_ctx_.set_test_mode(true);
        status_ctx_.set_live_pointers(main_game.data(), progress.data(), soul.data(),
                                      glass_handler.data());
    }
};

std::vector<int32_t> read_deck_ids(const ScenarioSide& side) {
    const auto arr = ue::read_mem<ue::TArray<void*>>(side.main_game.data(),
                                                      ue::off::MGS_DrinkDeck);
    std::vector<int32_t> ids;
    for (int32_t i = 0; i < arr.Num; ++i) ids.push_back(drink_id_of_ptr(arr.Data[i]));
    return ids;
}

std::vector<int32_t> read_hand_ids(const ScenarioSide& side) {
    const auto arr = ue::read_mem<ue::TArray<void*>>(side.main_game.data(),
                                                      ue::off::MGS_PlayerDrinkHand);
    std::vector<int32_t> ids;
    for (int32_t i = 0; i < arr.Num; ++i) ids.push_back(drink_id_of_ptr(arr.Data[i]));
    return ids;
}

std::vector<int32_t> read_skill_ids(const ScenarioSide& side) {
    const auto arr = ue::read_mem<ue::TArray<void*>>(side.progress.data(),
                                                      ue::off::Progress_CurrentSkillItems);
    std::vector<int32_t> ids;
    for (int32_t i = 0; i < arr.Num; ++i) ids.push_back(skill_id_of_item(arr.Data[i]));
    return ids;
}

std::vector<int32_t> read_ranks(const ScenarioSide& side) {
    const auto arr = ue::read_mem<ue::TArray<int32_t>>(side.progress.data(),
                                                       ue::off::Progress_SkillItemRanks);
    std::vector<int32_t> ids;
    for (int32_t i = 0; i < arr.Num; ++i) ids.push_back(arr.Data[i]);
    return ids;
}

void* g_scenario_selected_skill = nullptr;
int g_scenario_select_calls = 0;

void* scenario_select_skill_original(void*) {
    ++g_scenario_select_calls;
    return g_scenario_selected_skill;
}

void scenario_add_gauge_original(void* sub, void*, void*) {
    int32_t gauge = ue::read_mem<int32_t>(sub, ue::off::MGS_FamRuleGauge);
    ue::write_mem<int32_t>(sub, ue::off::MGS_FamRuleGauge, gauge + 1);
}

void scenario_reset_gauge_original(void* sub) {
    ue::write_mem<int32_t>(sub, ue::off::MGS_FamRuleGauge, 0);
}

void scenario_combo_original(void* sub, void* primary, void* partner) {
    ue::write_mem<void*>(sub, ue::off::MGS_CurrentFamSkill, primary);
    ue::write_mem<void*>(sub, ue::off::MGS_LastSuggestedFamSkill, primary);
    ue::write_mem<void*>(sub, ue::off::MGS_LastSuggestedFamSkillPartner, partner);
    auto arr = ue::read_mem<ue::TArray<void*>>(sub, ue::off::MGS_CurrentFamSkills);
    if (arr.Data && arr.Max >= 2) {
        arr.Data[0] = primary;
        arr.Data[1] = partner;
        arr.Num = 2;
        ue::write_mem<ue::TArray<void*>>(sub, ue::off::MGS_CurrentFamSkills, arr);
    }
}

void scenario_s1_impl(int iterations) {
    if (iterations < 1) iterations = 1;
    for (int iter = 0; iter < iterations; ++iter) {
        SharedAssets assets;
        reset_global_context();
        GameContext& global = GameContext::instance();
        global.set_fam_rule_gauge_max(8);
        global.refresh_snapshot();
        assets.cache_in_context();

        const uint16_t port = reserve_free_port();
        ScenarioSide host(Role::Host, port, "Host", assets);
        ScenarioSide client(Role::Client, port, "Client", assets);

        PGMP_ASSERT(host.start());
        PGMP_ASSERT(wait_until([&]() { return host.peer_.state() == ConnState::Listening; },
                               2000));
        PGMP_ASSERT(client.start());
        PGMP_ASSERT(wait_until(
            [&]() { return host.peer_.is_connected() && client.peer_.is_connected(); },
            kConnectTimeoutMs));
        const uint32_t seed = host.peer_.session_seed();
        PGMP_ASSERT(seed != 0);
        PGMP_ASSERT_EQ(seed, client.peer_.session_seed());

        const uint32_t match_id = 0x51000000u + static_cast<uint32_t>(iter);
        host.souls_.begin_new_match(match_id);
        client.souls_.begin_new_match(match_id);
        host.economy_.begin_new_match(match_id);
        client.economy_.begin_new_match(match_id);

        host.canonical = CanonicalMatchState{};
        client.canonical = CanonicalMatchState{};
        host.canonical.match_id = match_id;
        client.canonical.match_id = match_id;
        host.canonical.session_seed = seed;
        client.canonical.session_seed = seed;
        host.canonical.revision = 1;
        client.canonical.revision = 1;
        host.canonical.round_num = 1;
        client.canonical.round_num = 1;
        host.canonical.host_alc_max = 120;
        client.canonical.host_alc_max = 120;
        host.canonical.client_alc_max = 110;
        client.canonical.client_alc_max = 110;

        write_progress_coins(host.progress, 50);
        write_progress_coins(client.progress, 999);
        ue::write_mem<float>(host.main_game.data(), ue::off::MGS_CoinGainedMultiplier, 9.0f);
        ue::write_mem<float>(host.main_game.data(), ue::off::MGS_CoinUsedMultiplier, 9.0f);
        ue::write_mem<float>(host.main_game.data(), ue::off::MGS_FamCoinGainedMultiplier, 9.0f);
        ue::write_mem<float>(client.main_game.data(), ue::off::MGS_CoinGainedMultiplier, 5.0f);
        ue::write_mem<float>(client.main_game.data(), ue::off::MGS_CoinUsedMultiplier, 5.0f);
        ue::write_mem<float>(client.main_game.data(), ue::off::MGS_FamCoinGainedMultiplier, 5.0f);
        host.activate();
        PGMP_ASSERT(host.economy_.apply_fair_pvp_baseline(host.progress.data(),
                                                          host.main_game.data(), 250, 1.25f,
                                                          0.75f, 2.0f));
        client.activate();
        PGMP_ASSERT(client.economy_.apply_fair_pvp_baseline(client.progress.data(),
                                                            client.main_game.data(), 250,
                                                            1.25f, 0.75f, 2.0f));
        PGMP_ASSERT_EQ(read_progress_coins(host.progress), 250);
        PGMP_ASSERT_EQ(read_progress_coins(client.progress), 250);
        PGMP_ASSERT(host.economy_.fair_pvp_baseline_applied());
        PGMP_ASSERT(client.economy_.fair_pvp_baseline_applied());
        PGMP_ASSERT_EQ(host.inbox_.size(), static_cast<size_t>(0));
        PGMP_ASSERT_EQ(client.inbox_.size(), static_cast<size_t>(0));

        write_soul_totals(host.soul, 3, 2.0f, 5, 1.5f);
        write_soul_totals(client.soul, 11, 0.75f, 17, 1.25f);
        host.activate();
        PGMP_ASSERT(host.souls_.apply_fair_pvp_baseline(host.soul.data(), match_id));
        {
            DecodedPacket pkt;
            PGMP_ASSERT(client.inbox_.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::SoulSync);
            MsgSoulSync msg{};
            PGMP_ASSERT(decode_message(pkt, MsgType::SoulSync, msg));
            PGMP_ASSERT_EQ(static_cast<int>(msg.slot),
                           static_cast<int>(PlayerSlot::Host));
            PGMP_ASSERT_EQ(static_cast<int>(msg.state.fair_pvp_baseline), 1);
            PGMP_ASSERT_EQ(msg.state.alcohol_max_bonus, 0);
            PGMP_ASSERT(msg.state.coin_gained_multiplier == 1.0f);
            host.apply_packet(pkt);
            client.apply_packet(pkt);
        }
        PGMP_ASSERT(host.souls_.fair_pvp_baseline_applied());
        PGMP_ASSERT(client.souls_.fair_pvp_baseline_applied());
        PGMP_ASSERT(host.souls_.has_saved_originals());
        PGMP_ASSERT(client.souls_.has_saved_originals());
        const ue::FBCS_SoulModifierTotals neutral = neutral_soul_totals();
        PGMP_ASSERT(std::memcmp(host.soul.data() + ue::off::Soul_CachedPassiveTotals, &neutral,
                                SOUL_RAW_STATE_BYTES) == 0);
        PGMP_ASSERT(std::memcmp(client.soul.data() + ue::off::Soul_CachedPassiveTotals, &neutral,
                                SOUL_RAW_STATE_BYTES) == 0);
        PGMP_ASSERT(std::memcmp(host.soul.data() + ue::off::Soul_ActiveRoundTotals, &neutral,
                                SOUL_RAW_STATE_BYTES) == 0);
        PGMP_ASSERT(std::memcmp(client.soul.data() + ue::off::Soul_ActiveRoundTotals, &neutral,
                                SOUL_RAW_STATE_BYTES) == 0);
        PGMP_ASSERT(host.canonical.host_soul == client.canonical.host_soul);
        PGMP_ASSERT(host.canonical.client_soul == client.canonical.client_soul);
        PGMP_ASSERT(host.canonical == client.canonical);

        host.deck_slots = {assets.drinks[2].data(), assets.drinks[0].data(),
                           assets.drinks[3].data(), assets.drinks[1].data()};
        host.activate();
        PGMP_ASSERT(host.cards_.on_local_deck_setup(host.main_game.data()));
        {
            DecodedPacket pkt;
            PGMP_ASSERT(client.inbox_.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::DeckSync);
            MsgDeckSync msg{};
            PGMP_ASSERT(decode_message(pkt, MsgType::DeckSync, msg));
            PGMP_ASSERT((msg.deck_drink_ids == std::vector<int32_t>{103, 101, 104, 102}));
            host.apply_packet(pkt);
            client.apply_packet(pkt);
        }
        PGMP_ASSERT((read_deck_ids(host) == std::vector<int32_t>{103, 101, 104, 102}));
        PGMP_ASSERT((read_deck_ids(client) == std::vector<int32_t>{103, 101, 104, 102}));
        PGMP_ASSERT((host.canonical.deck.deck_drink_ids ==
                     std::vector<int32_t>{103, 101, 104, 102}));
        PGMP_ASSERT(host.canonical.deck == client.canonical.deck);

        host.activate();
        PGMP_ASSERT(host.cards_.on_local_shuffle(host.glass_handler.data()));
        {
            DecodedPacket board_pkt;
            DecodedPacket coin_pkt;
            PGMP_ASSERT(client.inbox_.wait_pop(board_pkt, kPacketTimeoutMs));
            PGMP_ASSERT(board_pkt.type == MsgType::BoardSync);
            PGMP_ASSERT(client.inbox_.wait_pop(coin_pkt, kPacketTimeoutMs));
            PGMP_ASSERT(coin_pkt.type == MsgType::CoinFlip);
            host.apply_packet(board_pkt);
            client.apply_packet(board_pkt);
            host.apply_packet(coin_pkt);
            client.apply_packet(coin_pkt);
        }
        const uint8_t host_won = static_cast<uint8_t>((seed + 5u) & 1u);
        PGMP_ASSERT_EQ(static_cast<int>(ue::read_mem<uint8_t>(host.main_game.data(),
                                                              ue::off::MGS_bWonCoinFlip)),
                       static_cast<int>(host_won));
        PGMP_ASSERT_EQ(static_cast<int>(ue::read_mem<uint8_t>(client.main_game.data(),
                                                              ue::off::MGS_bWonCoinFlip)),
                       static_cast<int>(host_won == 0 ? 1 : 0));
        PGMP_ASSERT_EQ(static_cast<int>(host.canonical.coin_flip_host_won),
                       static_cast<int>(host_won));
        PGMP_ASSERT_EQ(static_cast<int>(client.canonical.coin_flip_host_won),
                       static_cast<int>(host_won));
        PGMP_ASSERT_EQ(static_cast<int>(host.canonical.host_goes_first),
                       static_cast<int>(host_won));
        PGMP_ASSERT_EQ(host.canonical.board.turn, 5);
        PGMP_ASSERT_EQ(host.canonical.board.phase, 2);
        PGMP_ASSERT_EQ(static_cast<int>(host.canonical.board.glass_count), 3);
        PGMP_ASSERT_EQ(host.canonical.board, client.canonical.board);
        for (int i = 0; i < 3; ++i) {
            PGMP_ASSERT_EQ(ue::read_mem<void*>(client.glasses[i].data(),
                                               ue::off::Glass_DrinkData),
                           assets.drinks[i].data());
            PGMP_ASSERT(ue::read_mem<float>(client.glasses[i].data(),
                                            ue::off::Glass_EffectToDrink) ==
                        ue::read_mem<float>(host.glasses[i].data(),
                                            ue::off::Glass_EffectToDrink));
        }
        for (int pick = 0; pick < 2; ++pick) {
            const int slot_idx = 1 + pick;
            host.activate();
            PGMP_ASSERT(host.cards_.on_local_glass_selected(
                host.glasses[slot_idx].data(), host.player.data()));
            DecodedPacket pick_pkt;
            PGMP_ASSERT(client.inbox_.wait_pop(pick_pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pick_pkt.type == MsgType::GlassSelect);
            MsgGlassSelect sel{};
            PGMP_ASSERT(decode_message(pick_pkt, MsgType::GlassSelect, sel));
            PGMP_ASSERT_EQ(sel.turn, 5);
            PGMP_ASSERT_EQ(sel.glass_index, slot_idx);
            PGMP_ASSERT_EQ(sel.seq_in_turn, pick);
            client.apply_packet(pick_pkt);
            client.activate();
            void* picked = client.cards_.consume_remote_glass_pick(
                client.glass_handler.data(), client.bartender.data(), 200,
                []() { return true; });
            PGMP_ASSERT(picked == client.glasses[slot_idx].data());
        }
        PGMP_ASSERT(host.canonical == client.canonical);

        host.activate();
        PGMP_ASSERT(host.cards_.on_local_skill_inventory_changed(host.main_game.data(),
                                                                 host.progress.data()));
        {
            DecodedPacket pkt;
            PGMP_ASSERT(client.inbox_.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::CardInventorySync);
            host.apply_packet(pkt);
            client.apply_packet(pkt);
        }
        PGMP_ASSERT((read_skill_ids(host) == std::vector<int32_t>{501, 502}));
        PGMP_ASSERT((read_ranks(client) == std::vector<int32_t>{1, 3}));
        PGMP_ASSERT((host.canonical.inventory.equipped_skill_ids ==
                     std::vector<int32_t>{501, 502}));
        PGMP_ASSERT((client.canonical.inventory.drink_hand_ids ==
                     std::vector<int32_t>{101, 102, 103}));

        host.activate();
        PGMP_ASSERT(host.cards_.on_local_drink_played(host.main_game.data(), 102));
        {
            DecodedPacket pkt;
            PGMP_ASSERT(client.inbox_.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::DrinkPlayed);
            host.apply_packet(pkt);
            client.apply_packet(pkt);
        }
        PGMP_ASSERT((read_hand_ids(host) == std::vector<int32_t>{101, 103}));
        PGMP_ASSERT((read_hand_ids(client) == std::vector<int32_t>{101, 103}));
        PGMP_ASSERT((host.canonical.inventory.drink_hand_ids ==
                     std::vector<int32_t>{101, 103}));
        PGMP_ASSERT(host.canonical.inventory == client.canonical.inventory);

        host.activate();
        PGMP_ASSERT(host.cards_.on_local_drink_ban_or_bless(host.main_game.data(), 101, false));
        {
            DecodedPacket pkt;
            PGMP_ASSERT(client.inbox_.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::DeckMutation);
            host.apply_packet(pkt);
            client.apply_packet(pkt);
        }
        PGMP_ASSERT(host.cards_.is_drink_banned(101));
        PGMP_ASSERT(client.cards_.is_drink_banned(101));
        PGMP_ASSERT(!client.cards_.is_drink_blessed(101));
        PGMP_ASSERT((client.canonical.deck.deck_drink_ids ==
                     std::vector<int32_t>{103, 104, 102}));
        host.activate();
        PGMP_ASSERT(host.cards_.on_local_drink_ban_or_bless(host.main_game.data(), 101, true));
        {
            DecodedPacket pkt;
            PGMP_ASSERT(client.inbox_.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::DeckMutation);
            host.apply_packet(pkt);
            client.apply_packet(pkt);
        }
        PGMP_ASSERT(host.cards_.is_drink_blessed(101));
        PGMP_ASSERT(client.cards_.is_drink_blessed(101));
        PGMP_ASSERT(!client.cards_.is_drink_banned(101));
        PGMP_ASSERT((host.canonical.deck.deck_drink_ids ==
                     std::vector<int32_t>{103, 104, 102, 101}));
        PGMP_ASSERT(host.canonical.deck == client.canonical.deck);

        host.skill_slots = {assets.skill_items[1].data(), assets.skill_items[0].data()};
        host.ranks = {2, 4};
        host.activate();
        PGMP_ASSERT(host.cards_.on_local_skill_inventory_changed(host.main_game.data(),
                                                                 host.progress.data()));
        {
            DecodedPacket pkt;
            PGMP_ASSERT(client.inbox_.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::CardInventorySync);
            host.apply_packet(pkt);
            client.apply_packet(pkt);
        }
        PGMP_ASSERT((read_skill_ids(host) == std::vector<int32_t>{502, 501}));
        PGMP_ASSERT((read_skill_ids(client) == std::vector<int32_t>{502, 501}));
        PGMP_ASSERT((read_ranks(host) == std::vector<int32_t>{2, 4}));
        PGMP_ASSERT((read_ranks(client) == std::vector<int32_t>{2, 4}));
        PGMP_ASSERT(host.canonical.inventory == client.canonical.inventory);

        host.activate();
        PGMP_ASSERT(host.cards_.on_local_card_flags_changed(host.main_game.data(), 501, true,
                                                            false));
        {
            DecodedPacket pkt;
            PGMP_ASSERT(client.inbox_.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::CardStateSync);
            host.apply_packet(pkt);
            client.apply_packet(pkt);
        }
        PGMP_ASSERT(host.cards_.is_skill_sealed(501));
        PGMP_ASSERT(client.cards_.is_skill_sealed(501));
        PGMP_ASSERT(!client.cards_.is_skill_face_down(501));
        host.activate();
        PGMP_ASSERT(host.cards_.on_local_card_flags_changed(host.main_game.data(), 502, false,
                                                            true));
        {
            DecodedPacket pkt;
            PGMP_ASSERT(client.inbox_.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::CardStateSync);
            host.apply_packet(pkt);
            client.apply_packet(pkt);
        }
        PGMP_ASSERT(client.cards_.is_skill_sealed(501));
        PGMP_ASSERT(client.cards_.is_skill_face_down(502));
        PGMP_ASSERT((host.canonical.inventory.sealed_skill_ids ==
                     std::vector<int32_t>{501}));
        PGMP_ASSERT((client.canonical.inventory.face_down_skill_ids ==
                     std::vector<int32_t>{502}));
        PGMP_ASSERT(host.canonical.inventory == client.canonical.inventory);

        host.activate();
        PGMP_ASSERT(host.cards_.on_local_trick_used(host.main_game.data(),
                                                    assets.skill_items[0].data(), 1));
        {
            DecodedPacket pkt;
            PGMP_ASSERT(client.inbox_.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::TrickUsed);
            host.apply_packet(pkt);
            client.apply_packet(pkt);
        }
        PGMP_ASSERT(host.cards_.is_trick_active(501));
        PGMP_ASSERT(client.cards_.is_trick_active(501));
        host.activate();
        PGMP_ASSERT(host.cards_.on_local_trick_canceled(host.main_game.data(), 501, 7));
        {
            DecodedPacket pkt;
            PGMP_ASSERT(client.inbox_.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::TrickCanceled);
            host.apply_packet(pkt);
            client.apply_packet(pkt);
        }
        PGMP_ASSERT(!host.cards_.is_trick_active(501));
        PGMP_ASSERT(!client.cards_.is_trick_active(501));
        host.activate();
        PGMP_ASSERT(host.cards_.on_local_trick_used(host.main_game.data(),
                                                    assets.skill_items[1].data(), 2));
        {
            DecodedPacket pkt;
            PGMP_ASSERT(client.inbox_.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::TrickUsed);
            host.apply_packet(pkt);
            client.apply_packet(pkt);
        }
        PGMP_ASSERT(client.cards_.is_trick_active(502));
        host.activate();
        PGMP_ASSERT(host.cards_.on_local_trick_canceled(host.main_game.data(), 502, 3));
        {
            DecodedPacket pkt;
            PGMP_ASSERT(client.inbox_.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::TrickCanceled);
            host.apply_packet(pkt);
            client.apply_packet(pkt);
        }
        PGMP_ASSERT(host.cards_.active_trick_ids().empty());
        PGMP_ASSERT(client.cards_.active_trick_ids().empty());
        PGMP_ASSERT(host.canonical == client.canonical);

        host.activate();
        write_progress_coins(host.progress, 220);
        {
            CoinTransactionScope scope(host.economy_, 7);
            PGMP_ASSERT(!host.economy_.on_local_coin_changed(host.progress.data(),
                                                             host.main_game.data(), 1));
            write_progress_coins(host.progress, 180);
            PGMP_ASSERT(!host.economy_.on_local_coin_changed(host.progress.data(),
                                                             host.main_game.data(), 1));
            PGMP_ASSERT_EQ(client.inbox_.size(), static_cast<size_t>(0));
        }
        {
            DecodedPacket pkt;
            PGMP_ASSERT(client.inbox_.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::CoinSync);
            MsgCoinSync msg{};
            PGMP_ASSERT(decode_message(pkt, MsgType::CoinSync, msg));
            PGMP_ASSERT_EQ(static_cast<int>(msg.slot), static_cast<int>(PlayerSlot::Host));
            PGMP_ASSERT_EQ(static_cast<int>(msg.fair_pvp_baseline), 1);
            PGMP_ASSERT_EQ(msg.balance, 180);
            PGMP_ASSERT_EQ(msg.delta, -70);
            PGMP_ASSERT_EQ(msg.reason, 7u);
            PGMP_ASSERT(msg.coin_gain_mult == 1.25f);
            PGMP_ASSERT(msg.coin_used_mult == 0.75f);
            PGMP_ASSERT(msg.fam_coin_gain_mult == 2.0f);
            host.apply_packet(pkt);
            client.apply_packet(pkt);
            DecodedPacket extra;
            PGMP_ASSERT(!client.inbox_.wait_pop(extra, 60));
        }
        client.activate();
        write_progress_coins(client.progress, 230);
        {
            CoinTransactionScope scope(client.economy_, 9);
            PGMP_ASSERT(!client.economy_.on_local_coin_changed(client.progress.data(),
                                                               client.main_game.data(), 1));
            write_progress_coins(client.progress, 200);
            PGMP_ASSERT(!client.economy_.on_local_coin_changed(client.progress.data(),
                                                               client.main_game.data(), 1));
            PGMP_ASSERT_EQ(host.inbox_.size(), static_cast<size_t>(0));
        }
        {
            DecodedPacket pkt;
            PGMP_ASSERT(host.inbox_.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::CoinSync);
            MsgCoinSync msg{};
            PGMP_ASSERT(decode_message(pkt, MsgType::CoinSync, msg));
            PGMP_ASSERT_EQ(static_cast<int>(msg.slot), static_cast<int>(PlayerSlot::Client));
            PGMP_ASSERT_EQ(msg.balance, 200);
            PGMP_ASSERT_EQ(msg.delta, -50);
            PGMP_ASSERT_EQ(msg.reason, 9u);
            host.apply_packet(pkt);
            client.apply_packet(pkt);
            DecodedPacket extra;
            PGMP_ASSERT(!host.inbox_.wait_pop(extra, 60));
        }
        PGMP_ASSERT_EQ(host.economy_.local_balance(), 180);
        PGMP_ASSERT_EQ(host.economy_.peer_balance(), 200);
        PGMP_ASSERT_EQ(client.economy_.local_balance(), 200);
        PGMP_ASSERT_EQ(client.economy_.peer_balance(), 180);
        PGMP_ASSERT(host.canonical.economy == client.canonical.economy);
        PGMP_ASSERT_EQ(host.canonical.economy.host_balance, 180);
        PGMP_ASSERT_EQ(host.canonical.economy.client_balance, 200);
        PGMP_ASSERT_EQ(host.canonical.economy.last_delta, -50);
        PGMP_ASSERT_EQ(static_cast<int>(host.canonical.economy.last_slot),
                       static_cast<int>(PlayerSlot::Client));
        PGMP_ASSERT_EQ(host.canonical.economy.last_reason, 9u);
        PGMP_ASSERT_EQ(static_cast<int>(host.canonical.economy.fair_pvp_baseline), 1);
        PGMP_ASSERT(host.canonical.economy.coin_gain_mult == 1.25f);
        PGMP_ASSERT(host.canonical.economy.coin_used_mult == 0.75f);
        PGMP_ASSERT(host.canonical.economy.fam_coin_gain_mult == 2.0f);

        ue::write_mem<int32_t>(host.main_game.data(), ue::off::MGS_FamRuleGauge, 3);
        host.activate();
        host.rules_.on_add_rule_gauge(host.main_game.data(), nullptr, nullptr,
                                      &scenario_add_gauge_original);
        {
            DecodedPacket pkt;
            PGMP_ASSERT(client.inbox_.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::RuleStateSync);
            host.apply_packet(pkt);
            client.apply_packet(pkt);
        }
        PGMP_ASSERT_EQ(host.canonical.rule.gauge, 4);
        PGMP_ASSERT_EQ(host.canonical.rule.gauge_max, 8);
        PGMP_ASSERT_EQ(client.canonical.rule.gauge, 4);
        PGMP_ASSERT_EQ(ue::read_mem<int32_t>(client.main_game.data(),
                                             ue::off::MGS_FamRuleGauge),
                       4);
        PGMP_ASSERT(host.canonical.rule == client.canonical.rule);

        g_scenario_selected_skill = assets.fam_assets[0].data();
        g_scenario_select_calls = 0;
        host.activate();
        void* chosen = host.rules_.on_select_fam_skill(host.main_game.data(),
                                                       &scenario_select_skill_original);
        PGMP_ASSERT(chosen == assets.fam_assets[0].data());
        PGMP_ASSERT_EQ(g_scenario_select_calls, 1);
        {
            DecodedPacket fam_pkt;
            DecodedPacket rule_pkt;
            PGMP_ASSERT(client.inbox_.wait_pop(fam_pkt, kPacketTimeoutMs));
            PGMP_ASSERT(fam_pkt.type == MsgType::FamSkillSync);
            PGMP_ASSERT(client.inbox_.wait_pop(rule_pkt, kPacketTimeoutMs));
            PGMP_ASSERT(rule_pkt.type == MsgType::RuleStateSync);
            host.apply_packet(fam_pkt);
            client.apply_packet(fam_pkt);
            host.apply_packet(rule_pkt);
            client.apply_packet(rule_pkt);
        }
        PGMP_ASSERT_EQ(host.canonical.rule.last_suggested_id, 701);
        PGMP_ASSERT_EQ(client.canonical.rule.last_suggested_id, 701);
        client.activate();
        g_scenario_selected_skill = assets.fam_assets[1].data();
        g_scenario_select_calls = 0;
        void* synced = client.rules_.on_select_fam_skill(client.main_game.data(),
                                                         &scenario_select_skill_original);
        PGMP_ASSERT(synced == assets.fam_assets[0].data());
        PGMP_ASSERT_EQ(g_scenario_select_calls, 0);
        PGMP_ASSERT(ue::read_mem<void*>(client.main_game.data(),
                                        ue::off::MGS_LastSuggestedFamSkill) ==
                    assets.fam_assets[0].data());

        host.activate();
        host.rules_.on_apply_fam_skill_combo(host.main_game.data(), assets.fam_assets[0].data(),
                                             assets.fam_assets[1].data(),
                                             &scenario_combo_original);
        {
            DecodedPacket pkt;
            PGMP_ASSERT(client.inbox_.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::RuleStateSync);
            host.apply_packet(pkt);
            client.apply_packet(pkt);
        }
        PGMP_ASSERT_EQ(client.canonical.rule.primary_id, 701);
        PGMP_ASSERT_EQ(client.canonical.rule.partner_id, 702);
        PGMP_ASSERT((client.canonical.rule.active_skill_ids ==
                     std::vector<int32_t>{701, 702}));
        PGMP_ASSERT_EQ(host.canonical.rule, client.canonical.rule);
        PGMP_ASSERT(ue::read_mem<void*>(client.main_game.data(),
                                        ue::off::MGS_CurrentFamSkill) ==
                    assets.fam_assets[0].data());
        PGMP_ASSERT(ue::read_mem<void*>(client.main_game.data(),
                                        ue::off::MGS_LastSuggestedFamSkillPartner) ==
                    assets.fam_assets[1].data());

        host.activate();
        host.rules_.notify_reroll(30, host.main_game.data());
        {
            DecodedPacket pkt;
            PGMP_ASSERT(client.inbox_.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::RuleStateSync);
            host.apply_packet(pkt);
            client.apply_packet(pkt);
        }
        PGMP_ASSERT(host.canonical.rule.is_reroll);
        PGMP_ASSERT_EQ(host.canonical.rule.reroll_cost_paid, 30);
        PGMP_ASSERT(client.canonical.rule.is_reroll);
        PGMP_ASSERT_EQ(client.canonical.rule.reroll_cost_paid, 30);
        PGMP_ASSERT(host.canonical.rule == client.canonical.rule);

        host.activate();
        host.rules_.on_reset_rule_gauge(host.main_game.data(), &scenario_reset_gauge_original);
        {
            DecodedPacket pkt;
            PGMP_ASSERT(client.inbox_.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::RuleStateSync);
            host.apply_packet(pkt);
            client.apply_packet(pkt);
        }
        PGMP_ASSERT_EQ(host.canonical.rule.gauge, 0);
        PGMP_ASSERT_EQ(client.canonical.rule.gauge, 0);
        PGMP_ASSERT(!host.canonical.rule.is_reroll);
        PGMP_ASSERT_EQ(host.canonical.rule.reroll_cost_paid, 0);
        PGMP_ASSERT_EQ(ue::read_mem<int32_t>(client.main_game.data(),
                                             ue::off::MGS_FamRuleGauge),
                       0);
        PGMP_ASSERT(host.canonical.rule == client.canonical.rule);

        host.status_.set_bust_handler([&host](void* comp) {
            host.bust_calls++;
            host.bust_comp = comp;
            host.bust_depth = remote_apply_depth();
        });
        DrinkerState host_drinker{};
        host_drinker.busted = 0;
        host_drinker.alcohol_state = 3;
        host_drinker.alcohol_current = 72;
        host_drinker.alcohol_previous = 60;
        host_drinker.alcohol_max = 110;
        host_drinker.alcohol_percent = 65.5f;
        host_drinker.level = 4;
        host_drinker.total_tp = 38;
        host_drinker.total_alcohol_consumed = 155;
        host_drinker.last_drink_power = 14;
        write_drinker_status(host.local_status, host_drinker);
        write_progress_lp(host.progress, 6, 8);
        set_main_game_flags(host.main_game, 7, 1, 1, 1);
        host.activate();
        PGMP_ASSERT(host.status_.send_full_sync(host.main_game.data(), host.progress.data()));
        {
            DecodedPacket pkt;
            PGMP_ASSERT(client.inbox_.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::AlcoholFullSync);
            MsgAlcoholFullSync msg{};
            PGMP_ASSERT(decode_message(pkt, MsgType::AlcoholFullSync, msg));
            PGMP_ASSERT_EQ(msg.turn, 5);
            PGMP_ASSERT_EQ(static_cast<int>(msg.slot), static_cast<int>(PlayerSlot::Host));
            PGMP_ASSERT_EQ(static_cast<int>(msg.cool_off_override), 7);
            PGMP_ASSERT_EQ(static_cast<int>(msg.is_recover_coin_flip), 1);
            PGMP_ASSERT_EQ(static_cast<int>(msg.is_reverse_glass_select), 1);
            PGMP_ASSERT_EQ(static_cast<int>(msg.is_finished_1st_cheer), 1);
            PGMP_ASSERT_EQ(msg.drinker.lp, 6);
            PGMP_ASSERT_EQ(msg.drinker.max_lp, 8);
            host.apply_packet(pkt);
            client.apply_packet(pkt);
        }
        const DrinkerState client_peer_view = read_drinker_status(client.peer_status);
        PGMP_ASSERT_EQ(client_peer_view.busted, host_drinker.busted);
        PGMP_ASSERT_EQ(client_peer_view.alcohol_state, host_drinker.alcohol_state);
        PGMP_ASSERT_EQ(client_peer_view.alcohol_current, host_drinker.alcohol_current);
        PGMP_ASSERT_EQ(client_peer_view.alcohol_previous, host_drinker.alcohol_previous);
        PGMP_ASSERT_EQ(client_peer_view.alcohol_max, host_drinker.alcohol_max);
        PGMP_ASSERT(client_peer_view.alcohol_percent == host_drinker.alcohol_percent);
        PGMP_ASSERT_EQ(client_peer_view.level, host_drinker.level);
        PGMP_ASSERT_EQ(client_peer_view.total_tp, host_drinker.total_tp);
        PGMP_ASSERT_EQ(client_peer_view.total_alcohol_consumed,
                       host_drinker.total_alcohol_consumed);
        PGMP_ASSERT_EQ(client_peer_view.last_drink_power, host_drinker.last_drink_power);
        PGMP_ASSERT_EQ(ue::read_mem<int32_t>(client.main_game.data(),
                                             ue::off::MGS_CoolOffAlcoholOverride),
                       7);
        PGMP_ASSERT_EQ(static_cast<int>(ue::read_mem<uint8_t>(
                           client.main_game.data(), ue::off::MGS_bIsRecoverCoinFlip)), 1);
        PGMP_ASSERT_EQ(static_cast<int>(ue::read_mem<uint8_t>(
                           client.main_game.data(), ue::off::MGS_bIsReverseGlassSelect)), 1);
        PGMP_ASSERT_EQ(static_cast<int>(ue::read_mem<uint8_t>(
                           client.main_game.data(), ue::off::MGS_bIsFinished1stCheer)), 1);
        PGMP_ASSERT_EQ(client.canonical.host_drinker.lp, 6);
        PGMP_ASSERT_EQ(client.canonical.host_drinker.max_lp, 8);
        PGMP_ASSERT_EQ(host.canonical.host_drinker, client.canonical.host_drinker);

        DrinkerState client_drinker{};
        client_drinker.busted = 0;
        client_drinker.alcohol_state = 5;
        client_drinker.alcohol_current = 45;
        client_drinker.alcohol_previous = 41;
        client_drinker.alcohol_max = 90;
        client_drinker.alcohol_percent = 50.0f;
        client_drinker.level = 2;
        client_drinker.total_tp = 27;
        client_drinker.total_alcohol_consumed = 96;
        client_drinker.last_drink_power = 9;
        write_drinker_status(client.local_status, client_drinker);
        write_progress_lp(client.progress, 3, 5);
        set_main_game_flags(client.main_game, 2, 0, 1, 0);
        client.activate();
        PGMP_ASSERT(client.status_.send_full_sync(client.main_game.data(),
                                                  client.progress.data()));
        {
            DecodedPacket pkt;
            PGMP_ASSERT(host.inbox_.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::AlcoholFullSync);
            host.apply_packet(pkt);
            client.apply_packet(pkt);
        }
        PGMP_ASSERT_EQ(host.bust_calls, 0);
        PGMP_ASSERT_EQ(ue::read_mem<int32_t>(host.peer_status.data(),
                                             ue::off::Status_AlcoholCurrent),
                       45);
        PGMP_ASSERT_EQ(ue::read_mem<int32_t>(host.peer_status.data(),
                                             ue::off::Status_AlcoholMax),
                       90);
        PGMP_ASSERT_EQ(ue::read_mem<int32_t>(host.peer_status.data(),
                                             ue::off::Status_TotalTP),
                       27);
        PGMP_ASSERT_EQ(host.canonical.client_drinker.lp, 3);
        PGMP_ASSERT_EQ(host.canonical.client_drinker.max_lp, 5);
        PGMP_ASSERT(host.canonical.client_drinker == client.canonical.client_drinker);
        PGMP_ASSERT_EQ(static_cast<int>(host.canonical.cool_off_override), 2);
        PGMP_ASSERT_EQ(static_cast<int>(host.canonical.is_recover_coin_flip), 0);
        PGMP_ASSERT_EQ(static_cast<int>(host.canonical.is_reverse_glass_select), 1);
        PGMP_ASSERT_EQ(static_cast<int>(host.canonical.is_finished_1st_cheer), 0);

        client_drinker.busted = 1;
        client_drinker.alcohol_current = 95;
        client_drinker.alcohol_previous = 45;
        client_drinker.alcohol_percent = 105.5f;
        write_drinker_status(client.local_status, client_drinker);
        client.activate();
        PGMP_ASSERT(client.status_.send_full_sync(client.main_game.data(),
                                                  client.progress.data()));
        {
            DecodedPacket pkt;
            PGMP_ASSERT(host.inbox_.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::AlcoholFullSync);
            host.apply_packet(pkt);
            client.apply_packet(pkt);
        }
        PGMP_ASSERT_EQ(host.bust_calls, 1);
        PGMP_ASSERT(host.bust_comp == host.peer_status.data());
        PGMP_ASSERT_EQ(host.bust_depth, 1);
        PGMP_ASSERT_EQ(remote_apply_depth(), 0);
        PGMP_ASSERT_EQ(static_cast<int>(ue::read_mem<uint8_t>(
                           host.peer_status.data(), ue::off::Status_bBusted)), 1);
        PGMP_ASSERT_EQ(ue::read_mem<int32_t>(host.peer_status.data(),
                                             ue::off::Status_AlcoholCurrent),
                       95);
        PGMP_ASSERT(host.canonical.client_drinker.busted);
        PGMP_ASSERT(host.canonical.client_drinker.alcohol_percent == 105.5f);
        PGMP_ASSERT(host.canonical.client_drinker == client.canonical.client_drinker);

        MsgStatusSync status_msg{};
        status_msg.turn = 5;
        status_msg.sender_alcohol = 95;
        status_msg.sender_alcohol_max = 90;
        status_msg.sender_tp = 27;
        status_msg.sender_busted = 1;
        status_msg.opp_alcohol = 72;
        status_msg.opp_alcohol_max = 110;
        status_msg.opp_busted = 0;
        PGMP_ASSERT(client.peer_.send_message(MsgType::StatusSync, status_msg));
        {
            DecodedPacket pkt;
            PGMP_ASSERT(host.inbox_.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::StatusSync);
            host.apply_packet(pkt);
            ScenarioSide::update_canonical_status(client.canonical, status_msg,
                                                  PlayerSlot::Client);
        }
        PGMP_ASSERT_EQ(host.bust_calls, 1);
        PGMP_ASSERT_EQ(ue::read_mem<int32_t>(host.peer_status.data(),
                                             ue::off::Status_AlcoholCurrent),
                       95);
        PGMP_ASSERT_EQ(ue::read_mem<int32_t>(host.peer_status.data(),
                                             ue::off::Status_TotalTP),
                       27);
        PGMP_ASSERT_EQ(host.canonical.client_drinker.alcohol_current, 95);
        PGMP_ASSERT_EQ(host.canonical.client_drinker, client.canonical.client_drinker);

        write_soul_totals(host.soul, 5, 1.5f, 7, 1.25f);
        write_soul_pairs(host.soul, host.soul_pairs, {1001, 1});
        host.activate();
        PGMP_ASSERT(host.souls_.on_local_acquire_soul(host.soul.data(), 1001, 1));
        {
            DecodedPacket pkt;
            PGMP_ASSERT(client.inbox_.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::SoulSync);
            host.apply_packet(pkt);
            client.apply_packet(pkt);
        }
        PGMP_ASSERT((host.canonical.host_soul.acquired_soul_ids ==
                     std::vector<int32_t>{1001}));
        PGMP_ASSERT(host.canonical.host_soul == client.canonical.host_soul);
        PGMP_ASSERT(host.canonical.host_soul == host.canonical.client_soul);
        PGMP_ASSERT_EQ(read_soul_bonus(host.soul), 7);
        PGMP_ASSERT_EQ(read_soul_bonus(client.soul), 7);

        const ue::FBCS_SoulModifierTotals b_passive = make_soul_totals(21, 1.5f);
        const ue::FBCS_SoulModifierTotals b_active = make_soul_totals(31, 2.0f);
        write_soul_totals(client.soul, 21, 1.5f, 31, 2.0f);
        write_soul_pairs(client.soul, client.soul_pairs, {2001, 1});
        client.activate();
        PGMP_ASSERT(client.souls_.on_local_acquire_soul(client.soul.data(), 2001, 1));
        {
            DecodedPacket pkt;
            PGMP_ASSERT(host.inbox_.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::SoulSync);
            host.apply_packet(pkt);
            client.apply_packet(pkt);
        }
        PGMP_ASSERT((host.canonical.host_soul.acquired_soul_ids ==
                     std::vector<int32_t>{2001}));
        PGMP_ASSERT(host.canonical.host_soul == client.canonical.host_soul);
        PGMP_ASSERT(std::memcmp(host.soul.data() + ue::off::Soul_CachedPassiveTotals,
                                &b_passive, SOUL_RAW_STATE_BYTES) == 0);
        PGMP_ASSERT(std::memcmp(client.soul.data() + ue::off::Soul_CachedPassiveTotals,
                                &b_passive, SOUL_RAW_STATE_BYTES) == 0);
        PGMP_ASSERT(std::memcmp(host.soul.data() + ue::off::Soul_ActiveRoundTotals,
                                &b_active, SOUL_RAW_STATE_BYTES) == 0);
        PGMP_ASSERT_EQ(read_soul_bonus(client.soul), 31);

        host.activate();
        PGMP_ASSERT(host.souls_.on_local_reset_run_state(host.soul.data()));
        {
            DecodedPacket pkt;
            PGMP_ASSERT(client.inbox_.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::SoulSync);
            MsgSoulSync msg{};
            PGMP_ASSERT(decode_message(pkt, MsgType::SoulSync, msg));
            PGMP_ASSERT_EQ(static_cast<int>(msg.state.is_reset), 1);
            host.apply_packet(pkt);
            client.apply_packet(pkt);
        }
        PGMP_ASSERT(host.canonical.host_soul.is_reset);
        PGMP_ASSERT(client.canonical.host_soul.is_reset);
        PGMP_ASSERT(std::memcmp(host.soul.data() + ue::off::Soul_ActiveRoundTotals,
                                &neutral, SOUL_RAW_STATE_BYTES) == 0);
        PGMP_ASSERT(std::memcmp(client.soul.data() + ue::off::Soul_ActiveRoundTotals,
                                &neutral, SOUL_RAW_STATE_BYTES) == 0);
        PGMP_ASSERT(std::memcmp(client.soul.data() + ue::off::Soul_CachedPassiveTotals,
                                &b_passive, SOUL_RAW_STATE_BYTES) == 0);
        PGMP_ASSERT((host.canonical.host_soul.acquired_soul_ids ==
                     std::vector<int32_t>{1001}));

        client.activate();
        PGMP_ASSERT(client.souls_.on_local_reset_run_state(client.soul.data()));
        {
            DecodedPacket pkt;
            PGMP_ASSERT(host.inbox_.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::SoulSync);
            host.apply_packet(pkt);
            client.apply_packet(pkt);
        }
        PGMP_ASSERT((host.canonical.host_soul.acquired_soul_ids ==
                     std::vector<int32_t>{2001}));
        PGMP_ASSERT(host.canonical.host_soul == client.canonical.host_soul);
        PGMP_ASSERT(host.canonical.host_soul.is_reset);
        PGMP_ASSERT(host.canonical.host_soul.fair_pvp_baseline);
        for (size_t i = 0; i < SOUL_RAW_STATE_BYTES; ++i) {
            PGMP_ASSERT_EQ(static_cast<int>(host.canonical.host_soul.raw_passive_bytes[i]),
                           static_cast<int>(reinterpret_cast<const uint8_t*>(&b_passive)[i]));
            PGMP_ASSERT_EQ(static_cast<int>(host.canonical.host_soul.raw_round_bytes[i]),
                           static_cast<int>(reinterpret_cast<const uint8_t*>(&neutral)[i]));
        }

        PGMP_ASSERT(host.canonical == client.canonical);
        const uint64_t host_hash = compute_state_hash(host.canonical);
        PGMP_ASSERT_EQ(host_hash, compute_state_hash(client.canonical));
        PGMP_ASSERT_EQ(host.canonical.match_id, match_id);
        PGMP_ASSERT_EQ(host.canonical.session_seed, seed);
        PGMP_ASSERT_EQ(host.canonical.host_alc_max, 120);
        PGMP_ASSERT_EQ(host.canonical.client_alc_max, 110);
        {
            const std::vector<uint8_t> payload = encode_full_snapshot(host.canonical);
            PGMP_ASSERT(host.peer_.send_raw(MsgType::FullStateSnapshot, payload.data(),
                                            static_cast<uint32_t>(payload.size())));
            DecodedPacket pkt;
            PGMP_ASSERT(client.inbox_.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::FullStateSnapshot);
            host.apply_packet(pkt);
            client.apply_packet(pkt);
        }
        PGMP_ASSERT(client.has_received_snapshot);
        PGMP_ASSERT(client.received_snapshot == host.canonical);
        PGMP_ASSERT_EQ(compute_state_hash(client.received_snapshot), host_hash);
        {
            const std::vector<uint8_t> payload = encode_full_snapshot(client.canonical);
            PGMP_ASSERT(client.peer_.send_raw(MsgType::FullStateSnapshot, payload.data(),
                                              static_cast<uint32_t>(payload.size())));
            DecodedPacket pkt;
            PGMP_ASSERT(host.inbox_.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::FullStateSnapshot);
            host.apply_packet(pkt);
            client.apply_packet(pkt);
        }
        PGMP_ASSERT(host.has_received_snapshot);
        PGMP_ASSERT(host.received_snapshot == client.canonical);
        PGMP_ASSERT_EQ(compute_state_hash(host.received_snapshot), host_hash);
        PGMP_ASSERT(host.canonical == client.canonical);

        PGMP_ASSERT_EQ(host.peer_.crc_errors(), static_cast<uint64_t>(0));
        PGMP_ASSERT_EQ(client.peer_.crc_errors(), static_cast<uint64_t>(0));
        client.stop();
        host.stop();
    }
    reset_global_context();
}

bool verify_decoder_garbage_bounded() {
    const size_t cap = StreamDecoder::DEFAULT_MAX_BUFFER_BYTES;
    PGMP_ASSERT_EQ(cap, static_cast<size_t>(256u * 1024u));
    std::vector<uint8_t> garbage(1024u * 1024u, 0x5Au);
    StreamDecoder decoder;
    size_t offset = 0;
    while (offset < garbage.size()) {
        const size_t chunk = std::min<size_t>(4096u, garbage.size() - offset);
        decoder.feed(garbage.data() + offset, chunk);
        offset += chunk;
        if (decoder.buffered_bytes() > cap) return false;
    }
    DecodedPacket pkt;
    uint64_t crc_errors = 0;
    if (decoder.next(pkt, &crc_errors)) return false;
    if (crc_errors != 0) return false;
    if (decoder.buffered_bytes() > 3u) return false;

    MsgPingPong ping{424242ull};
    std::vector<uint8_t> good;
    encode_message(MsgType::Ping, 77, ping, good);
    std::vector<uint8_t> corrupt = good;
    corrupt[sizeof(FrameHeader) + 1u] ^= 0xFFu;
    std::vector<uint8_t> wire;
    wire.insert(wire.end(), corrupt.begin(), corrupt.end());
    wire.insert(wire.end(), good.begin(), good.end());
    decoder.feed(wire.data(), wire.size());
    if (!decoder.next(pkt, &crc_errors)) return false;
    if (pkt.type != MsgType::Ping || pkt.seq != 77u) return false;
    if (crc_errors < 1u) return false;
    if (decoder.buffered_bytes() > cap) return false;
    MsgPingPong got{};
    if (!decode_payload(pkt.payload.data(), pkt.payload.size(), got)) return false;
    return got.timestamp_ms == 424242ull;
}

void scenario_s2_impl(int iterations) {
    if (iterations < 1) iterations = 1;
    reset_global_context();
    GameContext& global = GameContext::instance();
    global.set_test_mode(true);

    const uint32_t match_id = 0x52000001u;
    const uint16_t port = reserve_free_port();

    std::vector<uint8_t> host_main(0x800, 0);
    std::vector<uint8_t> host_progress(0x400, 0);
    std::vector<uint8_t> host_soul(0x340, 0);
    std::vector<int32_t> host_pairs;
    std::vector<uint8_t> client_main(0x800, 0);
    std::vector<uint8_t> client_progress(0x400, 0);
    std::vector<uint8_t> client_soul(0x340, 0);
    std::vector<int32_t> client_pairs;

    TcpPeer host_peer;
    Inbox host_inbox;
    Inbox client_inbox;
    std::atomic<int> host_connected_count{0};
    host_peer.set_packet_callback([&host_inbox](const DecodedPacket& pkt) {
        host_inbox.push(pkt);
    });
    host_peer.set_on_connected_callback([&host_connected_count]() {
        host_connected_count.fetch_add(1);
    });

    SyncEconomy host_economy(&host_peer);
    SyncSouls host_souls(&host_peer);
    SyncEconomy client_economy(nullptr);
    SyncSouls client_souls(nullptr);

    NetConfig host_cfg{};
    host_cfg.role = Role::Host;
    host_cfg.host = "127.0.0.1";
    host_cfg.port = port;
    host_cfg.player_name = "HostS2";
    host_cfg.auto_reconnect = false;
    PGMP_ASSERT(host_peer.start(host_cfg));
    PGMP_ASSERT(wait_until([&]() { return host_peer.state() == ConnState::Listening; }, 2000));
    PGMP_ASSERT_EQ(host_peer.listener_bind_count(), static_cast<uint64_t>(1));

    global.set_live_pointers(host_main.data(), host_progress.data(), host_soul.data(), nullptr);
    host_economy.begin_new_match(match_id);
    PGMP_ASSERT(host_economy.apply_fair_pvp_baseline(host_progress.data(), host_main.data(), 500,
                                                     1.25f, 0.75f, 2.0f));
    write_soul_totals(host_soul, 7, 1.75f, 19, 0.5f);
    write_soul_pairs(host_soul, host_pairs, {31001, 1});
    host_souls.begin_new_match(match_id);
    PGMP_ASSERT(host_souls.apply_fair_pvp_baseline(host_soul.data(), match_id));
    PGMP_ASSERT_EQ(host_peer.crc_errors(), static_cast<uint64_t>(0));

    write_progress_coins(client_progress, 999);
    ue::write_mem<float>(client_main.data(), ue::off::MGS_CoinGainedMultiplier, 9.0f);
    ue::write_mem<float>(client_main.data(), ue::off::MGS_CoinUsedMultiplier, 9.0f);
    ue::write_mem<float>(client_main.data(), ue::off::MGS_FamCoinGainedMultiplier, 9.0f);
    write_soul_totals(client_soul, 41, 1.25f, 45, 0.875f);
    write_soul_pairs(client_soul, client_pairs, {41001, 2});

    CanonicalMatchState host_canonical{};
    host_canonical.match_id = match_id;
    host_canonical.revision = 99;
    host_canonical.round_num = 2;
    host_canonical.host_alc_max = 120;
    host_canonical.client_alc_max = 110;
    host_canonical.host_goes_first = 1;
    host_canonical.coin_flip_host_won = 1;
    host_canonical.cool_off_override = 3;
    host_canonical.deck.turn = 7;
    host_canonical.deck.deck_drink_ids = {103, 101, 104, 102};
    host_canonical.deck.discard_drink_ids = {201, 202};
    host_canonical.board.turn = 7;
    host_canonical.board.phase = 3;
    host_canonical.board.glass_count = 2;
    host_canonical.board.glasses[0] = {101, 10, 1.5f, 1, {0, 0, 0}};
    host_canonical.board.glasses[1] = {102, 20, 2.0f, 3, {0, 0, 0}};
    host_canonical.inventory.turn = 7;
    host_canonical.inventory.equipped_skill_ids = {501, 502};
    host_canonical.inventory.equipped_ranks = {2, 4};
    host_canonical.inventory.drink_hand_ids = {101, 103};
    host_canonical.inventory.sealed_skill_ids = {501};
    host_canonical.inventory.face_down_skill_ids = {502};
    EconomyState converged_economy{};
    converged_economy.host_balance = 450;
    converged_economy.client_balance = 280;
    converged_economy.last_delta = -20;
    converged_economy.last_slot = static_cast<uint8_t>(PlayerSlot::Client);
    converged_economy.fair_pvp_baseline = 1;
    converged_economy.last_reason = 5;
    converged_economy.coin_gain_mult = 1.25f;
    converged_economy.coin_used_mult = 0.75f;
    converged_economy.fam_coin_gain_mult = 2.0f;
    host_canonical.economy = converged_economy;
    host_canonical.rule.turn = 7;
    host_canonical.rule.gauge = 5;
    host_canonical.rule.gauge_max = 8;
    host_canonical.rule.primary_id = 701;
    host_canonical.rule.partner_id = 702;
    host_canonical.rule.active_skill_ids = {701, 702};
    host_canonical.host_drinker.alcohol_current = 33;
    host_canonical.host_drinker.total_tp = 12;
    host_canonical.host_drinker.lp = 6;
    host_canonical.host_drinker.max_lp = 8;
    host_canonical.client_drinker.alcohol_current = 55;
    host_canonical.client_drinker.total_tp = 21;
    host_canonical.client_drinker.lp = 3;
    host_canonical.client_drinker.max_lp = 5;
    SoulFullState converged_soul{};
    const ue::FBCS_SoulModifierTotals converged_passive = make_soul_totals(41, 1.25f);
    const ue::FBCS_SoulModifierTotals converged_active = make_soul_totals(45, 0.875f);
    converged_soul.alcohol_max_bonus = converged_active.AlcoholMaxBonus;
    converged_soul.free_change_count_bonus = converged_active.FreeChangeCountBonus;
    converged_soul.hand_limit_bonus = converged_active.HandLimitBonus;
    converged_soul.required_alcohol_offset = converged_active.RequiredAlcoholOffset;
    converged_soul.coin_gained_multiplier = converged_active.CoinGainedMultiplier;
    std::memcpy(converged_soul.raw_passive_bytes.data(), &converged_passive,
                SOUL_RAW_STATE_BYTES);
    std::memcpy(converged_soul.raw_round_bytes.data(), &converged_active, SOUL_RAW_STATE_BYTES);
    converged_soul.acquired_soul_ids = {71001, 71002};
    converged_soul.acquired_soul_counts = {2, 1};
    converged_soul.fair_pvp_baseline = true;
    host_canonical.host_soul = converged_soul;
    host_canonical.client_soul = converged_soul;

    global.set_live_pointers(host_main.data(), host_progress.data(), host_soul.data(), nullptr);
    PGMP_ASSERT(host_economy.reconcile_from_snapshot(converged_economy));
    PGMP_ASSERT_EQ(read_progress_coins(host_progress), 450);
    PGMP_ASSERT(host_souls.reconcile_from_snapshot(host_soul.data(), converged_soul));
    write_soul_totals(host_soul, 41, 1.25f, 45, 0.875f);

    uint64_t crc_after_probe = 0;
    {
        NativeSocket raw = connect_raw(port);
        std::vector<uint8_t> probe(64u * 1024u, 0x5Au);
        MsgHello bad_hello{};
        bad_hello.protocol_version = PROTOCOL_VERSION;
        bad_hello.role = static_cast<uint8_t>(Role::Client);
        bad_hello.game_build = GAME_BUILD_SIGNATURE;
        copy_fixed_str(bad_hello.player_name, sizeof(bad_hello.player_name), "GarbageProbe");
        std::vector<uint8_t> corrupted;
        {
            const std::vector<uint8_t> payload = encode_payload(bad_hello);
            encode_frame(MsgType::Hello, 1, payload.data(), static_cast<uint32_t>(payload.size()),
                         corrupted);
            corrupted[sizeof(FrameHeader) + 2u] ^= 0x7Fu;
        }
        probe.insert(probe.end(), corrupted.begin(), corrupted.end());

        MsgHello hello{};
        hello.protocol_version = PROTOCOL_VERSION;
        hello.role = static_cast<uint8_t>(Role::Client);
        hello.game_build = GAME_BUILD_SIGNATURE;
        copy_fixed_str(hello.player_name, sizeof(hello.player_name), "GarbageProbe");
        std::vector<uint8_t> good;
        {
            const std::vector<uint8_t> payload = encode_payload(hello);
            encode_frame(MsgType::Hello, 2, payload.data(), static_cast<uint32_t>(payload.size()),
                         good);
        }
        probe.insert(probe.end(), good.begin(), good.end());
        PGMP_ASSERT(send_all_raw(raw, probe.data(), probe.size()));

        StreamDecoder decoder;
        DecodedPacket pkt;
        PGMP_ASSERT(recv_packet_raw(raw, decoder, pkt, kPacketTimeoutMs));
        PGMP_ASSERT(pkt.type == MsgType::HelloAck);
        MsgHelloAck ack{};
        PGMP_ASSERT(decode_message(pkt, MsgType::HelloAck, ack));
        PGMP_ASSERT_EQ(static_cast<unsigned>(ack.accepted), 1u);
        close_native_socket(raw);
        PGMP_ASSERT(wait_until([&]() {
            return host_peer.state() == ConnState::Listening && !host_peer.is_connected();
        }, 3000));
        crc_after_probe = host_peer.crc_errors();
        PGMP_ASSERT(crc_after_probe >= 1u);
    }
    PGMP_ASSERT_EQ(host_peer.listener_bind_count(), static_cast<uint64_t>(1));
    PGMP_ASSERT(verify_decoder_garbage_bounded());

    EventDeduplicator dedup;
    for (int cycle = 0; cycle < iterations; ++cycle) {
        TcpPeer client_peer;
        client_peer.set_packet_callback([&client_inbox](const DecodedPacket& pkt) {
            client_inbox.push(pkt);
        });
        client_economy.set_transport(&client_peer);
        client_souls.set_transport(&client_peer);

        NetConfig client_cfg{};
        client_cfg.role = Role::Client;
        client_cfg.host = "127.0.0.1";
        client_cfg.port = port;
        client_cfg.player_name = "Client" + std::to_string(cycle);
        client_cfg.auto_reconnect = false;
        PGMP_ASSERT(client_peer.start(client_cfg));
        PGMP_ASSERT(wait_until([&]() {
            return host_peer.is_connected() && client_peer.is_connected();
        }, kConnectTimeoutMs));
        PGMP_ASSERT_EQ(host_peer.listener_bind_count(), static_cast<uint64_t>(1));
        const uint32_t cycle_seed = host_peer.session_seed();
        PGMP_ASSERT(cycle_seed != 0);
        PGMP_ASSERT_EQ(cycle_seed, client_peer.session_seed());

        host_canonical.revision = 100u + static_cast<uint32_t>(cycle);
        host_canonical.session_seed = cycle_seed;

        MsgResyncRequest resync{};
        resync.match_id = match_id;
        resync.current_revision = host_canonical.revision - 1u;
        resync.reason = 2;
        PGMP_ASSERT(client_peer.send_message(MsgType::ResyncRequest, resync));
        {
            DecodedPacket pkt;
            PGMP_ASSERT(host_inbox.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::ResyncRequest);
            MsgResyncRequest got{};
            PGMP_ASSERT(decode_message(pkt, MsgType::ResyncRequest, got));
            PGMP_ASSERT_EQ(got.match_id, match_id);
            PGMP_ASSERT_EQ(got.current_revision, host_canonical.revision - 1u);
        }

        const std::vector<uint8_t> payload = encode_full_snapshot(host_canonical);
        PGMP_ASSERT(host_peer.send_raw(MsgType::FullStateSnapshot, payload.data(),
                                       static_cast<uint32_t>(payload.size())));
        {
            DecodedPacket pkt;
            PGMP_ASSERT(client_inbox.wait_pop(pkt, kPacketTimeoutMs));
            PGMP_ASSERT(pkt.type == MsgType::FullStateSnapshot);
            CanonicalMatchState snap{};
            PGMP_ASSERT(decode_full_snapshot(pkt, snap));
            PGMP_ASSERT(snap == host_canonical);
            PGMP_ASSERT_EQ(compute_state_hash(snap), compute_state_hash(host_canonical));
            PGMP_ASSERT_EQ(snap.session_seed, cycle_seed);
        }

        client_economy.begin_new_match(match_id);
        global.set_live_pointers(client_main.data(), client_progress.data(), client_soul.data(),
                                 nullptr);
        PGMP_ASSERT(client_economy.reconcile_from_snapshot(host_canonical.economy));
        PGMP_ASSERT(client_economy.reconcile_from_snapshot(host_canonical.economy));
        PGMP_ASSERT_EQ(read_progress_coins(client_progress), 280);
        PGMP_ASSERT_EQ(client_economy.local_balance(), 280);
        PGMP_ASSERT_EQ(client_economy.peer_balance(), 450);
        PGMP_ASSERT(client_economy.fair_pvp_baseline_applied());
        PGMP_ASSERT(!client_economy.apply_fair_pvp_baseline(client_progress.data(),
                                                            client_main.data(), 999, 3.0f,
                                                            3.0f, 3.0f));
        PGMP_ASSERT_EQ(read_progress_coins(client_progress), 280);
        PGMP_ASSERT(ue::read_mem<float>(client_main.data(),
                                        ue::off::MGS_CoinGainedMultiplier) == 1.25f);
        PGMP_ASSERT(ue::read_mem<float>(client_main.data(),
                                        ue::off::MGS_CoinUsedMultiplier) == 0.75f);
        PGMP_ASSERT(ue::read_mem<float>(client_main.data(),
                                        ue::off::MGS_FamCoinGainedMultiplier) == 2.0f);

        {
            const bool first_new = client_souls.begin_new_match(match_id);
            PGMP_ASSERT_EQ(first_new, cycle == 0);
        }
        PGMP_ASSERT(client_souls.reconcile_from_snapshot(client_soul.data(), host_canonical));
        PGMP_ASSERT(client_souls.reconcile_from_snapshot(client_soul.data(), host_canonical));
        PGMP_ASSERT(client_souls.fair_pvp_baseline_applied());
        PGMP_ASSERT(client_souls.has_saved_originals());
        PGMP_ASSERT_EQ(client_souls.current_match_id(), match_id);
        PGMP_ASSERT(std::memcmp(client_soul.data() + ue::off::Soul_CachedPassiveTotals,
                                &converged_passive, SOUL_RAW_STATE_BYTES) == 0);
        PGMP_ASSERT(std::memcmp(client_soul.data() + ue::off::Soul_ActiveRoundTotals,
                                &converged_active, SOUL_RAW_STATE_BYTES) == 0);
        PGMP_ASSERT(!client_souls.apply_fair_pvp_baseline(client_soul.data(), match_id));
        PGMP_ASSERT(std::memcmp(client_soul.data() + ue::off::Soul_CachedPassiveTotals,
                                &converged_passive, SOUL_RAW_STATE_BYTES) == 0);
        PGMP_ASSERT(std::memcmp(client_soul.data() + ue::off::Soul_ActiveRoundTotals,
                                &converged_active, SOUL_RAW_STATE_BYTES) == 0);

        global.set_live_pointers(host_main.data(), host_progress.data(), host_soul.data(), nullptr);
        PGMP_ASSERT(host_economy.fair_pvp_baseline_applied());
        PGMP_ASSERT(!host_economy.apply_fair_pvp_baseline(host_progress.data(),
                                                          host_main.data(), 999, 3.0f, 3.0f,
                                                          3.0f));
        PGMP_ASSERT_EQ(read_progress_coins(host_progress), 450);
        PGMP_ASSERT(host_souls.fair_pvp_baseline_applied());
        PGMP_ASSERT(!host_souls.apply_fair_pvp_baseline(host_soul.data(), match_id));
        PGMP_ASSERT(std::memcmp(host_soul.data() + ue::off::Soul_CachedPassiveTotals,
                                &converged_passive, SOUL_RAW_STATE_BYTES) == 0);

        const uint32_t host_seq = static_cast<uint32_t>(cycle * 2 + 1);
        const uint32_t client_seq = static_cast<uint32_t>(cycle * 2 + 2);
        const uint32_t revision = static_cast<uint32_t>(cycle + 1);
        PGMP_ASSERT(dedup.accept(match_id, PlayerSlot::Host, host_seq));
        PGMP_ASSERT(!dedup.accept(match_id, PlayerSlot::Host, host_seq));
        PGMP_ASSERT(dedup.is_stale(match_id, PlayerSlot::Host, host_seq));
        PGMP_ASSERT(dedup.accept(match_id, PlayerSlot::Client, client_seq));
        PGMP_ASSERT(!dedup.accept(match_id, PlayerSlot::Client, client_seq));
        if (cycle > 0) {
            PGMP_ASSERT(!dedup.accept(match_id, PlayerSlot::Host, host_seq - 1u));
            PGMP_ASSERT(!dedup.accept(match_id, PlayerSlot::Client, client_seq - 1u));
        }
        PGMP_ASSERT_EQ(dedup.last_seq(match_id, PlayerSlot::Host), host_seq);
        PGMP_ASSERT_EQ(dedup.last_seq(match_id, PlayerSlot::Client), client_seq);
        PGMP_ASSERT(dedup.accept_revision(match_id, revision));
        PGMP_ASSERT(!dedup.accept_revision(match_id, revision));
        if (cycle > 0) {
            PGMP_ASSERT(!dedup.accept_revision(match_id, revision - 1u));
        }
        PGMP_ASSERT_EQ(dedup.last_revision(match_id), revision);

        client_peer.stop();
        PGMP_ASSERT(wait_until([&]() {
            return !host_peer.is_connected() && host_peer.state() == ConnState::Listening;
        }, 3000));
        PGMP_ASSERT_EQ(host_peer.listener_bind_count(), static_cast<uint64_t>(1));
        client_economy.set_transport(nullptr);
        client_souls.set_transport(nullptr);
        client_inbox.clear();
        host_inbox.clear();
    }

    PGMP_ASSERT_EQ(host_peer.listener_bind_count(), static_cast<uint64_t>(1));
    PGMP_ASSERT_EQ(host_connected_count.load(), iterations + 1);
    PGMP_ASSERT_EQ(host_peer.crc_errors(), crc_after_probe);
    host_peer.stop();
    reset_global_context();
}

struct SaveCallLog {
    int async_calls = 0;
    int delete_calls = 0;
    int skill_calls = 0;
    bool async_return = false;
    bool delete_return = false;
};

SaveCallLog g_save_call_log{};

void reset_save_call_log() {
    g_save_call_log = SaveCallLog{};
}

bool scenario_async_save(void*, void*, void*, void*) {
    ++g_save_call_log.async_calls;
    return g_save_call_log.async_return;
}

bool scenario_delete_save(void*, void*, void*, void*) {
    ++g_save_call_log.delete_calls;
    return g_save_call_log.delete_return;
}

void scenario_save_skill(void*, void*, void*, void*) {
    ++g_save_call_log.skill_calls;
}

uint64_t fnv1a_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    PGMP_ASSERT(in.is_open());
    uint64_t hash = 14695981039346656037ull;
    char c = 0;
    while (in.get(c)) {
        hash ^= static_cast<uint8_t>(c);
        hash *= 1099511628211ull;
    }
    return hash;
}

std::vector<uint8_t> read_file_bytes(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    PGMP_ASSERT(in.is_open());
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(in),
                                std::istreambuf_iterator<char>());
}

void write_file_bytes(const std::filesystem::path& path, const std::vector<uint8_t>& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    PGMP_ASSERT(out.is_open());
    if (!bytes.empty()) {
        out.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
    }
    out.flush();
    PGMP_ASSERT(out.good());
}

void write_sandbox_scalars(std::vector<uint8_t>& progress, int32_t base) {
    static const uintptr_t kOffsets[15] = {
        ue::off::Progress_CurrentGameLevel,
        ue::off::Progress_BaseHandLimit,
        ue::off::Progress_CurrentCoins,
        ue::off::Progress_CurrentAlcoholMax,
        ue::off::Progress_PersistentAlcoholMaxBonus,
        ue::off::Progress_CurrentLP,
        ue::off::Progress_CurrentMaxLP,
        ue::off::Progress_CurrentPlayerLevel,
        ue::off::Progress_CurrentTotalXP,
        ue::off::Progress_CurrentRunAlcoholConsumed,
        ue::off::Progress_CurrentSoulCapacity,
        ue::off::Progress_CurrentSoulVariety,
        ue::off::Progress_CurrentRound,
        ue::off::Progress_ClearedRound,
        ue::off::Progress_CurrentLevelWinCount,
    };
    for (size_t i = 0; i < 15; ++i) {
        ue::write_mem<int32_t>(progress.data(), kOffsets[i],
                               base + static_cast<int32_t>(i * 7));
    }
}

void verify_sandbox_snapshot(const SaveSandboxSnapshot& snap, int32_t base) {
    PGMP_ASSERT_EQ(snap.current_game_level, base + 0 * 7);
    PGMP_ASSERT_EQ(snap.base_hand_limit, base + 1 * 7);
    PGMP_ASSERT_EQ(snap.current_coins, base + 2 * 7);
    PGMP_ASSERT_EQ(snap.current_alcohol_max, base + 3 * 7);
    PGMP_ASSERT_EQ(snap.persistent_alcohol_max_bonus, base + 4 * 7);
    PGMP_ASSERT_EQ(snap.current_lp, base + 5 * 7);
    PGMP_ASSERT_EQ(snap.current_max_lp, base + 6 * 7);
    PGMP_ASSERT_EQ(snap.current_player_level, base + 7 * 7);
    PGMP_ASSERT_EQ(snap.current_total_xp, base + 8 * 7);
    PGMP_ASSERT_EQ(snap.current_run_alcohol_consumed, base + 9 * 7);
    PGMP_ASSERT_EQ(snap.current_soul_capacity, base + 10 * 7);
    PGMP_ASSERT_EQ(snap.current_soul_variety, base + 11 * 7);
    PGMP_ASSERT_EQ(snap.current_round, base + 12 * 7);
    PGMP_ASSERT_EQ(snap.cleared_round, base + 13 * 7);
    PGMP_ASSERT_EQ(snap.current_level_win_count, base + 14 * 7);
}

CreateFileRequest read_request() {
    return CreateFileRequest{0x80000000u, 3u, 0x00000080u};
}

CreateFileRequest write_request() {
    return CreateFileRequest{0x40000000u, 3u, 0x00000080u};
}

void scenario_s3_impl(int iterations) {
    if (iterations < 1) iterations = 1;
    for (int iter = 0; iter < iterations; ++iter) {
        pgmp_test::TempDir temp_dir("pgmp_scenario_s3");
        const std::filesystem::path sav_a = temp_dir.file("slot_a.sav");
        const std::filesystem::path sav_b = temp_dir.file("slot_b.sav");
        std::vector<uint8_t> bytes_a(2048, 0);
        std::vector<uint8_t> bytes_b(3072, 0);
        for (size_t i = 0; i < bytes_a.size(); ++i) {
            bytes_a[i] = static_cast<uint8_t>((i * 29u + 7u + static_cast<size_t>(iter)) & 0xFFu);
        }
        for (size_t i = 0; i < bytes_b.size(); ++i) {
            bytes_b[i] = static_cast<uint8_t>((i * 17u + 3u) & 0xFFu);
        }
        write_file_bytes(sav_a, bytes_a);
        write_file_bytes(sav_b, bytes_b);
        const auto size_a_before = std::filesystem::file_size(sav_a);
        const auto size_b_before = std::filesystem::file_size(sav_b);
        const uint64_t hash_a_before = fnv1a_file(sav_a);
        const uint64_t hash_b_before = fnv1a_file(sav_b);
        PGMP_ASSERT_EQ(size_a_before, static_cast<uintmax_t>(bytes_a.size()));
        PGMP_ASSERT_EQ(size_b_before, static_cast<uintmax_t>(bytes_b.size()));

        std::vector<uint8_t> progress(0x340, 0x3Cu);
        std::vector<uint8_t> soul(0x340, 0x5Au);
        write_sandbox_scalars(progress, 100);
        const ue::FBCS_SoulModifierTotals passive_orig = make_soul_totals(0x11, 1.5f);
        const ue::FBCS_SoulModifierTotals active_orig = make_soul_totals(0x71, 0.75f);
        ue::write_mem<ue::FBCS_SoulModifierTotals>(soul.data(),
                                                   ue::off::Soul_CachedPassiveTotals,
                                                   passive_orig);
        ue::write_mem<ue::FBCS_SoulModifierTotals>(soul.data(), ue::off::Soul_ActiveRoundTotals,
                                                   active_orig);
        const std::vector<uint8_t> progress_original = progress;
        const std::vector<uint8_t> soul_original = soul;

        SaveIsolation isolation;
        PGMP_ASSERT(!isolation.is_protection_active());
        PGMP_ASSERT(isolation.enable_protection(0));
        PGMP_ASSERT(isolation.is_protection_active());
        PGMP_ASSERT(isolation.enable_protection(0));

        isolation.sandbox().capture_once(progress.data(), soul.data());
        PGMP_ASSERT(isolation.sandbox().has_snapshot());
        const SaveSandboxSnapshot snap = isolation.sandbox().snapshot();
        verify_sandbox_snapshot(snap, 100);
        PGMP_ASSERT(std::memcmp(&snap.cached_passive_totals, &passive_orig,
                                sizeof(passive_orig)) == 0);
        PGMP_ASSERT(std::memcmp(&snap.active_round_totals, &active_orig,
                                sizeof(active_orig)) == 0);

        write_sandbox_scalars(progress, 9000);
        const ue::FBCS_SoulModifierTotals passive_mut = make_soul_totals(0xC3, 0.25f);
        const ue::FBCS_SoulModifierTotals active_mut = make_soul_totals(0x3C, 3.0f);
        ue::write_mem<ue::FBCS_SoulModifierTotals>(soul.data(),
                                                   ue::off::Soul_CachedPassiveTotals,
                                                   passive_mut);
        ue::write_mem<ue::FBCS_SoulModifierTotals>(soul.data(), ue::off::Soul_ActiveRoundTotals,
                                                   active_mut);
        PGMP_ASSERT(progress != progress_original);
        PGMP_ASSERT(soul != soul_original);
        isolation.sandbox().capture_once(progress.data(), soul.data());
        verify_sandbox_snapshot(isolation.sandbox().snapshot(), 100);

        alignas(16) uint8_t achievement[8] = {0xE9, 0xFB, 0xF6, 0x6E, 0xFF, 0xCC, 0xCC, 0xCC};
        const uint8_t achievement_backup[8] = {0xE9, 0xFB, 0xF6, 0x6E,
                                               0xFF, 0xCC, 0xCC, 0xCC};
        PGMP_ASSERT(!apply_achievement_patch(nullptr, true));
        PGMP_ASSERT(!apply_achievement_patch(achievement, false));
        PGMP_ASSERT(apply_achievement_patch(achievement, true));
        PGMP_ASSERT_EQ(static_cast<int>(achievement[0]), 0xB0);
        PGMP_ASSERT_EQ(static_cast<int>(achievement[1]), 0x01);
        PGMP_ASSERT_EQ(static_cast<int>(achievement[2]), 0xC3);
        PGMP_ASSERT_EQ(static_cast<int>(achievement[3]), 0x90);
        PGMP_ASSERT_EQ(static_cast<int>(achievement[4]), 0x90);
        PGMP_ASSERT(!apply_achievement_patch(achievement, true));
        alignas(16) uint8_t wrong_code[5] = {0x32, 0xC0, 0xC3, 0x90, 0x90};
        PGMP_ASSERT(!apply_achievement_patch(wrong_code, true));
        PGMP_ASSERT_EQ(static_cast<int>(wrong_code[0]), 0x32);

        GameContext& ctx = GameContext::instance();
        ctx.set_test_mode(true);
        ctx.set_live_pointers(nullptr, nullptr, nullptr, nullptr);
        ctx.set_save_guard_active(true);
        ctx.set_net_status("connected");
        ctx.refresh_snapshot();

        const uint64_t blocked_before = isolation.blocked_save_count();
        reset_save_call_log();
        int self = 0;
        int a2 = 0;
        int a3 = 0;
        int a4 = 0;

        PGMP_ASSERT(isolation.mode() == SaveIsolationMode::Redirect);
        PGMP_ASSERT(isolation.mp_save_folder() == L"SaveGames_MP");
        PGMP_ASSERT_EQ(isolation.redirected_file_op_count(), static_cast<uint64_t>(0));
        g_save_call_log.async_return = true;
        PGMP_ASSERT(isolation.on_async_save_internal(&self, &scenario_async_save, &a2, &a3, &a4));
        g_save_call_log.delete_return = true;
        PGMP_ASSERT(isolation.on_delete_save_data(&self, &scenario_delete_save, &a2, &a3, &a4));
        isolation.on_save_skill_to_save(&self, &scenario_save_skill, &a2, &a3, &a4);
        PGMP_ASSERT_EQ(g_save_call_log.async_calls, 1);
        PGMP_ASSERT_EQ(g_save_call_log.delete_calls, 1);
        PGMP_ASSERT_EQ(g_save_call_log.skill_calls, 1);
        PGMP_ASSERT_EQ(isolation.blocked_save_count(), blocked_before);
        PGMP_ASSERT_EQ(isolation.blocked_file_write_count(), static_cast<uint64_t>(0));

        std::wstring redirected_path;
        PGMP_ASSERT(redirect_save_path(
            L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames\\slot.sav",
            redirected_path));
        PGMP_ASSERT(redirected_path ==
                    L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames_MP\\slot.sav");
        std::wstring redirected_tmp;
        PGMP_ASSERT(redirect_save_path(
            L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames\\slot.sav.tmp",
            redirected_tmp));
        PGMP_ASSERT(redirected_tmp ==
                    L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames_MP\\slot.sav.tmp");
        std::wstring redirected_direct;
        PGMP_ASSERT(redirect_save_path(
            L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\direct.sav", redirected_direct));
        PGMP_ASSERT(redirected_direct ==
                    L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames_MP\\direct.sav");
        std::wstring untouched = L"<untouched>";
        PGMP_ASSERT(!redirect_save_path(
            L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames_MP\\slot.sav", untouched));
        PGMP_ASSERT(untouched == L"<untouched>");
        PGMP_ASSERT(!redirect_save_path(
            L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\pukey_mp.ini", untouched));
        PGMP_ASSERT(untouched == L"<untouched>");

        isolation.set_mode(SaveIsolationMode::Block);
        reset_save_call_log();
        g_save_call_log.async_return = false;
        const uint64_t blocked_before_block = isolation.blocked_save_count();
        PGMP_ASSERT(isolation.on_async_save_internal(&self, &scenario_async_save, &a2, &a3, &a4));
        g_save_call_log.delete_return = true;
        PGMP_ASSERT(!isolation.on_delete_save_data(&self, &scenario_delete_save, &a2, &a3, &a4));
        isolation.on_save_skill_to_save(&self, &scenario_save_skill, &a2, &a3, &a4);
        PGMP_ASSERT_EQ(g_save_call_log.async_calls, 0);
        PGMP_ASSERT_EQ(g_save_call_log.delete_calls, 0);
        PGMP_ASSERT_EQ(g_save_call_log.skill_calls, 0);
        PGMP_ASSERT_EQ(isolation.blocked_save_count(), blocked_before_block + 3u);
        PGMP_ASSERT_EQ(isolation.blocked_file_write_count(), static_cast<uint64_t>(0));

        const std::wstring_view save_path =
            L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames\\slot.sav";
        const std::wstring_view mixed_path =
            L"C:/GAME/pukey_GOddess_SHOT_trick/SAVED/SaveGames/SubDir/Slot.SAV";
        const std::wstring_view extended_path =
            L"\\\\?\\C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames\\slot.sav";
        const std::wstring_view dot_path =
            L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\Temp\\..\\SaveGames\\slot.sav";
        auto blocks = [](std::wstring_view path, const CreateFileRequest& req) {
            return should_block_save_path(path, req, true);
        };
        auto allows = [](std::wstring_view path, const CreateFileRequest& req) {
            return !should_block_save_path(path, req, true);
        };
        PGMP_ASSERT(blocks(save_path, write_request()));
        PGMP_ASSERT(blocks(save_path, CreateFileRequest{0x10000000u, 3u, 0x00000080u}));
        PGMP_ASSERT(blocks(save_path, CreateFileRequest{0x00000002u, 3u, 0x00000080u}));
        PGMP_ASSERT(blocks(save_path, CreateFileRequest{0x00000004u, 3u, 0x00000080u}));
        PGMP_ASSERT(blocks(save_path, CreateFileRequest{0x00010000u, 3u, 0x00000080u}));
        PGMP_ASSERT(blocks(save_path, CreateFileRequest{0x80000000u, 1u, 0x00000080u}));
        PGMP_ASSERT(blocks(save_path, CreateFileRequest{0x80000000u, 2u, 0x00000080u}));
        PGMP_ASSERT(blocks(save_path, CreateFileRequest{0x80000000u, 5u, 0x00000080u}));
        PGMP_ASSERT(blocks(save_path, CreateFileRequest{0x80000000u, 3u, 0x04000000u}));
        PGMP_ASSERT(blocks(mixed_path, write_request()));
        PGMP_ASSERT(blocks(extended_path, write_request()));
        PGMP_ASSERT(blocks(dot_path, write_request()));
        PGMP_ASSERT(blocks(L"C:\\Game\\Saved\\SaveGames\\slot.sav", write_request()));
        PGMP_ASSERT(allows(save_path, read_request()));
        PGMP_ASSERT(allows(L"\\\\?\\C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames\\slot.sav",
                           read_request()));
        PGMP_ASSERT(allows(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\pukey_mp.ini",
                           write_request()));
        PGMP_ASSERT(allows(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\Logs\\pukey_mp.log",
                           write_request()));
        PGMP_ASSERT(allows(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames\\slot.sav.bak",
                           write_request()));
        PGMP_ASSERT(allows(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames\\settings.txt",
                           write_request()));
        PGMP_ASSERT_EQ(std::filesystem::file_size(sav_a), size_a_before);
        PGMP_ASSERT_EQ(std::filesystem::file_size(sav_b), size_b_before);
        PGMP_ASSERT_EQ(fnv1a_file(sav_a), hash_a_before);
        PGMP_ASSERT_EQ(fnv1a_file(sav_b), hash_b_before);

        isolation.sandbox().restore_and_clear(progress.data(), soul.data());
        PGMP_ASSERT(!isolation.sandbox().has_snapshot());
        PGMP_ASSERT(progress == progress_original);
        PGMP_ASSERT(soul == soul_original);
        PGMP_ASSERT_EQ(static_cast<int>(achievement[0]), 0xB0);

        isolation.disable_protection(0);
        PGMP_ASSERT(!isolation.is_protection_active());
        isolation.disable_protection(0);

        PGMP_ASSERT(apply_achievement_patch(achievement, false));
        PGMP_ASSERT(std::memcmp(achievement, achievement_backup, sizeof(achievement)) == 0);
        PGMP_ASSERT(!apply_achievement_patch(achievement, false));

        PGMP_ASSERT_EQ(std::filesystem::file_size(sav_a), size_a_before);
        PGMP_ASSERT_EQ(std::filesystem::file_size(sav_b), size_b_before);
        PGMP_ASSERT_EQ(fnv1a_file(sav_a), hash_a_before);
        PGMP_ASSERT_EQ(fnv1a_file(sav_b), hash_b_before);
        PGMP_ASSERT(read_file_bytes(sav_a) == bytes_a);
        PGMP_ASSERT(read_file_bytes(sav_b) == bytes_b);

        ctx.set_save_guard_active(false);
        ctx.set_net_status("offline");
        ctx.refresh_snapshot();
        PGMP_ASSERT(!should_block_save_path(save_path, write_request(), false));
        const uint64_t blocked_after_mp = isolation.blocked_save_count();
        reset_save_call_log();
        g_save_call_log.async_return = true;
        PGMP_ASSERT(isolation.on_async_save_internal(&self, &scenario_async_save, &a2, &a3, &a4));
        g_save_call_log.delete_return = true;
        PGMP_ASSERT(isolation.on_delete_save_data(&self, &scenario_delete_save, &a2, &a3, &a4));
        isolation.on_save_skill_to_save(&self, &scenario_save_skill, &a2, &a3, &a4);
        PGMP_ASSERT_EQ(g_save_call_log.async_calls, 1);
        PGMP_ASSERT_EQ(g_save_call_log.delete_calls, 1);
        PGMP_ASSERT_EQ(g_save_call_log.skill_calls, 1);
        PGMP_ASSERT_EQ(isolation.blocked_save_count(), blocked_after_mp);

        const std::filesystem::path offline_sav = temp_dir.file("offline_passthrough.sav");
        std::vector<uint8_t> offline_bytes(512, 0);
        for (size_t i = 0; i < offline_bytes.size(); ++i) {
            offline_bytes[i] = static_cast<uint8_t>((i * 5u + 1u) & 0xFFu);
        }
        write_file_bytes(offline_sav, offline_bytes);
        PGMP_ASSERT(read_file_bytes(offline_sav) == offline_bytes);
        PGMP_ASSERT_EQ(std::filesystem::file_size(offline_sav),
                       static_cast<uintmax_t>(offline_bytes.size()));
    }
    reset_global_context();
}

class RecordingTransport : public ISyncTransport {
public:
    bool send_raw(MsgType type, const void* payload, uint32_t len) override {
        if (!connected) return false;
        Sent sent_item{type, {}};
        if (len > 0 && payload != nullptr) {
            const auto* bytes = static_cast<const uint8_t*>(payload);
            sent_item.payload.assign(bytes, bytes + len);
        }
        sends.push_back(std::move(sent_item));
        return true;
    }

    bool is_connected() const override { return connected; }
    Role role() const override { return role_value; }
    uint32_t session_seed() const override { return seed; }

    struct Sent {
        MsgType type;
        std::vector<uint8_t> payload;
    };

    bool connected = true;
    Role role_value = Role::Host;
    uint32_t seed = 0x12345678u;
    std::vector<Sent> sends;
};

void scenario_s4_impl(int iterations) {
    if (iterations < 1) iterations = 1;
    reset_global_context();
    GameContext& global = GameContext::instance();
    global.set_test_mode(true);

    constexpr size_t kImageSpan = 0x05000000u;
    std::vector<uint8_t> image(kImageSpan, 0);
    for (const auto& spec : kPrologueManifest) {
        PGMP_ASSERT(spec.rva + spec.patch_len <= image.size());
        std::memcpy(image.data() + spec.rva, spec.expected, spec.patch_len);
    }
    const uintptr_t image_base = reinterpret_cast<uintptr_t>(image.data());

    for (int iter = 0; iter < iterations; ++iter) {
        PGMP_ASSERT_EQ(kPrologueManifest.size(), static_cast<size_t>(36));
        PGMP_ASSERT_EQ(kPrologueSpecCount, static_cast<size_t>(36));
        std::string reason = "unset";
        PGMP_ASSERT(preflight_all_prologues(image_base, &reason));
        PGMP_ASSERT(reason.empty());
        for (const auto& spec : kPrologueManifest) {
            std::vector<uint8_t> bytes(spec.patch_len);
            std::memcpy(bytes.data(), spec.expected, spec.patch_len);
            PGMP_ASSERT(verify_prologue_bytes(spec, bytes.data(), bytes.size()));
            for (size_t i = 0; i < spec.patch_len; ++i) {
                bytes[i] ^= 0x01u;
                PGMP_ASSERT(!verify_prologue_bytes(spec, bytes.data(), bytes.size()));
                bytes[i] ^= 0x01u;
            }
            PGMP_ASSERT(!verify_prologue_bytes(spec, bytes.data(), spec.patch_len - 1u));
            PGMP_ASSERT(!verify_prologue_bytes(spec, nullptr, spec.patch_len));
            const uint8_t saved = image[spec.rva];
            image[spec.rva] ^= 0x01u;
            PGMP_ASSERT(!preflight_all_prologues(image_base, &reason));
            PGMP_ASSERT(!reason.empty());
            image[spec.rva] = saved;
            PGMP_ASSERT(preflight_all_prologues(image_base, &reason));
        }
        {
            const PrologueSpec* spec = find_prologue_spec(HookId::SelectGlass_Algorithm);
            PGMP_ASSERT(spec != nullptr);
            std::vector<uint8_t> bytes(spec->patch_len);
            std::memcpy(bytes.data(), spec->expected, spec->patch_len);
            bytes[0] ^= 0x80u;
            InlineHook hook;
            void* detour = reinterpret_cast<void*>(0x1234);
            PGMP_ASSERT(!hook.install_verified(bytes.data(), detour, *spec));
            PGMP_ASSERT(!hook.active());
        }

        {
            const uint16_t port = reserve_free_port();
            TcpPeer host;
            NetConfig cfg{};
            cfg.role = Role::Host;
            cfg.host = "127.0.0.1";
            cfg.port = port;
            cfg.player_name = "S4Host";
            cfg.auto_reconnect = false;
            PGMP_ASSERT(host.start(cfg));
            PGMP_ASSERT(wait_until([&]() { return host.state() == ConnState::Listening; },
                                   2000));
            auto probe = [&](uint16_t version, uint32_t build, uint8_t expected_accepted) {
                NativeSocket s = connect_raw(port);
                MsgHello hello{};
                hello.protocol_version = version;
                hello.role = static_cast<uint8_t>(Role::Client);
                hello.game_build = build;
                copy_fixed_str(hello.player_name, sizeof(hello.player_name), "Probe");
                std::vector<uint8_t> payload = encode_payload(hello);
                std::vector<uint8_t> frame;
                encode_frame(MsgType::Hello, 1, payload.data(),
                             static_cast<uint32_t>(payload.size()), frame);
                PGMP_ASSERT(send_all_raw(s, frame.data(), frame.size()));
                StreamDecoder decoder;
                DecodedPacket pkt;
                PGMP_ASSERT(recv_packet_raw(s, decoder, pkt, kPacketTimeoutMs));
                PGMP_ASSERT(pkt.type == MsgType::HelloAck);
                MsgHelloAck ack{};
                PGMP_ASSERT(decode_message(pkt, MsgType::HelloAck, ack));
                PGMP_ASSERT_EQ(static_cast<unsigned>(ack.accepted),
                               static_cast<unsigned>(expected_accepted));
                close_native_socket(s);
                PGMP_ASSERT(wait_until([&]() {
                    return host.state() == ConnState::Listening && !host.is_connected();
                }, 3000));
            };
            probe(1, GAME_BUILD_SIGNATURE, 0);
            probe(PROTOCOL_VERSION, 0x11223344u, 0);
            probe(PROTOCOL_VERSION, GAME_BUILD_SIGNATURE, 1);
            PGMP_ASSERT_EQ(host.listener_bind_count(), static_cast<uint64_t>(1));
            host.stop();
        }

        global.set_test_mode(true);
        global.set_live_pointers(nullptr, nullptr, nullptr, nullptr);
        std::atomic<int> failures{0};
        UiSnapshotCache ui_cache;
        LiveGameSnapshotV2 ui_expected{};
        {
            GameContext ui_ctx;
            ui_ctx.set_test_mode(true);
            std::vector<uint8_t> main(0x800, 0);
            std::vector<uint8_t> progress(0x400, 0);
            std::vector<uint8_t> soul(0x340, 0);
            std::vector<uint8_t> glass(0x400, 0);
            ue::write_mem<int32_t>(main.data(), ue::off::MGS_CurrentTurn, 12);
            ue::write_mem<int32_t>(main.data(), ue::off::MGS_FamRuleGauge, 4);
            ue::write_mem<int32_t>(progress.data(), ue::off::Progress_CurrentCoins, 321);
            ue::write_mem<int32_t>(progress.data(), ue::off::Progress_CurrentLP, 9);
            ue::write_mem<int32_t>(progress.data(), ue::off::Progress_CurrentSoulVariety, 5);
            ue::write_mem<ue::FBCS_SoulModifierTotals>(
                soul.data(), ue::off::Soul_ActiveRoundTotals, make_soul_totals(9, 1.5f));
            ui_ctx.set_live_pointers(main.data(), progress.data(), soul.data(), glass.data());
            ui_ctx.set_net_status("connected");
            ui_ctx.set_state_name("SelectGlass");
            ui_ctx.set_fair_pvp(true);
            ui_ctx.set_peer_coins(77);
            ui_ctx.refresh_snapshot();
            ui_expected = ui_ctx.snapshot();
            ui_cache.update(ui_expected);
            for (auto& b : main) b = 0xCCu;
            for (auto& b : progress) b = 0xCCu;
            for (auto& b : soul) b = 0xCCu;
            ui_ctx.set_live_pointers(nullptr, nullptr, nullptr, nullptr);
            PGMP_ASSERT(ui_ctx.snapshot().turn == 12);
            PGMP_ASSERT(ui_ctx.snapshot().local_coins == 321);
        }

        constexpr int kThreadsPerKind = 2;
        std::vector<std::thread> workers;
        const int worker_iters = 300 * iterations;
        for (int t = 0; t < kThreadsPerKind; ++t) {
            workers.emplace_back([&]() {
                const char* known = "123456789";
                const uint32_t expected_known = compute_crc32(known, 9);
                std::vector<uint8_t> data(4096);
                for (size_t i = 0; i < data.size(); ++i) {
                    data[i] = static_cast<uint8_t>((i * 37u + 11u) & 0xFFu);
                }
                const uint32_t expected = compute_crc32(data.data(), data.size());
                for (int i = 0; i < worker_iters; ++i) {
                    if (compute_crc32(known, 9) != expected_known ||
                        compute_crc32(data.data(), data.size()) != expected) {
                        failures.fetch_add(1);
                    }
                }
            });
        }
        for (int t = 0; t < kThreadsPerKind; ++t) {
            workers.emplace_back([&, t]() {
                RecordingTransport transport;
                transport.connected = true;
                transport.role_value = Role::Host;
                SyncEconomy economy(&transport);
                SyncRules rules(&transport);
                SyncSouls souls(&transport);
                std::vector<uint8_t> progress(0x400, 0);
                std::vector<uint8_t> main(0x800, 0);
                std::vector<uint8_t> soul(0x340, 0);
                std::vector<int32_t> pairs;
                ue::write_mem<float>(main.data(), ue::off::MGS_CoinGainedMultiplier, 1.0f);
                ue::write_mem<float>(main.data(), ue::off::MGS_CoinUsedMultiplier, 1.0f);
                ue::write_mem<float>(main.data(), ue::off::MGS_FamCoinGainedMultiplier, 1.0f);
                economy.begin_new_match(77u + static_cast<uint32_t>(t));
                souls.begin_new_match(77u + static_cast<uint32_t>(t));
                write_soul_totals(soul, 1, 1.0f, 1, 1.0f);
                write_soul_pairs(soul, pairs, {});
                int32_t coins = 0;
                for (int i = 0; i < worker_iters; ++i) {
                    if (is_remote_apply_active() || remote_apply_depth() != 0) {
                        failures.fetch_add(1);
                    }
                    {
                        RemoteApplyGuard outer;
                        if (!is_remote_apply_active() || remote_apply_depth() != 1) {
                            failures.fetch_add(1);
                        }
                        {
                            RemoteApplyGuard middle;
                            {
                                RemoteApplyGuard inner;
                                if (remote_apply_depth() != 3) {
                                    failures.fetch_add(1);
                                }
                                coins += 10;
                                write_progress_coins(progress, coins);
                                if (economy.on_local_coin_changed(progress.data(), main.data(),
                                                                 0)) {
                                    failures.fetch_add(1);
                                }
                                rules.on_add_rule_gauge(main.data(), nullptr, nullptr,
                                                        &scenario_add_gauge_original);
                                rules.broadcast_rule_state(main.data());
                                ue::write_mem<int32_t>(
                                    soul.data(), ue::off::Soul_ActiveRoundTotals, 5 + i);
                                if (souls.on_local_acquire_soul(soul.data(), 100 + i, 1)) {
                                    failures.fetch_add(1);
                                }
                                if (!transport.sends.empty()) {
                                    failures.fetch_add(1);
                                }
                            }
                            if (remote_apply_depth() != 2) failures.fetch_add(1);
                        }
                        if (remote_apply_depth() != 1) failures.fetch_add(1);
                    }
                    if (is_remote_apply_active() || remote_apply_depth() != 0) {
                        failures.fetch_add(1);
                    }
                    coins += 10;
                    write_progress_coins(progress, coins);
                    if (!economy.on_local_coin_changed(progress.data(), main.data(), 0)) {
                        failures.fetch_add(1);
                    }
                    if (transport.sends.empty()) failures.fetch_add(1);
                    transport.sends.clear();
                    rules.notify_reroll(10, main.data());
                    if (transport.sends.empty()) failures.fetch_add(1);
                    transport.sends.clear();
                }
            });
        }
        for (int t = 0; t < kThreadsPerKind * 2; ++t) {
            workers.emplace_back([&]() {
                for (int i = 0; i < worker_iters; ++i) {
                    const LiveGameSnapshotV2 snap = ui_cache.get();
                    if (snap.turn != ui_expected.turn ||
                        snap.local_coins != ui_expected.local_coins ||
                        snap.net_status != ui_expected.net_status ||
                        snap.state_name != ui_expected.state_name ||
                        snap.soul_modifiers.HandLimitBonus !=
                            ui_expected.soul_modifiers.HandLimitBonus) {
                        failures.fetch_add(1);
                    }
                }
            });
        }

        if (!verify_decoder_garbage_bounded()) failures.fetch_add(1);

        for (std::thread& th : workers) th.join();
        PGMP_ASSERT_EQ(failures.load(), 0);
        PGMP_ASSERT_EQ(remote_apply_depth(), 0);

        {
            TcpPeer offline;
            NetConfig cfg{};
            cfg.role = Role::Offline;
            cfg.player_name = "OfflinePeer";
            PGMP_ASSERT(offline.start(cfg));
            PGMP_ASSERT(offline.role() == Role::Offline);
            PGMP_ASSERT(!offline.is_connected());
            MsgChat chat{};
            copy_fixed_str(chat.text, sizeof(chat.text), "offline");
            PGMP_ASSERT(!offline.send_raw(MsgType::Chat, &chat,
                                          static_cast<uint32_t>(sizeof(chat))));
            offline.stop();
        }

        {
            RecordingTransport tx;
            tx.connected = false;
            tx.role_value = Role::Offline;
            std::vector<uint8_t> main(0x800, 0);
            std::vector<uint8_t> progress(0x400, 0);
            std::vector<uint8_t> soul(0x340, 0);
            std::vector<uint8_t> glass(0x400, 0);
            std::vector<int32_t> pairs;
            SyncCards cards(&tx);
            SyncEconomy economy(&tx);
            SyncRules rules(&tx);
            SyncSouls souls(&tx);
            economy.begin_new_match(1);
            souls.begin_new_match(1);
            write_soul_totals(soul, 2, 1.0f, 3, 1.5f);
            write_soul_pairs(soul, pairs, {});
            PGMP_ASSERT(!cards.on_local_deck_setup(main.data()));
            PGMP_ASSERT(!cards.on_local_shuffle(glass.data()));
            write_progress_coins(progress, 100);
            PGMP_ASSERT(!economy.on_local_coin_changed(progress.data(), main.data(), 0));
            rules.notify_reroll(10, main.data());
            rules.on_add_rule_gauge(main.data(), nullptr, nullptr,
                                    &scenario_add_gauge_original);
            PGMP_ASSERT(!souls.on_local_acquire_soul(soul.data(), 5, 1));
            PGMP_ASSERT(tx.sends.empty());
        }

        {
            global.set_live_pointers(nullptr, nullptr, nullptr, nullptr);
            global.set_save_guard_active(false);
            global.set_net_status("offline");
            global.set_fair_pvp(false);
            global.refresh_snapshot();
            const std::wstring_view save_path =
                L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames\\slot.sav";
            PGMP_ASSERT(!should_block_save_path(save_path, write_request(), false));
            MsgHello v1{};
            v1.protocol_version = 1;
            v1.game_build = GAME_BUILD_SIGNATURE;
            PGMP_ASSERT(!validate_hello(v1));
            MsgHello wrong_build{};
            wrong_build.protocol_version = PROTOCOL_VERSION;
            wrong_build.game_build = 0x11223344u;
            PGMP_ASSERT(!validate_hello(wrong_build));
            MsgHello valid{};
            valid.protocol_version = PROTOCOL_VERSION;
            valid.game_build = GAME_BUILD_SIGNATURE;
            PGMP_ASSERT(validate_hello(valid));

            SaveIsolation iso;
            reset_save_call_log();
            int self = 0;
            int a2 = 0;
            int a3 = 0;
            int a4 = 0;
            g_save_call_log.async_return = true;
            PGMP_ASSERT(iso.on_async_save_internal(&self, &scenario_async_save, &a2, &a3, &a4));
            g_save_call_log.delete_return = true;
            PGMP_ASSERT(iso.on_delete_save_data(&self, &scenario_delete_save, &a2, &a3, &a4));
            iso.on_save_skill_to_save(&self, &scenario_save_skill, &a2, &a3, &a4);
            PGMP_ASSERT_EQ(g_save_call_log.async_calls, 1);
            PGMP_ASSERT_EQ(g_save_call_log.delete_calls, 1);
            PGMP_ASSERT_EQ(g_save_call_log.skill_calls, 1);
            PGMP_ASSERT_EQ(iso.blocked_save_count(), static_cast<uint64_t>(0));
        }
    }
    reset_global_context();
}

} // namespace

bool run_scenario_s1(int iterations) {
    try {
        scenario_s1_impl(iterations);
        return true;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[S1] %s\n", e.what());
        return false;
    } catch (...) {
        std::fprintf(stderr, "[S1] unknown exception\n");
        return false;
    }
}

bool run_scenario_s2(int iterations) {
    try {
        scenario_s2_impl(iterations);
        return true;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[S2] %s\n", e.what());
        return false;
    } catch (...) {
        std::fprintf(stderr, "[S2] unknown exception\n");
        return false;
    }
}

bool run_scenario_s3(int iterations) {
    try {
        scenario_s3_impl(iterations);
        return true;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[S3] %s\n", e.what());
        return false;
    } catch (...) {
        std::fprintf(stderr, "[S3] unknown exception\n");
        return false;
    }
}

bool run_scenario_s4(int iterations) {
    try {
        scenario_s4_impl(iterations);
        return true;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[S4] %s\n", e.what());
        return false;
    } catch (...) {
        std::fprintf(stderr, "[S4] unknown exception\n");
        return false;
    }
}

void run_scenarios_tests() {
    scenario_s1_impl(1);
    scenario_s2_impl(20);
    scenario_s3_impl(1);
    scenario_s4_impl(1);
    std::printf("[PASS] scenarios tests\n");
}
