#pragma once

#include "game_context.hpp"
#include "protocol.hpp"
#include "sync_transport.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>

namespace pgmp {

class SyncStatus {
public:
    SyncStatus(GameContext& ctx, ISyncTransport& transport);

    SyncStatus(const SyncStatus&) = delete;
    SyncStatus& operator=(const SyncStatus&) = delete;

    DrinkerState capture_drinker(void* status_comp, void* progress_sub) const;
    MsgAlcoholFullSync capture_alcohol_full_sync(void* main_game_sub, void* progress_sub) const;
    bool send_full_sync(void* main_game_sub, void* progress_sub);

    void on_drink(void* status_comp, void* drink_arr, void* effect_arr);
    void on_add_alcohol(void* status_comp, int32_t amount);
    void on_set_alcohol(void* status_comp, int32_t value, bool show_change);
    void on_set_alc_max(void* status_comp, int32_t value);
    void on_set_total_tp(void* status_comp, int32_t value);
    void on_bust(void* status_comp);
    void on_add_alcohol_max(void* progress_sub, int32_t amount);

    void on_alcohol_full_sync(const MsgAlcoholFullSync& msg);
    void on_status_sync(const MsgStatusSync& msg);

    size_t apply_pending_reconciliation(void* main_game_sub, void* progress_sub);

    size_t pending_alcohol_syncs() const;
    size_t pending_status_syncs() const;
    void clear_pending();

    void set_bust_handler(std::function<void(void*)> handler);

private:
    PlayerSlot local_slot() const;
    PlayerSlot peer_slot() const;
    uint8_t slot_for_status(void* status_comp, void* main_game_sub) const;
    void broadcast_for_status(void* status_comp);
    bool apply_alcohol_full_sync(const MsgAlcoholFullSync& msg,
                                 void* main_game_sub,
                                 const std::function<void(void*)>& bust_handler);
    bool apply_status_sync(const MsgStatusSync& msg,
                           void* main_game_sub,
                           const std::function<void(void*)>& bust_handler);

    GameContext& ctx_;
    ISyncTransport& transport_;

    mutable std::mutex mtx_;
    std::deque<MsgAlcoholFullSync> pending_alcohol_;
    std::deque<MsgStatusSync> pending_status_;
    std::function<void(void*)> bust_handler_;
};

} // namespace pgmp
