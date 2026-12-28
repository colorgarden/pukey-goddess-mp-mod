#pragma once

#include "ue_types.hpp"

#include <cstdint>
#include <mutex>

namespace pgmp {

struct SaveSandboxSnapshot {
    int32_t current_game_level = 0;
    int32_t base_hand_limit = 0;
    int32_t current_coins = 0;
    int32_t current_alcohol_max = 0;
    int32_t persistent_alcohol_max_bonus = 0;
    int32_t current_lp = 0;
    int32_t current_max_lp = 0;
    int32_t current_player_level = 0;
    int32_t current_total_xp = 0;
    int32_t current_run_alcohol_consumed = 0;
    int32_t current_soul_capacity = 0;
    int32_t current_soul_variety = 0;
    int32_t current_round = 0;
    int32_t cleared_round = 0;
    int32_t current_level_win_count = 0;
    ue::FBCS_SoulModifierTotals cached_passive_totals{};
    ue::FBCS_SoulModifierTotals active_round_totals{};
};

class SaveSandbox {
public:
    SaveSandbox() = default;
    ~SaveSandbox() = default;

    SaveSandbox(const SaveSandbox&) = delete;
    SaveSandbox& operator=(const SaveSandbox&) = delete;

    void capture_once(void* progress_sub, void* soul_sub);
    void restore_and_clear(void* progress_sub, void* soul_sub);

    bool has_snapshot() const;
    SaveSandboxSnapshot snapshot() const;

private:
    mutable std::mutex mtx_;
    SaveSandboxSnapshot snap_{};
    bool has_snapshot_ = false;
    bool captured_progress_ = false;
    bool captured_soul_ = false;
};

} // namespace pgmp
