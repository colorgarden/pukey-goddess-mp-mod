#include "sync_souls.hpp"

#include <algorithm>
#include <cstring>

namespace pgmp {

namespace {

ue::FBCS_SoulModifierTotals neutral_totals() {
    ue::FBCS_SoulModifierTotals totals{};
    totals.CoinGainedMultiplier = 1.0f;
    return totals;
}

ue::FBCS_SoulModifierTotals read_totals(const void* soul_sub, uintptr_t offset) {
    return ue::read_mem<ue::FBCS_SoulModifierTotals>(soul_sub, offset);
}

void write_totals(void* soul_sub, uintptr_t offset, const ue::FBCS_SoulModifierTotals& totals) {
    ue::write_mem<ue::FBCS_SoulModifierTotals>(soul_sub, offset, totals);
}

void write_raw_totals(void* soul_sub, uintptr_t offset, const uint8_t* raw) {
    if (!soul_sub || !raw) return;
    std::memcpy(static_cast<uint8_t*>(soul_sub) + offset, raw, SOUL_RAW_STATE_BYTES);
}

struct AcquiredSouls {
    std::vector<int32_t> ids;
    std::vector<int32_t> counts;
};

bool read_acquired_souls(void* soul_sub, AcquiredSouls& out) {
    out.ids.clear();
    out.counts.clear();
    if (!soul_sub) return false;
    const auto arr = ue::read_mem<ue::TArray<int32_t>>(soul_sub, ue::off::Soul_AcquiredSoulCounts);
    if (!arr.Data || arr.Num < 2 || arr.Num > 4096) return false;
    const int32_t pair_count = arr.Num / 2;
    for (int32_t i = 0; i < pair_count; ++i) {
        const int32_t id = arr.Data[i * 2];
        const int32_t count = arr.Data[i * 2 + 1];
        if (id == 0) continue;
        auto it = std::find(out.ids.begin(), out.ids.end(), id);
        if (it == out.ids.end()) {
            out.ids.push_back(id);
            out.counts.push_back(count > 0 ? count : 1);
        } else {
            const size_t idx = static_cast<size_t>(it - out.ids.begin());
            out.counts[idx] += (count > 0 ? count : 1);
        }
    }
    return !out.ids.empty();
}

bool soul_state_equal(const SoulModifierTotalsState& a, const SoulModifierTotalsState& b) {
    return a.alcohol_max_bonus == b.alcohol_max_bonus &&
           a.free_change_count_bonus == b.free_change_count_bonus &&
           a.hand_limit_bonus == b.hand_limit_bonus &&
           a.required_alcohol_offset == b.required_alcohol_offset &&
           a.coin_gained_multiplier == b.coin_gained_multiplier &&
           std::memcmp(a.raw_passive_bytes, b.raw_passive_bytes, SOUL_RAW_STATE_BYTES) == 0 &&
           std::memcmp(a.raw_round_bytes, b.raw_round_bytes, SOUL_RAW_STATE_BYTES) == 0 &&
           a.acquired_soul_ids == b.acquired_soul_ids &&
           a.acquired_soul_counts == b.acquired_soul_counts &&
           a.is_reset == b.is_reset &&
           a.fair_pvp_baseline == b.fair_pvp_baseline;
}

SoulFullState full_from_state(const SoulModifierTotalsState& s) {
    SoulFullState f{};
    f.alcohol_max_bonus = s.alcohol_max_bonus;
    f.free_change_count_bonus = s.free_change_count_bonus;
    f.hand_limit_bonus = s.hand_limit_bonus;
    f.required_alcohol_offset = s.required_alcohol_offset;
    f.coin_gained_multiplier = s.coin_gained_multiplier;
    std::memcpy(f.raw_passive_bytes.data(), s.raw_passive_bytes, SOUL_RAW_STATE_BYTES);
    std::memcpy(f.raw_round_bytes.data(), s.raw_round_bytes, SOUL_RAW_STATE_BYTES);
    f.acquired_soul_ids = s.acquired_soul_ids;
    f.acquired_soul_counts = s.acquired_soul_counts;
    f.is_reset = s.is_reset != 0;
    f.fair_pvp_baseline = s.fair_pvp_baseline != 0;
    return f;
}

SoulModifierTotalsState state_from_full(const SoulFullState& f) {
    SoulModifierTotalsState s{};
    s.alcohol_max_bonus = f.alcohol_max_bonus;
    s.free_change_count_bonus = f.free_change_count_bonus;
    s.hand_limit_bonus = f.hand_limit_bonus;
    s.required_alcohol_offset = f.required_alcohol_offset;
    s.coin_gained_multiplier = f.coin_gained_multiplier;
    std::memcpy(s.raw_passive_bytes, f.raw_passive_bytes.data(), SOUL_RAW_STATE_BYTES);
    std::memcpy(s.raw_round_bytes, f.raw_round_bytes.data(), SOUL_RAW_STATE_BYTES);
    s.acquired_soul_ids = f.acquired_soul_ids;
    s.acquired_soul_counts = f.acquired_soul_counts;
    s.is_reset = f.is_reset ? 1u : 0u;
    s.fair_pvp_baseline = f.fair_pvp_baseline ? 1u : 0u;
    return s;
}

} // namespace

SyncSouls* SyncSouls::s_active_instance_ = nullptr;

SyncSouls::SyncSouls(ISyncTransport* transport) {
    transport_.store(transport);
}

SyncSouls::~SyncSouls() {
    if (s_active_instance_ == this) {
        s_active_instance_ = nullptr;
    }
}

SyncSouls& SyncSouls::instance() {
    static SyncSouls inst;
    return inst;
}

SyncSouls* SyncSouls::active_instance() {
    return s_active_instance_;
}

void SyncSouls::set_transport(ISyncTransport* transport) {
    transport_.store(transport);
}

ISyncTransport* SyncSouls::transport() const {
    return transport_.load();
}

void SyncSouls::reset() {
    std::lock_guard<std::mutex> lock(mtx_);
    transport_.store(nullptr);
    last_soul_sub_.store(nullptr);
    match_initialized_ = false;
    current_match_id_ = 0;
    genuine_new_match_ = false;
    baseline_applied_ = false;
    fair_pvp_baseline_ = false;
    has_saved_originals_ = false;
    saved_passive_.fill(0);
    saved_round_.fill(0);
    saved_ids_.clear();
    saved_counts_.clear();
    fallback_ids_.clear();
    fallback_counts_.clear();
    has_last_state_ = false;
    last_state_ = SoulModifierTotalsState{};
}

void* SyncSouls::resolve_soul_locked(void* soul_sub) const {
    void* sub = soul_sub ? soul_sub : GameContext::instance().soul_sub();
    if (!sub) sub = last_soul_sub_.load();
    if (sub) last_soul_sub_.store(sub);
    return sub;
}

PlayerSlot SyncSouls::local_slot() const {
    ISyncTransport* t = transport_.load();
    if (t && t->role() == Role::Client) {
        return PlayerSlot::Client;
    }
    return PlayerSlot::Host;
}

bool SyncSouls::register_hooks(HookRegistry& registry, uintptr_t module_base) {
    s_active_instance_ = this;
    registry_.store(&registry);
    module_base_ = module_base;
    if (!registry.add(HookId::Soul_AcquireSoul,
                      reinterpret_cast<void*>(&SyncSouls::detour_acquire_soul))) {
        return false;
    }
    if (!registry.add(HookId::Soul_ResetRunState,
                      reinterpret_cast<void*>(&SyncSouls::detour_reset_run_state))) {
        return false;
    }
    return true;
}

void SyncSouls::detour_acquire_soul(void* soul_sub, void* soul) {
    SyncSouls* self = active_instance();
    FnAcquireSoul orig = self ? self->original<FnAcquireSoul>(HookId::Soul_AcquireSoul) : nullptr;
    if (orig) orig(soul_sub, soul);
    if (self) self->on_local_acquire_soul(soul_sub, 0);
}

void SyncSouls::detour_reset_run_state(void* soul_sub) {
    SyncSouls* self = active_instance();
    FnResetRunState orig =
        self ? self->original<FnResetRunState>(HookId::Soul_ResetRunState) : nullptr;
    if (orig) orig(soul_sub);
    if (self) self->on_local_reset_run_state(soul_sub);
}

bool SyncSouls::begin_new_match(uint32_t match_id) {
    std::lock_guard<std::mutex> lock(mtx_);
    if (match_initialized_ && match_id == current_match_id_) {
        return false;
    }
    match_initialized_ = true;
    current_match_id_ = match_id;
    genuine_new_match_ = true;
    baseline_applied_ = false;
    fair_pvp_baseline_ = false;
    has_saved_originals_ = false;
    saved_passive_.fill(0);
    saved_round_.fill(0);
    saved_ids_.clear();
    saved_counts_.clear();
    fallback_ids_.clear();
    fallback_counts_.clear();
    has_last_state_ = false;
    last_state_ = SoulModifierTotalsState{};
    return true;
}

void SyncSouls::save_originals_locked(void* soul_sub) {
    if (has_saved_originals_ || !soul_sub) return;
    const ue::FBCS_SoulModifierTotals passive = read_totals(soul_sub, ue::off::Soul_CachedPassiveTotals);
    const ue::FBCS_SoulModifierTotals active = read_totals(soul_sub, ue::off::Soul_ActiveRoundTotals);
    std::memcpy(saved_passive_.data(), &passive, SOUL_RAW_STATE_BYTES);
    std::memcpy(saved_round_.data(), &active, SOUL_RAW_STATE_BYTES);
    AcquiredSouls acq;
    if (read_acquired_souls(soul_sub, acq)) {
        saved_ids_ = acq.ids;
        saved_counts_ = acq.counts;
    } else {
        saved_ids_ = fallback_ids_;
        saved_counts_ = fallback_counts_;
    }
    has_saved_originals_ = true;
}

bool SyncSouls::apply_fair_pvp_baseline(void* soul_sub, uint32_t match_id) {
    if (is_remote_apply_active()) return false;
    std::lock_guard<std::mutex> lock(mtx_);

    if (match_id != 0 && (!match_initialized_ || match_id != current_match_id_)) {
        match_initialized_ = true;
        current_match_id_ = match_id;
        genuine_new_match_ = true;
        baseline_applied_ = false;
        fair_pvp_baseline_ = false;
        has_saved_originals_ = false;
        saved_passive_.fill(0);
        saved_round_.fill(0);
        saved_ids_.clear();
        saved_counts_.clear();
        fallback_ids_.clear();
        fallback_counts_.clear();
        has_last_state_ = false;
        last_state_ = SoulModifierTotalsState{};
    } else if (!match_initialized_) {
        match_initialized_ = true;
        current_match_id_ = match_id;
        genuine_new_match_ = true;
    }

    if (baseline_applied_ || !genuine_new_match_) return false;
    void* sub = resolve_soul_locked(soul_sub);
    if (!sub) return false;

    save_originals_locked(sub);

    const ue::FBCS_SoulModifierTotals neutral = neutral_totals();
    SoulModifierTotalsState baseline{};
    baseline.alcohol_max_bonus = neutral.AlcoholMaxBonus;
    baseline.free_change_count_bonus = neutral.FreeChangeCountBonus;
    baseline.hand_limit_bonus = neutral.HandLimitBonus;
    baseline.required_alcohol_offset = neutral.RequiredAlcoholOffset;
    baseline.coin_gained_multiplier = neutral.CoinGainedMultiplier;
    std::memcpy(baseline.raw_passive_bytes, &neutral, SOUL_RAW_STATE_BYTES);
    std::memcpy(baseline.raw_round_bytes, &neutral, SOUL_RAW_STATE_BYTES);
    baseline.is_reset = 0;
    baseline.fair_pvp_baseline = 1;

    {
        RemoteApplyGuard guard;
        write_totals(sub, ue::off::Soul_CachedPassiveTotals, neutral);
        write_totals(sub, ue::off::Soul_ActiveRoundTotals, neutral);
    }

    baseline_applied_ = true;
    fair_pvp_baseline_ = true;
    genuine_new_match_ = false;
    last_state_ = baseline;
    has_last_state_ = true;

    ISyncTransport* t = transport_.load();
    if (t && t->is_connected() && t->role() == Role::Host) {
        MsgSoulSync msg{};
        msg.slot = static_cast<uint8_t>(PlayerSlot::Host);
        msg.state = baseline;
        t->send_message(MsgType::SoulSync, msg);
    }
    return true;
}

bool SyncSouls::restore_local_originals(void* soul_sub) {
    std::lock_guard<std::mutex> lock(mtx_);
    if (!has_saved_originals_) return false;
    void* sub = resolve_soul_locked(soul_sub);
    if (!sub) return false;
    {
        RemoteApplyGuard guard;
        write_raw_totals(sub, ue::off::Soul_CachedPassiveTotals, saved_passive_.data());
        write_raw_totals(sub, ue::off::Soul_ActiveRoundTotals, saved_round_.data());
    }
    fallback_ids_ = saved_ids_;
    fallback_counts_ = saved_counts_;
    saved_ids_.clear();
    saved_counts_.clear();
    has_saved_originals_ = false;
    baseline_applied_ = false;
    fair_pvp_baseline_ = false;
    has_last_state_ = false;
    last_state_ = SoulModifierTotalsState{};
    return true;
}

bool SyncSouls::has_saved_originals() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return has_saved_originals_;
}

