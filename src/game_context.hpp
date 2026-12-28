#pragma once

#include "ue_types.hpp"

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>

namespace pgmp {

struct LiveGameSnapshotV2 {
    // Session / guard
    std::string net_status;
    bool        peer_connected = false;
    bool        in_game        = false;
    uint32_t    rtt_ms = 0;
    std::string local_player_name;
    std::string peer_name;
    bool        save_guard_active = false;
    bool        fair_pvp          = false;
    bool        hooks_ok          = false;

    // Turn / state
    int32_t     turn = 0;
    std::string state_name;

    // Currency
    int32_t     local_coins = 0;
    int32_t     peer_coins  = 0;

    // Local drinker
    int32_t     local_alcohol       = 0;
    int32_t     local_alcohol_max   = 0;
    int32_t     local_tp            = 0;
    uint8_t     local_alcohol_state = 0;
    int32_t     local_lp            = 0;
    bool        local_busted        = false;

    // Peer drinker
    int32_t     peer_alcohol       = 0;
    int32_t     peer_alcohol_max   = 0;
    int32_t     peer_tp            = 0;
    uint8_t     peer_alcohol_state = 0;
    int32_t     peer_lp            = 0;
    bool        peer_busted        = false;

    // Fam rule
    int32_t     active_fam_rule         = 0;
    int32_t     active_fam_rule_partner = 0;
    int32_t     fam_rule_gauge          = 0;
    int32_t     fam_rule_gauge_max      = 0;

    // Inventory
    int32_t     deck_count  = 0;
    int32_t     hand_count  = 0;
    int32_t     skill_count = 0;

    // Souls
    int32_t                  soul_count = 0;
    ue::FBCS_SoulModifierTotals soul_modifiers{};

    // Waiting
    bool        waiting_peer = false;
    std::string waiting_reason;
};

class UiSnapshotCache {
public:
    void update(const LiveGameSnapshotV2& snap);
    LiveGameSnapshotV2 get() const;

private:
    mutable std::mutex mtx_;
    LiveGameSnapshotV2 snap_{};
};

class GameContext {
public:
    GameContext() = default;
    ~GameContext() = default;

    GameContext(const GameContext&) = delete;
    GameContext& operator=(const GameContext&) = delete;

    static GameContext& instance();

    void set_test_mode(bool enabled);
    bool test_mode() const;

    void set_module_base(uintptr_t base);
    uintptr_t module_base() const;

    void set_live_pointers(void* main_game_sub, void* progress_sub, void* soul_sub, void* glass_handler);
    void set_main_game_sub(void* ptr);
    void set_progress_sub(void* ptr);
    void set_soul_sub(void* ptr);
    void set_glass_handler(void* ptr);
    void* main_game_sub() const;
    void* progress_sub() const;
    void* soul_sub() const;
    void* glass_handler() const;

    void cache_drink(int32_t id, void* obj);
    void cache_skill(int32_t id, void* obj);
    void cache_fam_skill(int32_t id, void* obj);
    void* find_drink(int32_t id) const;
    void* find_skill(int32_t id) const;
    void* find_fam_skill(int32_t id) const;
    void clear_asset_caches();

    void enqueue_game_thread(std::function<void()> command);
    size_t drain_game_thread_commands();
    size_t pending_game_thread_commands() const;

    void set_net_status(const std::string& status);
    void set_net_identity(const std::string& local_name, const std::string& peer_name,
                          bool peer_connected, uint32_t rtt_ms);
    void set_save_guard_active(bool active);
    void set_fair_pvp(bool enabled);
    void set_hooks_ok(bool ok);
    void set_waiting_peer(bool waiting, const std::string& reason);
    void set_state_name(const std::string& state_name);
    void set_peer_coins(int32_t coins);
    void set_peer_lp(int32_t lp);
    void set_fam_rule_gauge_max(int32_t gauge_max);

    void refresh_snapshot();
    void publish_snapshot(const LiveGameSnapshotV2& snap);
    LiveGameSnapshotV2 snapshot() const;
    UiSnapshotCache& snapshot_cache();
    const UiSnapshotCache& snapshot_cache() const;

private:
    struct MetaState {
        std::string net_status = "offline";
        std::string local_player_name;
        std::string peer_name;
        bool        peer_connected = false;
        uint32_t    rtt_ms = 0;
        bool        save_guard_active = false;
        bool        fair_pvp          = false;
        bool        hooks_ok          = false;
        bool        waiting_peer      = false;
        std::string waiting_reason;
        std::string state_name;
        int32_t     peer_coins        = 0;
        int32_t     peer_lp           = 0;
        int32_t     fam_rule_gauge_max = 0;
    };

    std::atomic<bool>        test_mode_{false};
    std::atomic<uintptr_t>   module_base_{0};

    std::atomic<void*>       main_game_sub_{nullptr};
    std::atomic<void*>       progress_sub_{nullptr};
    std::atomic<void*>       soul_sub_{nullptr};
    std::atomic<void*>       glass_handler_{nullptr};

    mutable std::mutex       asset_mtx_;
    std::unordered_map<int32_t, void*> drink_by_id_;
    std::unordered_map<int32_t, void*> skill_by_id_;
    std::unordered_map<int32_t, void*> fam_skill_by_id_;

    mutable std::mutex       queue_mtx_;
    std::deque<std::function<void()>> game_thread_queue_;

    mutable std::mutex       meta_mtx_;
    MetaState                meta_{};

    UiSnapshotCache          snapshot_cache_;
};

} // namespace pgmp
