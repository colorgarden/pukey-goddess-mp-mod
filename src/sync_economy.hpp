#pragma once

#include "game_context.hpp"
#include "protocol.hpp"
#include "remote_apply_guard.hpp"
#include "sync_state.hpp"
#include "sync_transport.hpp"
#include "ue_types.hpp"

#include <cstdint>
#include <mutex>

namespace pgmp {

// Coin/currency synchronization for the two economy hooks:
//   Progress_SetCoinInternal (0x04E12820)
//   MainGame_execPayRuleCost (0x04D26100)
class SyncEconomy {
public:
    explicit SyncEconomy(ISyncTransport* transport = nullptr);

    void set_transport(ISyncTransport* transport);
    ISyncTransport* transport() const;

    // SetCoinInternal entry point. Reads CurrentCoins (+0x238) and multipliers
    // (+0x398/+0x39C/+0x3A0); emits MsgCoinSync unless inside a transaction.
    bool on_local_coin_changed(void* progress_sub = nullptr,
                               void* main_game_sub = nullptr,
                               uint32_t reason = 0);

    // execPayRuleCost entry points: nested SetCoinInternal calls coalesce into
    // one logical MsgCoinSync emitted when the outermost scope ends.
    void begin_local_transaction(uint32_t reason = 0);
    void end_local_transaction();
    static int local_transaction_depth();

    void begin_new_match(uint32_t match_id);

    // FairPvP starting parity: applied once per match under RemoteApplyGuard.
    bool apply_fair_pvp_baseline(void* progress_sub,
                                 void* main_game_sub,
                                 int64_t starting_coins,
                                 float gain_mult,
                                 float used_mult,
                                 float fam_gain_mult);

    EconomyState capture_economy_state(void* progress_sub = nullptr,
                                       void* main_game_sub = nullptr) const;

    bool handle_packet(const DecodedPacket& pkt, CanonicalMatchState& state);
    bool reconcile_from_snapshot(const EconomyState& state);

    int64_t local_balance() const {
        std::lock_guard<std::mutex> lock(mtx_);
        return local_balance_;
    }
    int64_t peer_balance() const {
        std::lock_guard<std::mutex> lock(mtx_);
        return peer_balance_;
    }
    bool fair_pvp_baseline_applied() const {
        std::lock_guard<std::mutex> lock(mtx_);
        return baseline_applied_;
    }
    uint32_t current_match_id() const {
        std::lock_guard<std::mutex> lock(mtx_);
        return current_match_id_;
    }

private:
    struct PendingTransaction {
        bool active = false;
        int64_t delta = 0;
        int64_t balance = 0;
        uint32_t reason = 0;
        float gain_mult = 1.0f;
        float used_mult = 1.0f;
        float fam_gain_mult = 1.0f;
    };

    PlayerSlot local_slot() const;
    bool emit_coin_sync_locked(int64_t balance,
                               int64_t delta,
                               uint32_t reason,
                               float gain_mult,
                               float used_mult,
                               float fam_gain_mult);
    bool flush_pending_locked();

    ISyncTransport* transport_ = nullptr;
    mutable std::mutex mtx_;
    int64_t local_balance_ = 0;
    int64_t peer_balance_ = 0;
    int64_t last_delta_ = 0;
    uint8_t last_slot_ = 0;
    uint32_t last_reason_ = 0;
    float coin_gain_mult_ = 1.0f;
    float coin_used_mult_ = 1.0f;
    float fam_coin_gain_mult_ = 1.0f;
    bool fair_pvp_baseline_ = false;
    bool baseline_applied_ = false;
    bool match_initialized_ = false;
    uint32_t current_match_id_ = 0;
    PendingTransaction pending_{};
};

class CoinTransactionScope {
public:
    explicit CoinTransactionScope(SyncEconomy& economy, uint32_t reason = 0) noexcept
        : economy_(economy) {
        economy_.begin_local_transaction(reason);
    }
    ~CoinTransactionScope() noexcept { economy_.end_local_transaction(); }

    CoinTransactionScope(const CoinTransactionScope&) = delete;
    CoinTransactionScope& operator=(const CoinTransactionScope&) = delete;

private:
    SyncEconomy& economy_;
};

} // namespace pgmp
