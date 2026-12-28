#pragma once

#include "game_context.hpp"
#include "hook.hpp"
#include "protocol.hpp"
#include "remote_apply_guard.hpp"
#include "sync_state.hpp"
#include "sync_transport.hpp"

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <utility>
#include <vector>

namespace pgmp {

class SyncCards {
public:
    SyncCards() = default;
    explicit SyncCards(ISyncTransport* transport);
    ~SyncCards();

    SyncCards(const SyncCards&) = delete;
    SyncCards& operator=(const SyncCards&) = delete;

    static SyncCards& instance();

    void set_transport(ISyncTransport* transport);
    ISyncTransport* transport() const { return transport_.load(); }
    void set_wait_timeout_ms(int timeout_ms) { wait_timeout_ms_ = timeout_ms; }
    void set_pump_fn(std::function<bool()> pump_fn) { pump_fn_ = std::move(pump_fn); }
    void reset();

    bool register_hooks(HookRegistry& registry, uintptr_t module_base);

    MsgDeckSync capture_deck_state(void* main_game_sub) const;
    bool apply_deck_sync(void* main_game_sub, const MsgDeckSync& msg);

    MsgBoardSync capture_board_state(void* glass_handler, uint8_t reason) const;
    bool apply_board_sync(void* glass_handler, const MsgBoardSync& msg);

    MsgCardInventorySync capture_inventory_state(void* main_game_sub, void* progress_sub) const;
    bool apply_card_inventory_sync(void* main_game_sub, void* progress_sub,
                                   const MsgCardInventorySync& msg);

    MsgCardStateSync capture_card_state() const;
    bool apply_card_state_sync(void* main_game_sub, void* progress_sub,
                               const MsgCardStateSync& msg);
    bool apply_card_state_sync(const MsgCardStateSync& msg);

    bool handle_packet(const DecodedPacket& pkt, CanonicalMatchState& state);

    // pump_fn returns false to stop waiting; a final queue check still runs.
    void* consume_remote_glass_pick(void* glass_handler, void* bartender, int timeout_ms,
                                    std::function<bool()> pump_fn = nullptr);
    void enqueue_remote_glass_pick(const MsgGlassSelect& msg);

    bool apply_deck_mutation(void* main_game_sub, const MsgDeckMutation& msg);
    bool apply_trick_used(void* main_game_sub, const MsgTrickUsed& msg);
    bool apply_trick_canceled(void* main_game_sub, const MsgTrickCanceled& msg);

    bool on_local_deck_setup(void* main_game_sub);
    bool on_local_shuffle(void* glass_handler);
    bool on_local_glass_selected(void* glass, void* selector);
    bool on_local_drink_added_to_hand(void* main_game_sub, void* drink);
    bool on_local_drink_played(void* main_game_sub, int32_t drink_id);
    bool on_local_drink_ban_or_bless(void* main_game_sub, int32_t drink_id, bool is_bless);
    bool on_local_skill_inventory_changed(void* main_game_sub, void* progress_sub);
    bool on_local_trick_used(void* main_game_sub, void* skill_item,
                             int32_t target_glass_index = -1);
    bool on_local_trick_canceled(void* main_game_sub, int32_t skill_id, uint32_t reason = 0);
    bool on_local_card_flags_changed(void* main_game_sub, int32_t skill_id, bool is_sealed,
                                     bool is_face_down);

    bool is_drink_banned(int32_t drink_id) const;
    bool is_drink_blessed(int32_t drink_id) const;
    bool is_skill_sealed(int32_t skill_id) const;
    bool is_skill_face_down(int32_t skill_id) const;
    bool is_trick_active(int32_t skill_id) const;
    std::vector<int32_t> active_trick_ids() const;

private:
    using FnSelectGlass = void* (*)(void*, void*, void*, void*);
    using FnShuffle = void (*)(void*, bool);
    using FnGlassSelectImpl = void (*)(void*, void*);
    using FnSetupDeck = void (*)(void*);
    using FnDrinkAction = void (*)(void*, void*);
    using FnDrinkById = void (*)(void*, int32_t);
    using FnExecSkill = void (*)(void*, void*, void*);
    using FnNotifyTrickUsed = bool (*)(void*, void*);
    using FnCancelTrick = void (*)(void*, int32_t, uint32_t);
    using FnSetSkillFlag = void (*)(void*, void*, bool);

    static SyncCards* active_instance();
    static SyncCards* s_active_instance_;

    template <typename Fn>
    Fn original(HookId id) const {
        HookRegistry* registry = registry_.load();
        return registry ? registry->original<Fn>(id) : nullptr;
    }

    static bool valid_object(const void* ptr);
    static int32_t drink_id_of(void* drink_asset);
    static int32_t skill_id_of(void* skill_item);
    static int32_t glass_slot_index(void* glass_handler, void* glass);
    static bool remove_drink_from_hand(void* main_game_sub, int32_t drink_id);

    static void* detour_select_glass(void* algo, void* glass_handler, void* player,
                                     void* bartender);
    static void detour_shuffle(void* glass_handler, bool reset_loc);
    static void detour_glass_select(void* glass, void* selector);
    static void detour_setup_deck(void* subsystem);
    static void detour_add_drink_to_hand(void* subsystem, void* drink);
    static void detour_play_drink(void* subsystem, void* drink);
    static void detour_ban_drink(void* subsystem, int32_t drink_id);
    static void detour_bless_drink(void* subsystem, int32_t drink_id);
    static void detour_exec_add_skill(void* subsystem, void* stack, void* result);
    static void detour_exec_remove_skill(void* subsystem, void* stack, void* result);
    static bool detour_notify_trick_used(void* subsystem, void* skill_item);
    static void detour_cancel_trick(void* subsystem, int32_t skill_id, uint32_t reason);
    static void detour_set_skill_sealed(void* subsystem, void* skill_item, bool sealed);
    static void detour_set_skill_face_down(void* subsystem, void* skill_item, bool face_down);

    void set_card_flag_locked(int32_t skill_id, bool is_sealed, bool is_face_down);
    void set_drink_mutation_locked(int32_t drink_id, bool is_bless);

    std::atomic<ISyncTransport*> transport_{nullptr};
    std::atomic<HookRegistry*> registry_{nullptr};
    uintptr_t module_base_ = 0;
    int wait_timeout_ms_ = 5000;
    std::function<bool()> pump_fn_;
    std::atomic<int32_t> local_select_seq_{0};

    mutable std::mutex state_mtx_;
    std::deque<MsgGlassSelect> remote_glass_picks_;
    std::vector<int32_t> sealed_skill_ids_;
    std::vector<int32_t> face_down_skill_ids_;
    std::vector<int32_t> banned_drink_ids_;
    std::vector<int32_t> blessed_drink_ids_;
    std::vector<int32_t> active_trick_ids_;
    std::vector<int32_t> last_discard_ids_;
};

} // namespace pgmp
