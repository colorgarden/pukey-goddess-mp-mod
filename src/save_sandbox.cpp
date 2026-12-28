#include "save_sandbox.hpp"

namespace pgmp {
namespace {

void capture_progress(void* progress_sub, SaveSandboxSnapshot& snap) {
    auto rd = [progress_sub](uintptr_t offset) -> int32_t {
        return ue::read_mem<int32_t>(progress_sub, offset);
    };
    snap.current_game_level = rd(ue::off::Progress_CurrentGameLevel);
    snap.base_hand_limit = rd(ue::off::Progress_BaseHandLimit);
    snap.current_coins = rd(ue::off::Progress_CurrentCoins);
    snap.current_alcohol_max = rd(ue::off::Progress_CurrentAlcoholMax);
    snap.persistent_alcohol_max_bonus = rd(ue::off::Progress_PersistentAlcoholMaxBonus);
    snap.current_lp = rd(ue::off::Progress_CurrentLP);
    snap.current_max_lp = rd(ue::off::Progress_CurrentMaxLP);
    snap.current_player_level = rd(ue::off::Progress_CurrentPlayerLevel);
    snap.current_total_xp = rd(ue::off::Progress_CurrentTotalXP);
    snap.current_run_alcohol_consumed = rd(ue::off::Progress_CurrentRunAlcoholConsumed);
    snap.current_soul_capacity = rd(ue::off::Progress_CurrentSoulCapacity);
    snap.current_soul_variety = rd(ue::off::Progress_CurrentSoulVariety);
    snap.current_round = rd(ue::off::Progress_CurrentRound);
    snap.cleared_round = rd(ue::off::Progress_ClearedRound);
    snap.current_level_win_count = rd(ue::off::Progress_CurrentLevelWinCount);
}

void restore_progress(void* progress_sub, const SaveSandboxSnapshot& snap) {
    auto wr = [progress_sub](uintptr_t offset, int32_t value) {
        ue::write_mem<int32_t>(progress_sub, offset, value);
    };
    wr(ue::off::Progress_CurrentGameLevel, snap.current_game_level);
    wr(ue::off::Progress_BaseHandLimit, snap.base_hand_limit);
    wr(ue::off::Progress_CurrentCoins, snap.current_coins);
    wr(ue::off::Progress_CurrentAlcoholMax, snap.current_alcohol_max);
    wr(ue::off::Progress_PersistentAlcoholMaxBonus, snap.persistent_alcohol_max_bonus);
    wr(ue::off::Progress_CurrentLP, snap.current_lp);
    wr(ue::off::Progress_CurrentMaxLP, snap.current_max_lp);
    wr(ue::off::Progress_CurrentPlayerLevel, snap.current_player_level);
    wr(ue::off::Progress_CurrentTotalXP, snap.current_total_xp);
    wr(ue::off::Progress_CurrentRunAlcoholConsumed, snap.current_run_alcohol_consumed);
    wr(ue::off::Progress_CurrentSoulCapacity, snap.current_soul_capacity);
    wr(ue::off::Progress_CurrentSoulVariety, snap.current_soul_variety);
    wr(ue::off::Progress_CurrentRound, snap.current_round);
    wr(ue::off::Progress_ClearedRound, snap.cleared_round);
    wr(ue::off::Progress_CurrentLevelWinCount, snap.current_level_win_count);
}

} // namespace

void SaveSandbox::capture_once(void* progress_sub, void* soul_sub) {
    if (!progress_sub && !soul_sub) return;
    std::lock_guard<std::mutex> lock(mtx_);
    if (has_snapshot_) return;

    if (progress_sub) {
        capture_progress(progress_sub, snap_);
        captured_progress_ = true;
    }
    if (soul_sub) {
        snap_.cached_passive_totals =
            ue::read_mem<ue::FBCS_SoulModifierTotals>(soul_sub, ue::off::Soul_CachedPassiveTotals);
        snap_.active_round_totals =
            ue::read_mem<ue::FBCS_SoulModifierTotals>(soul_sub, ue::off::Soul_ActiveRoundTotals);
        captured_soul_ = true;
    }
    has_snapshot_ = captured_progress_ || captured_soul_;
}

void SaveSandbox::restore_and_clear(void* progress_sub, void* soul_sub) {
    std::lock_guard<std::mutex> lock(mtx_);
    if (!has_snapshot_) return;

    if (progress_sub && captured_progress_) {
        restore_progress(progress_sub, snap_);
    }
    if (soul_sub && captured_soul_) {
        ue::write_mem<ue::FBCS_SoulModifierTotals>(
            soul_sub, ue::off::Soul_CachedPassiveTotals, snap_.cached_passive_totals);
        ue::write_mem<ue::FBCS_SoulModifierTotals>(
            soul_sub, ue::off::Soul_ActiveRoundTotals, snap_.active_round_totals);
    }
    snap_ = SaveSandboxSnapshot{};
    has_snapshot_ = false;
    captured_progress_ = false;
    captured_soul_ = false;
}

bool SaveSandbox::has_snapshot() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return has_snapshot_;
}

SaveSandboxSnapshot SaveSandbox::snapshot() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return snap_;
}

} // namespace pgmp
