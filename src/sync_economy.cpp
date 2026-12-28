#include "sync_economy.hpp"

#include <limits>

namespace pgmp {

namespace {

thread_local int g_coin_tx_depth = 0;

int32_t clamp_i32(int64_t value) {
    const auto lo = std::numeric_limits<int32_t>::min();
    const auto hi = std::numeric_limits<int32_t>::max();
    if (value < lo) return lo;
    if (value > hi) return hi;
    return static_cast<int32_t>(value);
}

void* resolve_progress(void* progress_sub) {
    return progress_sub ? progress_sub : GameContext::instance().progress_sub();
}

void* resolve_main_game(void* main_game_sub) {
    return main_game_sub ? main_game_sub : GameContext::instance().main_game_sub();
}

void write_multipliers(void* main_game_sub, float gain, float used, float fam) {
    if (!main_game_sub) return;
    ue::write_mem<float>(main_game_sub, ue::off::MGS_CoinGainedMultiplier, gain);
    ue::write_mem<float>(main_game_sub, ue::off::MGS_CoinUsedMultiplier, used);
    ue::write_mem<float>(main_game_sub, ue::off::MGS_FamCoinGainedMultiplier, fam);
}

void apply_coin_message(const MsgCoinSync& msg, EconomyState& economy) {
    if (msg.slot == static_cast<uint8_t>(PlayerSlot::Host)) {
        economy.host_balance = msg.balance;
    } else {
        economy.client_balance = msg.balance;
    }
    economy.last_delta = msg.delta;
    economy.last_slot = msg.slot;
    economy.last_reason = msg.reason;
    economy.fair_pvp_baseline = msg.fair_pvp_baseline;
    economy.coin_gain_mult = msg.coin_gain_mult;
    economy.coin_used_mult = msg.coin_used_mult;
    economy.fam_coin_gain_mult = msg.fam_coin_gain_mult;
}

} // namespace

SyncEconomy::SyncEconomy(ISyncTransport* transport) : transport_(transport) {}

void SyncEconomy::set_transport(ISyncTransport* transport) {
    std::lock_guard<std::mutex> lock(mtx_);
    transport_ = transport;
}

ISyncTransport* SyncEconomy::transport() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return transport_;
}

PlayerSlot SyncEconomy::local_slot() const {
    return (transport_ && transport_->role() == Role::Client) ? PlayerSlot::Client : PlayerSlot::Host;
}

bool SyncEconomy::on_local_coin_changed(void* progress_sub, void* main_game_sub, uint32_t reason) {
    if (is_remote_apply_active()) return false;
    void* progress = resolve_progress(progress_sub);
    if (!progress) return false;
    void* main_game = resolve_main_game(main_game_sub);
    const int64_t new_balance = static_cast<int64_t>(
        ue::read_mem<int32_t>(progress, ue::off::Progress_CurrentCoins));

    std::lock_guard<std::mutex> lock(mtx_);
    const int64_t delta = new_balance - local_balance_;
    if (delta == 0) return false;
    local_balance_ = new_balance;

    float gain = coin_gain_mult_;
    float used = coin_used_mult_;
    float fam = fam_coin_gain_mult_;
    if (main_game) {
        gain = ue::read_mem<float>(main_game, ue::off::MGS_CoinGainedMultiplier);
        used = ue::read_mem<float>(main_game, ue::off::MGS_CoinUsedMultiplier);
        fam = ue::read_mem<float>(main_game, ue::off::MGS_FamCoinGainedMultiplier);
        coin_gain_mult_ = gain;
        coin_used_mult_ = used;
        fam_coin_gain_mult_ = fam;
    }

    if (g_coin_tx_depth > 0) {
        pending_.active = true;
        pending_.delta += delta;
        pending_.balance = new_balance;
        if (pending_.reason == 0) pending_.reason = reason;
        pending_.gain_mult = gain;
        pending_.used_mult = used;
        pending_.fam_gain_mult = fam;
        return false;
    }
    return emit_coin_sync_locked(new_balance, delta, reason, gain, used, fam);
}

