#pragma once

#include "config.hpp"
#include "game_context.hpp"
#include "hook.hpp"
#include "net_tcp.hpp"
#include "protocol.hpp"
#include "save_isolation.hpp"
#include "sync_cards.hpp"
#include "sync_economy.hpp"
#include "sync_rules.hpp"
#include "sync_souls.hpp"
#include "sync_state.hpp"
#include "sync_status.hpp"

#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace pgmp {

class MultiplayerEngine {
public:
    static MultiplayerEngine& instance();

    bool initialize(uintptr_t module_base, const std::string& mod_dir);
    void shutdown();

    bool apply_and_start_network(const ModConfig& new_cfg);
    bool apply_and_start_pvp_v3(const ModConfig& new_cfg);
    void disconnect_network();
    void force_resync();
    void send_chat(const std::string& text);
    bool is_in_game() const;

    ModConfig config() const;
    LiveGameSnapshotV2 snapshot() const;
    uint64_t blocked_save_count() const;
    uint64_t blocked_file_write_count() const;
    uint64_t redirected_save_op_count() const;
    std::vector<std::string> drain_recent_logs();
    void push_log(const std::string& line);

private:
    MultiplayerEngine();
    ~MultiplayerEngine() = default;
    MultiplayerEngine(const MultiplayerEngine&) = delete;
    MultiplayerEngine& operator=(const MultiplayerEngine&) = delete;

    static bool detour_process_event(void* self, void* function, void* params);
    static void detour_exec_start(void* subsystem, void* stack, void* result);
    static void detour_main_game_end(void* subsystem);
    static void detour_interact_object(void* interact_obj);
    static void detour_state_transition(void* state_ability);

    static void* detour_select_fam_skill(void* subsystem);
    static void detour_add_rule_gauge(void* subsystem, void* stack, void* result);
    static void detour_reset_rule_gauge(void* subsystem);
    static void detour_apply_fam_skill_combo(void* subsystem, void* primary, void* partner);

    static void detour_set_coin_internal(void* self, void* a2, void* a3, void* a4);
    static void detour_pay_rule_cost(void* self, void* stack, void* result);

    static bool detour_drink(void* status_comp, void* drink_arr, void* effect_arr);
    static void detour_add_alcohol(void* status_comp, int32_t amount);
    static void detour_set_alcohol(void* status_comp, int32_t value, bool show_change);
    static void detour_set_alc_max(void* status_comp, int32_t value);
    static void detour_set_total_tp(void* status_comp, int32_t value);
    static void detour_bust(void* status_comp);
    static void detour_add_alcohol_max(void* progress_sub, int32_t amount);

    static void detour_acquire_soul(void* soul_sub, void* soul);
    static void detour_reset_run_state(void* soul_sub);

    bool verify_pe_and_prologues(std::string& reason) const;
    bool register_all_hooks();
    void configure_modules(const ModConfig& cfg);
    bool enter_mp_session(const ModConfig& cfg);
    void enqueue_restore_and_clear();

    void pump_game_thread();
    bool pump_wait_step();
    void on_connected_callback();
    void on_network_packet(const DecodedPacket& pkt);
    void handle_domain_packet_on_game_thread(const DecodedPacket& pkt);
    void handle_full_snapshot_on_game_thread(const DecodedPacket& pkt);
    void handle_resync_request_on_game_thread(const DecodedPacket& pkt);
    void handle_match_start_on_game_thread(const MsgMatchStart& msg);
    void handle_exec_start(void* subsystem);
    void before_state_transition(void* state_ability);

    void build_canonical_on_game_thread();
    void send_full_snapshot_on_game_thread();
    void apply_canonical_on_game_thread(const CanonicalMatchState& snap);
    void activate_new_match_on_game_thread(uint32_t match_id);
    void handle_main_game_end(void* subsystem);

    bool accept_event_packet(const DecodedPacket& pkt, uint32_t match_id);
    bool packet_enabled(const DecodedPacket& pkt) const;
    PlayerSlot local_slot() const;
    PlayerSlot peer_slot() const;

    void update_meta_in_context(bool refresh_live);
    void publish_meta_snapshot();
    std::string net_status_text() const;

    uintptr_t   module_base_ = 0;
    std::string mod_dir_;
    std::string ini_path_;
    std::string log_path_;

    mutable std::mutex lifecycle_mtx_;
    mutable std::mutex cfg_mtx_;
    ModConfig cfg_{};

    TcpPeer      net_;
    SyncEconomy  economy_;
    SyncRules    rules_;
    SyncStatus   status_;

    std::unique_ptr<HookRegistry> registry_;
    InlineHook hk_main_game_end_;
    InlineHook hk_interact_object_;
    std::atomic<bool> initialized_{false};
    std::atomic<bool> hooks_ok_{false};
    std::atomic<bool> mp_session_active_{false};
    std::atomic<bool> save_guard_active_{false};
    std::atomic<bool> fair_pvp_active_{false};
    std::atomic<uint32_t> match_id_{0};
    std::atomic<uint32_t> match_seq_{0};
    std::atomic<uint64_t> session_generation_{0};

    mutable std::mutex state_mtx_;
    CanonicalMatchState canonical_{};

    mutable std::mutex dedup_mtx_;
    EventDeduplicator dedup_;

    std::atomic<uint64_t> last_refresh_ms_{0};

    mutable std::mutex ui_log_mtx_;
    std::deque<std::string> log_ring_;
    mutable std::mutex log_file_mtx_;
};

} // namespace pgmp