SoulModifierTotalsState SyncSouls::capture_locked(void* soul_sub) const {
    void* sub = resolve_soul_locked(soul_sub);
    SoulModifierTotalsState out{};
    ue::FBCS_SoulModifierTotals passive{};
    ue::FBCS_SoulModifierTotals active{};
    if (sub) {
        passive = read_totals(sub, ue::off::Soul_CachedPassiveTotals);
        active = read_totals(sub, ue::off::Soul_ActiveRoundTotals);
    }
    out.alcohol_max_bonus = active.AlcoholMaxBonus;
    out.free_change_count_bonus = active.FreeChangeCountBonus;
    out.hand_limit_bonus = active.HandLimitBonus;
    out.required_alcohol_offset = active.RequiredAlcoholOffset;
    out.coin_gained_multiplier = active.CoinGainedMultiplier;
    std::memcpy(out.raw_passive_bytes, &passive, SOUL_RAW_STATE_BYTES);
    std::memcpy(out.raw_round_bytes, &active, SOUL_RAW_STATE_BYTES);

    AcquiredSouls acq;
    if (sub && read_acquired_souls(sub, acq)) {
        out.acquired_soul_ids = acq.ids;
        out.acquired_soul_counts = acq.counts;
    } else {
        out.acquired_soul_ids = fallback_ids_;
        out.acquired_soul_counts = fallback_counts_;
    }
    out.is_reset = 0;
    out.fair_pvp_baseline = fair_pvp_baseline_ ? 1u : 0u;
    return out;
}