void SyncEconomy::begin_local_transaction(uint32_t reason) {
    ++g_coin_tx_depth;
    if (g_coin_tx_depth != 1) return;
    std::lock_guard<std::mutex> lock(mtx_);
    pending_ = PendingTransaction{};
    pending_.reason = reason;
}

void SyncEconomy::end_local_transaction() {
    if (g_coin_tx_depth <= 0) return;
    --g_coin_tx_depth;
    if (g_coin_tx_depth != 0) return;
    std::lock_guard<std::mutex> lock(mtx_);
    flush_pending_locked();
}

int SyncEconomy::local_transaction_depth() { return g_coin_tx_depth; }

bool SyncEconomy::flush_pending_locked() {
    if (!pending_.active) return false;
    const PendingTransaction pending = pending_;
    pending_ = PendingTransaction{};
    return emit_coin_sync_locked(pending.balance, pending.delta, pending.reason,
                                 pending.gain_mult, pending.used_mult, pending.fam_gain_mult);
}

bool SyncEconomy::emit_coin_sync_locked(int64_t balance, int64_t delta, uint32_t reason,
                                        float gain_mult, float used_mult, float fam_gain_mult) {
    MsgCoinSync msg{};
    msg.slot = static_cast<uint8_t>(local_slot());
    msg.fair_pvp_baseline = fair_pvp_baseline_ ? 1u : 0u;
    msg.balance = balance;
    msg.delta = delta;
    msg.reason = reason;
    msg.coin_gain_mult = gain_mult;
    msg.coin_used_mult = used_mult;
    msg.fam_coin_gain_mult = fam_gain_mult;

    last_delta_ = delta;
    last_slot_ = msg.slot;
    last_reason_ = reason;

    if (!transport_ || !transport_->is_connected()) return false;
    return transport_->send_message(MsgType::CoinSync, msg);
}

void SyncEconomy::begin_new_match(uint32_t match_id) {
    std::lock_guard<std::mutex> lock(mtx_);
    if (match_initialized_ && match_id == current_match_id_) return;
    match_initialized_ = true;
    current_match_id_ = match_id;
    baseline_applied_ = false;
    fair_pvp_baseline_ = false;
    local_balance_ = 0;
    peer_balance_ = 0;
    last_delta_ = 0;
    last_slot_ = 0;
    last_reason_ = 0;
    coin_gain_mult_ = 1.0f;
    coin_used_mult_ = 1.0f;
    fam_coin_gain_mult_ = 1.0f;
    pending_ = PendingTransaction{};
}

bool SyncEconomy::apply_fair_pvp_baseline(void* progress_sub, void* main_game_sub,
                                          int64_t starting_coins, float gain_mult,
                                          float used_mult, float fam_gain_mult) {
    std::lock_guard<std::mutex> lock(mtx_);
    if (baseline_applied_) return false;
    void* progress = resolve_progress(progress_sub);
    if (!progress) return false;
    void* main_game = resolve_main_game(main_game_sub);

    {
        RemoteApplyGuard guard;
        ue::write_mem<int32_t>(progress, ue::off::Progress_CurrentCoins, clamp_i32(starting_coins));
        write_multipliers(main_game, gain_mult, used_mult, fam_gain_mult);
    }
    baseline_applied_ = true;
    fair_pvp_baseline_ = true;
    local_balance_ = static_cast<int64_t>(clamp_i32(starting_coins));
    coin_gain_mult_ = gain_mult;
    coin_used_mult_ = used_mult;
    fam_coin_gain_mult_ = fam_gain_mult;
    return true;
}

