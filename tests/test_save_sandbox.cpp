#include "../src/save_sandbox.hpp"
#include "test_support.hpp"

#include <cstdio>
#include <cstring>
#include <vector>

using namespace pgmp;

namespace {

constexpr size_t kProgressSize = 0x300;
constexpr size_t kSoulSize = 0x340;

uintptr_t scalar_offset(size_t index) {
    static const uintptr_t kOffsets[] = {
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
    return kOffsets[index];
}

void write_all_scalars(std::vector<uint8_t>& progress, int32_t base) {
    for (size_t i = 0; i < 15; ++i) {
        ue::write_mem<int32_t>(progress.data(), scalar_offset(i),
                               base + static_cast<int32_t>(i * 7));
    }
}

void verify_snapshot_scalars(const SaveSandboxSnapshot& snap, int32_t base) {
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

ue::FBCS_SoulModifierTotals make_soul_totals(uint8_t seed) {
    ue::FBCS_SoulModifierTotals totals{};
    auto* raw = reinterpret_cast<uint8_t*>(&totals);
    for (size_t i = 0; i < sizeof(totals); ++i) {
        raw[i] = static_cast<uint8_t>(seed + i);
    }
    return totals;
}

void test_capture_once_and_restore() {
    std::vector<uint8_t> progress(kProgressSize, 0x3Cu);
    std::vector<uint8_t> soul(kSoulSize, 0x5Au);

    write_all_scalars(progress, 100);
    const ue::FBCS_SoulModifierTotals cached_orig = make_soul_totals(0x11);
    const ue::FBCS_SoulModifierTotals active_orig = make_soul_totals(0x71);
    ue::write_mem<ue::FBCS_SoulModifierTotals>(
        soul.data(), ue::off::Soul_CachedPassiveTotals, cached_orig);
    ue::write_mem<ue::FBCS_SoulModifierTotals>(
        soul.data(), ue::off::Soul_ActiveRoundTotals, active_orig);

    const std::vector<uint8_t> progress_original = progress;
    const std::vector<uint8_t> soul_original = soul;

    SaveSandbox sandbox;
    PGMP_ASSERT(!sandbox.has_snapshot());
    sandbox.restore_and_clear(progress.data(), soul.data());
    PGMP_ASSERT(!sandbox.has_snapshot());

    sandbox.capture_once(progress.data(), soul.data());
    PGMP_ASSERT(sandbox.has_snapshot());

    const SaveSandboxSnapshot snap = sandbox.snapshot();
    verify_snapshot_scalars(snap, 100);
    PGMP_ASSERT(std::memcmp(&snap.cached_passive_totals, &cached_orig, sizeof(cached_orig)) == 0);
    PGMP_ASSERT(std::memcmp(&snap.active_round_totals, &active_orig, sizeof(active_orig)) == 0);

    write_all_scalars(progress, 9000);
    const ue::FBCS_SoulModifierTotals cached_mut = make_soul_totals(0xC3);
    const ue::FBCS_SoulModifierTotals active_mut = make_soul_totals(0x3C);
    ue::write_mem<ue::FBCS_SoulModifierTotals>(
        soul.data(), ue::off::Soul_CachedPassiveTotals, cached_mut);
    ue::write_mem<ue::FBCS_SoulModifierTotals>(
        soul.data(), ue::off::Soul_ActiveRoundTotals, active_mut);
    PGMP_ASSERT(progress != progress_original);
    PGMP_ASSERT(soul != soul_original);

    for (int switch_count = 0; switch_count < 3; ++switch_count) {
        sandbox.capture_once(progress.data(), soul.data());
        PGMP_ASSERT(sandbox.has_snapshot());
    }
    std::vector<uint8_t> other_progress(kProgressSize, 0x77u);
    std::vector<uint8_t> other_soul(kSoulSize, 0x88u);
    sandbox.capture_once(other_progress.data(), other_soul.data());

    const SaveSandboxSnapshot after_switches = sandbox.snapshot();
    verify_snapshot_scalars(after_switches, 100);
    PGMP_ASSERT(std::memcmp(&after_switches.cached_passive_totals, &cached_orig,
                            sizeof(cached_orig)) == 0);
    PGMP_ASSERT(std::memcmp(&after_switches.active_round_totals, &active_orig,
                            sizeof(active_orig)) == 0);

    sandbox.restore_and_clear(progress.data(), soul.data());
    PGMP_ASSERT(!sandbox.has_snapshot());
    PGMP_ASSERT(progress == progress_original);
    PGMP_ASSERT(soul == soul_original);

    progress[0] ^= 0xFFu;
    const std::vector<uint8_t> after_clear_progress = progress;
    sandbox.restore_and_clear(progress.data(), soul.data());
    PGMP_ASSERT(progress == after_clear_progress);
}

void test_recapture_after_clear_and_null_safety() {
    std::vector<uint8_t> progress(kProgressSize, 0);
    std::vector<uint8_t> soul(kSoulSize, 0);
    write_all_scalars(progress, 5);

    SaveSandbox sandbox;
    sandbox.capture_once(nullptr, nullptr);
    PGMP_ASSERT(!sandbox.has_snapshot());
    sandbox.restore_and_clear(nullptr, nullptr);
    PGMP_ASSERT(!sandbox.has_snapshot());

    sandbox.capture_once(progress.data(), soul.data());
    PGMP_ASSERT(sandbox.has_snapshot());
    sandbox.restore_and_clear(progress.data(), soul.data());
    PGMP_ASSERT(!sandbox.has_snapshot());

    write_all_scalars(progress, 40);
    sandbox.capture_once(progress.data(), soul.data());
    PGMP_ASSERT(sandbox.has_snapshot());
    PGMP_ASSERT_EQ(sandbox.snapshot().current_coins, 40 + 2 * 7);
    write_all_scalars(progress, 80);
    sandbox.restore_and_clear(progress.data(), soul.data());
    PGMP_ASSERT_EQ(ue::read_mem<int32_t>(progress.data(), ue::off::Progress_CurrentCoins),
                   40 + 2 * 7);
}

} // namespace

void run_save_sandbox_tests() {
    test_capture_once_and_restore();
    test_recapture_after_clear_and_null_safety();
    std::printf("[PASS] save sandbox tests\n");
}