SoulModifierTotalsState SyncSouls::capture_soul_state(void* soul_sub) const {
    std::lock_guard<std::mutex> lock(mtx_);
    return capture_locked(soul_sub);
}

MsgSoulSync SyncSouls::capture_soul_sync(void* soul_sub) const {
    std::lock_guard<std::mutex> lock(mtx_);
    MsgSoulSync msg{};
    msg.slot = static_cast<uint8_t>(local_slot());
    msg.state = capture_locked(soul_sub);
    return msg;
}

void SyncSouls::apply_state_locked(void* soul_sub,
                                   const SoulModifierTotalsState& state) const {
    if (!soul_sub) return;
    RemoteApplyGuard guard;
    ue::FBCS_SoulModifierTotals passive{};
    std::memcpy(&passive, state.raw_passive_bytes, SOUL_RAW_STATE_BYTES);
    ue::FBCS_SoulModifierTotals active{};
    std::memcpy(&active, state.raw_round_bytes, SOUL_RAW_STATE_BYTES);
    active.AlcoholMaxBonus = state.alcohol_max_bonus;
    active.FreeChangeCountBonus = state.free_change_count_bonus;
    active.HandLimitBonus = state.hand_limit_bonus;
    active.RequiredAlcoholOffset = state.required_alcohol_offset;
    active.CoinGainedMultiplier = state.coin_gained_multiplier;
    write_totals(soul_sub, ue::off::Soul_CachedPassiveTotals, passive);
    write_totals(soul_sub, ue::off::Soul_ActiveRoundTotals, active);
}