EconomyState SyncEconomy::capture_economy_state(void* progress_sub, void* main_game_sub) const {
    void* progress = resolve_progress(progress_sub);
    void* main_game = resolve_main_game(main_game_sub);

    std::lock_guard<std::mutex> lock(mtx_);
    EconomyState out{};
    const int64_t local_coins = progress
        ? static_cast<int64_t>(ue::read_mem<int32_t>(progress, ue::off::Progress_CurrentCoins))
        : local_balance_;
    if (local_slot() == PlayerSlot::Host) {
        out.host_balance = local_coins;
        out.client_balance = peer_balance_;
    } else {
        out.client_balance = local_coins;
        out.host_balance = peer_balance_;
    }
    out.last_delta = last_delta_;
    out.last_slot = last_slot_;
    out.fair_pvp_baseline = fair_pvp_baseline_ ? 1u : 0u;
    out.last_reason = last_reason_;
    if (main_game) {
        out.coin_gain_mult = ue::read_mem<float>(main_game, ue::off::MGS_CoinGainedMultiplier);
        out.coin_used_mult = ue::read_mem<float>(main_game, ue::off::MGS_CoinUsedMultiplier);
        out.fam_coin_gain_mult = ue::read_mem<float>(main_game, ue::off::MGS_FamCoinGainedMultiplier);
    } else {
        out.coin_gain_mult = coin_gain_mult_;
        out.coin_used_mult = coin_used_mult_;
        out.fam_coin_gain_mult = fam_coin_gain_mult_;
    }
    return out;
}

bool SyncEconomy::handle_packet(const DecodedPacket& pkt, CanonicalMatchState& state) {
    if (pkt.type != MsgType::CoinSync) return false;
    MsgCoinSync msg{};
    if (!decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) return false;
    if (msg.slot > static_cast<uint8_t>(PlayerSlot::Client)) return false;

    std::lock_guard<std::mutex> lock(mtx_);
    RemoteApplyGuard guard;
    apply_coin_message(msg, state.economy);

    coin_gain_mult_ = msg.coin_gain_mult;
    coin_used_mult_ = msg.coin_used_mult;
    fam_coin_gain_mult_ = msg.fam_coin_gain_mult;
    write_multipliers(GameContext::instance().main_game_sub(), msg.coin_gain_mult,
                      msg.coin_used_mult, msg.fam_coin_gain_mult);

    if (static_cast<PlayerSlot>(msg.slot) != local_slot()) {
        peer_balance_ = msg.balance;
        GameContext::instance().set_peer_coins(clamp_i32(msg.balance));
    } else {
        local_balance_ = msg.balance;
    }
    if (msg.fair_pvp_baseline != 0) {
        fair_pvp_baseline_ = true;
        baseline_applied_ = true;
    }
    return true;
}

bool SyncEconomy::reconcile_from_snapshot(const EconomyState& snap) {
    std::lock_guard<std::mutex> lock(mtx_);
    RemoteApplyGuard guard;
    const bool local_is_host = local_slot() == PlayerSlot::Host;
    const int64_t local_balance = local_is_host ? snap.host_balance : snap.client_balance;
    const int64_t peer_balance = local_is_host ? snap.client_balance : snap.host_balance;

    local_balance_ = local_balance;
    peer_balance_ = peer_balance;
    last_delta_ = snap.last_delta;
    last_slot_ = snap.last_slot;
    last_reason_ = snap.last_reason;
    coin_gain_mult_ = snap.coin_gain_mult;
    coin_used_mult_ = snap.coin_used_mult;
    fam_coin_gain_mult_ = snap.fam_coin_gain_mult;
    if (snap.fair_pvp_baseline != 0) {
        fair_pvp_baseline_ = true;
        baseline_applied_ = true;
    }
    pending_ = PendingTransaction{};

    GameContext& ctx = GameContext::instance();
    ctx.set_peer_coins(clamp_i32(peer_balance));
    write_multipliers(ctx.main_game_sub(), snap.coin_gain_mult, snap.coin_used_mult,
                      snap.fam_coin_gain_mult);
    if (void* progress = ctx.progress_sub()) {
        ue::write_mem<int32_t>(progress, ue::off::Progress_CurrentCoins, clamp_i32(local_balance));
    }
    return true;
}

} // namespace pgmp
