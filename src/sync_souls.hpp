#pragma once

#include "game_context.hpp"
#include "hook.hpp"
#include "protocol.hpp"
#include "remote_apply_guard.hpp"
#include "sync_state.hpp"
#include "sync_transport.hpp"
#include "ue_types.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

namespace pgmp {

// Soul modifier synchronization for the two soul subsystem hooks:
//   Soul_AcquireSoul   (0x04E293E0)
//   Soul_ResetRunState (0x04E344B0)
//
// Mirrors FBCS_SoulModifierTotals (0x68 bytes) at:
//   UBCS_SoulSubsystem::CachedPassiveTotals (+0x248)
//   UBCS_SoulSubsystem::ActiveRoundTotals   (+0x2B0)
// Acquired soul counts live in a TArray<int32_t> of interleaved (id, count)
// pairs at UBCS_SoulSubsystem::AcquiredSoulCounts (+0x78).
class SyncSouls {
public:
    using FnAcquireSoul = void (*)(void* soul_sub, void* soul);
    using FnResetRunState = void (*)(void* soul_sub);

    SyncSouls() = default;
    explicit SyncSouls(ISyncTransport* transport);
    ~SyncSouls();

    SyncSouls(const SyncSouls&) = delete;
    SyncSouls& operator=(const SyncSouls&) = delete;

    static SyncSouls& instance();

    void set_transport(ISyncTransport* transport);
    ISyncTransport* transport() const;
    void reset();

    bool register_hooks(HookRegistry& registry, uintptr_t module_base);

    // True only for a genuinely new match id; reconnect/repeat returns false
    // and preserves the converged match state.
    bool begin_new_match(uint32_t match_id);

    // FairPvP soul baseline on a genuine new match: Host broadcasts a common
    // neutral baseline SoulSync (fair_pvp_baseline = 1) and both roles apply
    // identical totals under RemoteApplyGuard. Local originals are saved for
    // restore_local_originals() on Disconnect/Offline.
    bool apply_fair_pvp_baseline(void* soul_sub = nullptr, uint32_t match_id = 0);
    bool restore_local_originals(void* soul_sub = nullptr);
    bool has_saved_originals() const;

    SoulModifierTotalsState capture_soul_state(void* soul_sub = nullptr) const;
    MsgSoulSync capture_soul_sync(void* soul_sub = nullptr) const;

    // Byte-exact 0x68-byte application to both totals under RemoteApplyGuard.
    bool apply_soul_state(void* soul_sub, const SoulModifierTotalsState& state);

    // AcquireSoul: dedupes repeated events and emits MsgSoulSync unless inside
    // a remote apply scope.
    bool on_local_acquire_soul(void* soul_sub = nullptr, int32_t soul_id = 0,
                               int32_t count = 0);

    // ResetRunState: clears ActiveRoundTotals while preserving
    // CachedPassiveTotals, then emits MsgSoulSync with is_reset = 1.
    bool on_local_reset_run_state(void* soul_sub = nullptr);

    bool handle_packet(const DecodedPacket& pkt, CanonicalMatchState& state);
    bool reconcile_from_snapshot(void* soul_sub, const SoulFullState& local_snapshot);
    bool reconcile_from_snapshot(void* soul_sub, const CanonicalMatchState& canonical);

    bool fair_pvp_baseline_applied() const;
    bool fair_pvp_baseline_active() const;
    uint32_t current_match_id() const;

private:
    static SyncSouls* active_instance();

    template <typename Fn>
    Fn original(HookId id) const {
        HookRegistry* registry = registry_.load();
        return registry ? registry->original<Fn>(id) : nullptr;
    }

    static void detour_acquire_soul(void* soul_sub, void* soul);
    static void detour_reset_run_state(void* soul_sub);

    PlayerSlot local_slot() const;
    void* resolve_soul_locked(void* soul_sub) const;
    SoulModifierTotalsState capture_locked(void* soul_sub) const;
    void apply_state_locked(void* soul_sub, const SoulModifierTotalsState& state) const;
    void save_originals_locked(void* soul_sub);
    bool emit_locked(const SoulModifierTotalsState& state, bool force);
    void merge_fallback_soul_locked(int32_t soul_id, int32_t count);

    static SyncSouls* s_active_instance_;

    std::atomic<ISyncTransport*> transport_{nullptr};
    std::atomic<HookRegistry*> registry_{nullptr};
    mutable std::atomic<void*> last_soul_sub_{nullptr};
    uintptr_t module_base_ = 0;

    mutable std::mutex mtx_;
    bool match_initialized_ = false;
    uint32_t current_match_id_ = 0;
    bool genuine_new_match_ = false;
    bool baseline_applied_ = false;
    bool fair_pvp_baseline_ = false;

    bool has_saved_originals_ = false;
    std::array<uint8_t, SOUL_RAW_STATE_BYTES> saved_passive_{};
    std::array<uint8_t, SOUL_RAW_STATE_BYTES> saved_round_{};
    std::vector<int32_t> saved_ids_;
    std::vector<int32_t> saved_counts_;

    std::vector<int32_t> fallback_ids_;
    std::vector<int32_t> fallback_counts_;

    bool has_last_state_ = false;
    SoulModifierTotalsState last_state_{};
};

} // namespace pgmp