bool SyncSouls::apply_soul_state(void* soul_sub, const SoulModifierTotalsState& state) {
    std::lock_guard<std::mutex> lock(mtx_);
    void* sub = resolve_soul_locked(soul_sub);
    if (!sub) return false;
    apply_state_locked(sub, state);
    return true;
}

void SyncSouls::merge_fallback_soul_locked(int32_t soul_id, int32_t count) {
    if (soul_id == 0 || count < 0) return;
    auto it = std::find(fallback_ids_.begin(), fallback_ids_.end(), soul_id);
    if (it == fallback_ids_.end()) {
        fallback_ids_.push_back(soul_id);
        fallback_counts_.push_back(count > 0 ? count : 1);
        return;
    }
    if (count == 0) return;
    const size_t idx = static_cast<size_t>(it - fallback_ids_.begin());
    if (count > fallback_counts_[idx]) {
        fallback_counts_[idx] = count;
    }
}

bool SyncSouls::emit_locked(const SoulModifierTotalsState& state, bool force) {
    if (!force && has_last_state_ && soul_state_equal(state, last_state_)) {
        return false;
    }
    ISyncTransport* t = transport_.load();
    if (!t || !t->is_connected() || t->role() == Role::Offline) {
        return false;
    }
    MsgSoulSync msg{};
    msg.slot = static_cast<uint8_t>(local_slot());
    msg.state = state;
    if (!t->send_message(MsgType::SoulSync, msg)) {
        return false;
    }
    last_state_ = state;
    has_last_state_ = true;
    return true;
}

