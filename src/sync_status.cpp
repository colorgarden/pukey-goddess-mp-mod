#include "sync_status.hpp"

#include "remote_apply_guard.hpp"
#include "ue_types.hpp"

#include <utility>

namespace pgmp {

namespace {

uint8_t clamp_u8(int32_t value) {
    if (value < 0) return 0u;
    if (value > 255) return 255u;
    return static_cast<uint8_t>(value);
}

void* drinker_status_comp(void* main_game_sub, uintptr_t drinker_offset) {
    if (!main_game_sub) return nullptr;
    void* drinker = ue::read_mem<void*>(main_game_sub, drinker_offset);
    if (!drinker) return nullptr;
    return ue::read_mem<void*>(drinker, ue::off::Drinker_StatusComp);
}

void write_peer_drinker(void* status_comp,
                        const DrinkerState& state,
                        const std::function<void(void*)>& bust_handler) {
    if (!status_comp) return;
    const bool was_busted = ue::read_mem<uint8_t>(status_comp, ue::off::Status_bBusted) != 0;
    const bool should_bust = state.busted != 0;
    ue::write_mem<uint8_t>(status_comp, ue::off::Status_bBusted, should_bust ? 1u : 0u);
    ue::write_mem<int32_t>(status_comp, ue::off::Status_AlcoholCurrent, state.alcohol_current);
    ue::write_mem<int32_t>(status_comp, ue::off::Status_AlcoholPrevious, state.alcohol_previous);
    ue::write_mem<int32_t>(status_comp, ue::off::Status_AlcoholMax, state.alcohol_max);
    ue::write_mem<float>(status_comp, ue::off::Status_AlcoholPercent, state.alcohol_percent);
    ue::write_mem<int32_t>(status_comp, ue::off::Status_Level, state.level);
    ue::write_mem<int32_t>(status_comp, ue::off::Status_TotalTP, state.total_tp);
    ue::write_mem<int32_t>(status_comp, ue::off::Status_TotalAlcoholConsumed, state.total_alcohol_consumed);
    ue::write_mem<uint8_t>(status_comp, ue::off::Status_AlcoholState, state.alcohol_state);
    ue::write_mem<uint8_t>(status_comp, ue::off::Status_LastDrinkAlcoholPower,
                           clamp_u8(state.last_drink_power));
    if (should_bust && !was_busted && bust_handler) {
        bust_handler(status_comp);
    }
}

} // namespace

SyncStatus::SyncStatus(GameContext& ctx, ISyncTransport& transport)
    : ctx_(ctx), transport_(transport) {}

PlayerSlot SyncStatus::local_slot() const {
    return transport_.role() == Role::Client ? PlayerSlot::Client : PlayerSlot::Host;
}

PlayerSlot SyncStatus::peer_slot() const {
    return local_slot() == PlayerSlot::Host ? PlayerSlot::Client : PlayerSlot::Host;
}

uint8_t SyncStatus::slot_for_status(void* status_comp, void* main_game_sub) const {
    if (status_comp && main_game_sub) {
        void* bartender_status = drinker_status_comp(main_game_sub, ue::off::MGS_Bartender);
        if (bartender_status && status_comp == bartender_status) {
            return static_cast<uint8_t>(peer_slot());
        }
    }
    return static_cast<uint8_t>(local_slot());
}

DrinkerState SyncStatus::capture_drinker(void* status_comp, void* progress_sub) const {
    DrinkerState state{};
    if (status_comp) {
        state.busted = ue::read_mem<uint8_t>(status_comp, ue::off::Status_bBusted) != 0 ? 1u : 0u;
        state.alcohol_state = ue::read_mem<uint8_t>(status_comp, ue::off::Status_AlcoholState);
        state.alcohol_current = ue::read_mem<int32_t>(status_comp, ue::off::Status_AlcoholCurrent);
        state.alcohol_previous = ue::read_mem<int32_t>(status_comp, ue::off::Status_AlcoholPrevious);
        state.alcohol_max = ue::read_mem<int32_t>(status_comp, ue::off::Status_AlcoholMax);
        state.alcohol_percent = ue::read_mem<float>(status_comp, ue::off::Status_AlcoholPercent);
        state.level = ue::read_mem<int32_t>(status_comp, ue::off::Status_Level);
        state.total_tp = ue::read_mem<int32_t>(status_comp, ue::off::Status_TotalTP);
        state.total_alcohol_consumed =
            ue::read_mem<int32_t>(status_comp, ue::off::Status_TotalAlcoholConsumed);
        state.last_drink_power =
            static_cast<int32_t>(ue::read_mem<uint8_t>(status_comp, ue::off::Status_LastDrinkAlcoholPower));
    }
    if (progress_sub) {
        state.lp = ue::read_mem<int32_t>(progress_sub, ue::off::Progress_CurrentLP);
        state.max_lp = ue::read_mem<int32_t>(progress_sub, ue::off::Progress_CurrentMaxLP);
    }
    return state;
}

MsgAlcoholFullSync SyncStatus::capture_alcohol_full_sync(void* main_game_sub, void* progress_sub) const {
    MsgAlcoholFullSync msg{};
    msg.slot = static_cast<uint8_t>(local_slot());
    if (!main_game_sub) return msg;
    msg.turn = ue::read_mem<int32_t>(main_game_sub, ue::off::MGS_CurrentTurn);
    msg.cool_off_override =
        clamp_u8(ue::read_mem<int32_t>(main_game_sub, ue::off::MGS_CoolOffAlcoholOverride));
    msg.is_recover_coin_flip =
        ue::read_mem<uint8_t>(main_game_sub, ue::off::MGS_bIsRecoverCoinFlip) != 0 ? 1u : 0u;
    msg.is_reverse_glass_select =
        ue::read_mem<uint8_t>(main_game_sub, ue::off::MGS_bIsReverseGlassSelect) != 0 ? 1u : 0u;
    msg.is_finished_1st_cheer =
        ue::read_mem<uint8_t>(main_game_sub, ue::off::MGS_bIsFinished1stCheer) != 0 ? 1u : 0u;
    void* local_status = drinker_status_comp(main_game_sub, ue::off::MGS_Player);
    msg.drinker = capture_drinker(local_status, progress_sub);
    return msg;
}

bool SyncStatus::send_full_sync(void* main_game_sub, void* progress_sub) {
    if (is_remote_apply_active()) return false;
    if (!transport_.is_connected()) return false;
    if (!main_game_sub) return false;
    const MsgAlcoholFullSync msg = capture_alcohol_full_sync(main_game_sub, progress_sub);
    return transport_.send_message(MsgType::AlcoholFullSync, msg);
}

void SyncStatus::broadcast_for_status(void* status_comp) {
    if (is_remote_apply_active()) return;
    if (!transport_.is_connected()) return;
    void* main_game_sub = ctx_.main_game_sub();
    if (!main_game_sub) return;
    void* progress_sub = ctx_.progress_sub();
    MsgAlcoholFullSync msg = capture_alcohol_full_sync(main_game_sub, progress_sub);
    if (status_comp) {
        void* local_status = drinker_status_comp(main_game_sub, ue::off::MGS_Player);
        if (local_status != status_comp) {
            msg.drinker = capture_drinker(status_comp, progress_sub);
            msg.slot = slot_for_status(status_comp, main_game_sub);
        }
    }
    transport_.send_message(MsgType::AlcoholFullSync, msg);
}

void SyncStatus::on_drink(void* status_comp, void*, void*) {
    broadcast_for_status(status_comp);
}

void SyncStatus::on_add_alcohol(void* status_comp, int32_t) {
    broadcast_for_status(status_comp);
}

void SyncStatus::on_set_alcohol(void* status_comp, int32_t, bool) {
    broadcast_for_status(status_comp);
}

void SyncStatus::on_set_alc_max(void* status_comp, int32_t) {
    broadcast_for_status(status_comp);
}

void SyncStatus::on_set_total_tp(void* status_comp, int32_t) {
    broadcast_for_status(status_comp);
}

void SyncStatus::on_bust(void* status_comp) {
    broadcast_for_status(status_comp);
}

void SyncStatus::on_add_alcohol_max(void*, int32_t) {
    broadcast_for_status(nullptr);
}

void SyncStatus::on_alcohol_full_sync(const MsgAlcoholFullSync& msg) {
    if (msg.slot > static_cast<uint8_t>(PlayerSlot::Client)) return;
    if (msg.slot == static_cast<uint8_t>(local_slot())) return;
    ctx_.set_peer_lp(msg.drinker.lp);
    std::lock_guard<std::mutex> lock(mtx_);
    pending_alcohol_.push_back(msg);
}

void SyncStatus::on_status_sync(const MsgStatusSync& msg) {
    std::lock_guard<std::mutex> lock(mtx_);
    pending_status_.push_back(msg);
}

bool SyncStatus::apply_alcohol_full_sync(const MsgAlcoholFullSync& msg,
                                         void* main_game_sub,
                                         const std::function<void(void*)>& bust_handler) {
    if (!main_game_sub) return false;
    ue::write_mem<int32_t>(main_game_sub, ue::off::MGS_CoolOffAlcoholOverride,
                           static_cast<int32_t>(msg.cool_off_override));
    ue::write_mem<uint8_t>(main_game_sub, ue::off::MGS_bIsRecoverCoinFlip,
                           msg.is_recover_coin_flip != 0 ? 1u : 0u);
    ue::write_mem<uint8_t>(main_game_sub, ue::off::MGS_bIsReverseGlassSelect,
                           msg.is_reverse_glass_select != 0 ? 1u : 0u);
    ue::write_mem<uint8_t>(main_game_sub, ue::off::MGS_bIsFinished1stCheer,
                           msg.is_finished_1st_cheer != 0 ? 1u : 0u);

    void* bartender_status = drinker_status_comp(main_game_sub, ue::off::MGS_Bartender);
    if (!bartender_status) return false;
    write_peer_drinker(bartender_status, msg.drinker, bust_handler);
    return true;
}

bool SyncStatus::apply_status_sync(const MsgStatusSync& msg,
                                   void* main_game_sub,
                                   const std::function<void(void*)>& bust_handler) {
    if (!main_game_sub) return false;
    void* bartender_status = drinker_status_comp(main_game_sub, ue::off::MGS_Bartender);
    if (!bartender_status) return false;

    const bool was_busted = ue::read_mem<uint8_t>(bartender_status, ue::off::Status_bBusted) != 0;
    const bool should_bust = msg.sender_busted != 0;
    ue::write_mem<uint8_t>(bartender_status, ue::off::Status_bBusted, should_bust ? 1u : 0u);
    ue::write_mem<int32_t>(bartender_status, ue::off::Status_AlcoholCurrent, msg.sender_alcohol);
    ue::write_mem<int32_t>(bartender_status, ue::off::Status_AlcoholMax, msg.sender_alcohol_max);
    ue::write_mem<int32_t>(bartender_status, ue::off::Status_TotalTP, msg.sender_tp);
    if (should_bust && !was_busted && bust_handler) {
        bust_handler(bartender_status);
    }
    return true;
}

size_t SyncStatus::apply_pending_reconciliation(void* main_game_sub, void*) {
    std::deque<MsgAlcoholFullSync> alcohol;
    std::deque<MsgStatusSync> status;
    std::function<void(void*)> bust_handler;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        alcohol.swap(pending_alcohol_);
        status.swap(pending_status_);
        bust_handler = bust_handler_;
    }
    if (alcohol.empty() && status.empty()) return 0;
    if (!main_game_sub) {
        std::lock_guard<std::mutex> lock(mtx_);
        pending_alcohol_.insert(pending_alcohol_.begin(), alcohol.begin(), alcohol.end());
        pending_status_.insert(pending_status_.begin(), status.begin(), status.end());
        return 0;
    }

    RemoteApplyGuard guard;
    size_t applied = 0;
    for (const MsgAlcoholFullSync& msg : alcohol) {
        if (msg.slot == static_cast<uint8_t>(local_slot())) continue;
        if (apply_alcohol_full_sync(msg, main_game_sub, bust_handler)) ++applied;
    }
    for (const MsgStatusSync& msg : status) {
        if (apply_status_sync(msg, main_game_sub, bust_handler)) ++applied;
    }
    return applied;
}

size_t SyncStatus::pending_alcohol_syncs() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return pending_alcohol_.size();
}

size_t SyncStatus::pending_status_syncs() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return pending_status_.size();
}

void SyncStatus::clear_pending() {
    std::lock_guard<std::mutex> lock(mtx_);
    pending_alcohol_.clear();
    pending_status_.clear();
}

void SyncStatus::set_bust_handler(std::function<void(void*)> handler) {
    std::lock_guard<std::mutex> lock(mtx_);
    bust_handler_ = std::move(handler);
}

} // namespace pgmp