bool SyncSouls::on_local_acquire_soul(void* soul_sub, int32_t soul_id, int32_t count) {
    if (is_remote_apply_active()) return false;
    std::lock_guard<std::mutex> lock(mtx_);
    void* sub = resolve_soul_locked(soul_sub);
    if (!sub) return false;

    AcquiredSouls acq;
    const bool from_container = read_acquired_souls(sub, acq);
    if (!from_container && soul_id != 0) {
        merge_fallback_soul_locked(soul_id, count);
    }

    SoulModifierTotalsState state = capture_locked(sub);
    state.is_reset = 0;
    state.fair_pvp_baseline = fair_pvp_baseline_ ? 1u : 0u;
    return emit_locked(state, false);
}

bool SyncSouls::on_local_reset_run_state(void* soul_sub) {
    if (is_remote_apply_active()) return false;
    std::lock_guard<std::mutex> lock(mtx_);
    void* sub = resolve_soul_locked(soul_sub);
    if (!sub) return false;

    {
        RemoteApplyGuard guard;
        write_totals(sub, ue::off::Soul_ActiveRoundTotals, neutral_totals());
    }

    SoulModifierTotalsState state = capture_locked(sub);
    state.is_reset = 1;
    state.fair_pvp_baseline = fair_pvp_baseline_ ? 1u : 0u;
    const bool sent = emit_locked(state, true);
    last_state_ = state;
    has_last_state_ = true;
    return sent;
}

bool SyncSouls::handle_packet(const DecodedPacket& pkt, CanonicalMatchState& state) {
    if (pkt.type != MsgType::SoulSync) return false;
    MsgSoulSync msg{};
    if (!decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) return false;
    if (msg.slot > static_cast<uint8_t>(PlayerSlot::Client)) return false;

    std::lock_guard<std::mutex> lock(mtx_);
    void* sub = resolve_soul_locked(nullptr);
    const bool baseline = msg.state.fair_pvp_baseline != 0;
    const bool is_local = msg.slot == static_cast<uint8_t>(local_slot());
    match_initialized_ = true;

    if (baseline) {
        if (!has_saved_originals_ && sub) save_originals_locked(sub);
        baseline_applied_ = true;
        fair_pvp_baseline_ = true;
        genuine_new_match_ = false;
    }

    const SoulFullState full = full_from_state(msg.state);
    if (msg.slot == static_cast<uint8_t>(PlayerSlot::Host)) {
        state.host_soul = full;
        if (baseline) state.client_soul = full;
    } else {
        state.client_soul = full;
        if (baseline) state.host_soul = full;
    }

    if (sub && (baseline || is_local)) {
        apply_state_locked(sub, msg.state);
        fallback_ids_ = msg.state.acquired_soul_ids;
        fallback_counts_ = msg.state.acquired_soul_counts;
        last_state_ = msg.state;
        has_last_state_ = true;
    }
    return true;
}

bool SyncSouls::reconcile_from_snapshot(void* soul_sub, const SoulFullState& local_snapshot) {
    std::lock_guard<std::mutex> lock(mtx_);
    void* sub = resolve_soul_locked(soul_sub);
    if (!sub) return false;

    if (local_snapshot.fair_pvp_baseline) {
        if (!has_saved_originals_) save_originals_locked(sub);
        baseline_applied_ = true;
        fair_pvp_baseline_ = true;
    } else {
        baseline_applied_ = false;
        fair_pvp_baseline_ = false;
    }
    match_initialized_ = true;
    genuine_new_match_ = false;

    const SoulModifierTotalsState converted = state_from_full(local_snapshot);
    apply_state_locked(sub, converted);
    fallback_ids_ = local_snapshot.acquired_soul_ids;
    fallback_counts_ = local_snapshot.acquired_soul_counts;
    last_state_ = converted;
    has_last_state_ = true;
    return true;
}

bool SyncSouls::reconcile_from_snapshot(void* soul_sub, const CanonicalMatchState& canonical) {
    const SoulFullState& local =
        local_slot() == PlayerSlot::Host ? canonical.host_soul : canonical.client_soul;
    return reconcile_from_snapshot(soul_sub, local);
}

bool SyncSouls::fair_pvp_baseline_applied() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return baseline_applied_;
}

bool SyncSouls::fair_pvp_baseline_active() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return fair_pvp_baseline_;
}

uint32_t SyncSouls::current_match_id() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return current_match_id_;
}

} // namespace pgmp
