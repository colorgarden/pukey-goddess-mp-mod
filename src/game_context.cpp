#include "game_context.hpp"

#include <utility>

namespace pgmp {

void UiSnapshotCache::update(const LiveGameSnapshotV2& snap) {
    std::lock_guard<std::mutex> lock(mtx_);
    snap_ = snap;
}

LiveGameSnapshotV2 UiSnapshotCache::get() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return snap_;
}

GameContext& GameContext::instance() {
    static GameContext ctx;
    return ctx;
}

void GameContext::set_test_mode(bool enabled) {
    test_mode_.store(enabled);
}

bool GameContext::test_mode() const {
    return test_mode_.load();
}

void GameContext::set_module_base(uintptr_t base) {
    module_base_.store(base);
}

uintptr_t GameContext::module_base() const {
    return module_base_.load();
}

void GameContext::set_live_pointers(void* main_game_sub, void* progress_sub, void* soul_sub, void* glass_handler) {
    main_game_sub_.store(main_game_sub);
    progress_sub_.store(progress_sub);
    soul_sub_.store(soul_sub);
    glass_handler_.store(glass_handler);
}

void GameContext::set_main_game_sub(void* ptr) { main_game_sub_.store(ptr); }
void GameContext::set_progress_sub(void* ptr) { progress_sub_.store(ptr); }
void GameContext::set_soul_sub(void* ptr) { soul_sub_.store(ptr); }
void GameContext::set_glass_handler(void* ptr) { glass_handler_.store(ptr); }
void* GameContext::main_game_sub() const { return main_game_sub_.load(); }
void* GameContext::progress_sub() const { return progress_sub_.load(); }
void* GameContext::soul_sub() const { return soul_sub_.load(); }
void* GameContext::glass_handler() const { return glass_handler_.load(); }

void GameContext::cache_drink(int32_t id, void* obj) {
    if (id == 0 || !obj) return;
    std::lock_guard<std::mutex> lock(asset_mtx_);
    drink_by_id_[id] = obj;
}

void GameContext::cache_skill(int32_t id, void* obj) {
    if (id == 0 || !obj) return;
    std::lock_guard<std::mutex> lock(asset_mtx_);
    skill_by_id_[id] = obj;
}

void GameContext::cache_fam_skill(int32_t id, void* obj) {
    if (id == 0 || !obj) return;
    std::lock_guard<std::mutex> lock(asset_mtx_);
    fam_skill_by_id_[id] = obj;
}

void* GameContext::find_drink(int32_t id) const {
    std::lock_guard<std::mutex> lock(asset_mtx_);
    auto it = drink_by_id_.find(id);
    return it == drink_by_id_.end() ? nullptr : it->second;
}

void* GameContext::find_skill(int32_t id) const {
    std::lock_guard<std::mutex> lock(asset_mtx_);
    auto it = skill_by_id_.find(id);
    return it == skill_by_id_.end() ? nullptr : it->second;
}

void* GameContext::find_fam_skill(int32_t id) const {
    std::lock_guard<std::mutex> lock(asset_mtx_);
    auto it = fam_skill_by_id_.find(id);
    return it == fam_skill_by_id_.end() ? nullptr : it->second;
}

void GameContext::clear_asset_caches() {
    std::lock_guard<std::mutex> lock(asset_mtx_);
    drink_by_id_.clear();
    skill_by_id_.clear();
    fam_skill_by_id_.clear();
}

void GameContext::enqueue_game_thread(std::function<void()> command) {
    if (!command) return;
    std::lock_guard<std::mutex> lock(queue_mtx_);
    game_thread_queue_.push_back(std::move(command));
}

size_t GameContext::drain_game_thread_commands() {
    std::deque<std::function<void()>> pending;
    {
        std::lock_guard<std::mutex> lock(queue_mtx_);
        pending.swap(game_thread_queue_);
    }
    size_t executed = 0;
    for (auto& command : pending) {
        if (command) {
            command();
            ++executed;
        }
    }
    return executed;
}

size_t GameContext::pending_game_thread_commands() const {
    std::lock_guard<std::mutex> lock(queue_mtx_);
    return game_thread_queue_.size();
}

void GameContext::set_net_status(const std::string& status) {
    std::lock_guard<std::mutex> lock(meta_mtx_);
    meta_.net_status = status;
}

void GameContext::set_net_identity(const std::string& local_name, const std::string& peer_name,
                                   bool peer_connected, uint32_t rtt_ms) {
    std::lock_guard<std::mutex> lock(meta_mtx_);
    meta_.local_player_name = local_name;
    meta_.peer_name = peer_name;
    meta_.peer_connected = peer_connected;
    meta_.rtt_ms = rtt_ms;
}

void GameContext::set_save_guard_active(bool active) {
    std::lock_guard<std::mutex> lock(meta_mtx_);
    meta_.save_guard_active = active;
}

void GameContext::set_fair_pvp(bool enabled) {
    std::lock_guard<std::mutex> lock(meta_mtx_);
    meta_.fair_pvp = enabled;
}

void GameContext::set_hooks_ok(bool ok) {
    std::lock_guard<std::mutex> lock(meta_mtx_);
    meta_.hooks_ok = ok;
}

void GameContext::set_waiting_peer(bool waiting, const std::string& reason) {
    std::lock_guard<std::mutex> lock(meta_mtx_);
    meta_.waiting_peer = waiting;
    meta_.waiting_reason = waiting ? reason : std::string();
}

void GameContext::set_state_name(const std::string& state_name) {
    std::lock_guard<std::mutex> lock(meta_mtx_);
    meta_.state_name = state_name;
}

void GameContext::set_peer_coins(int32_t coins) {
    std::lock_guard<std::mutex> lock(meta_mtx_);
    meta_.peer_coins = coins;
}

void GameContext::set_peer_lp(int32_t lp) {
    std::lock_guard<std::mutex> lock(meta_mtx_);
    meta_.peer_lp = lp;
}

void GameContext::set_fam_rule_gauge_max(int32_t gauge_max) {
    std::lock_guard<std::mutex> lock(meta_mtx_);
    meta_.fam_rule_gauge_max = gauge_max;
}

void GameContext::refresh_snapshot() {
    LiveGameSnapshotV2 snap{};
    {
        std::lock_guard<std::mutex> lock(meta_mtx_);
        snap.net_status          = meta_.net_status;
        snap.peer_connected      = meta_.peer_connected;
        snap.rtt_ms              = meta_.rtt_ms;
        snap.local_player_name   = meta_.local_player_name;
        snap.peer_name           = meta_.peer_name;
        snap.save_guard_active   = meta_.save_guard_active;
        snap.fair_pvp            = meta_.fair_pvp;
        snap.hooks_ok            = meta_.hooks_ok;
        snap.state_name          = meta_.state_name;
        snap.peer_coins          = meta_.peer_coins;
        snap.peer_lp             = meta_.peer_lp;
        snap.fam_rule_gauge_max  = meta_.fam_rule_gauge_max;
        snap.waiting_peer        = meta_.waiting_peer;
        snap.waiting_reason      = meta_.waiting_reason;
    }

    const bool testing = test_mode_.load();
    const uintptr_t base = module_base_.load();
    auto valid = [&](const void* ptr) -> bool {
        if (!ptr) return false;
        if (testing) return true;
        if (base == 0) return false;
        return ue::is_valid_uobject(base, ptr);
    };
    auto array_count = [&](const void* obj, uintptr_t offset) -> int32_t {
        const auto arr = ue::read_mem<ue::TArray<void*>>(obj, offset);
        return arr.Num > 0 ? arr.Num : 0;
    };
    auto read_skill_id = [&](void* obj) -> int32_t {
        if (!valid(obj)) return 0;
        void* asset = ue::read_mem<void*>(obj, ue::off::SkillItem_DataAsset);
        if (valid(asset)) {
            const int32_t asset_id = ue::read_mem<int32_t>(asset, ue::off::SkillData_SkillItemID);
            if (asset_id != 0) return asset_id;
        }
        return ue::read_mem<int32_t>(obj, ue::off::SkillData_SkillItemID);
    };
    auto read_status = [&](void* drinker, int32_t& alcohol, int32_t& alcohol_max,
                           int32_t& tp, uint8_t& alcohol_state, bool& busted) {
        if (!valid(drinker)) return;
        void* status_comp = ue::read_mem<void*>(drinker, ue::off::Drinker_StatusComp);
        if (!valid(status_comp)) return;
        alcohol       = ue::read_mem<int32_t>(status_comp, ue::off::Status_AlcoholCurrent);
        alcohol_max   = ue::read_mem<int32_t>(status_comp, ue::off::Status_AlcoholMax);
        tp            = ue::read_mem<int32_t>(status_comp, ue::off::Status_TotalTP);
        alcohol_state = ue::read_mem<uint8_t>(status_comp, ue::off::Status_AlcoholState);
        busted        = ue::read_mem<uint8_t>(status_comp, ue::off::Status_bBusted) != 0;
    };

    void* mgs = main_game_sub_.load();
    snap.in_game = valid(mgs);
    if (snap.in_game) {
        snap.turn       = ue::read_mem<int32_t>(mgs, ue::off::MGS_CurrentTurn);
        snap.deck_count = array_count(mgs, ue::off::MGS_DrinkDeck);
        snap.hand_count = array_count(mgs, ue::off::MGS_PlayerDrinkHand);
        snap.fam_rule_gauge = ue::read_mem<int32_t>(mgs, ue::off::MGS_FamRuleGauge);

        void* active_skill = ue::read_mem<void*>(mgs, ue::off::MGS_CurrentFamSkill);
        snap.active_fam_rule = read_skill_id(active_skill);
        void* partner_skill = ue::read_mem<void*>(mgs, ue::off::MGS_LastSuggestedFamSkillPartner);
        snap.active_fam_rule_partner = read_skill_id(partner_skill);

        void* player = ue::read_mem<void*>(mgs, ue::off::MGS_Player);
        read_status(player, snap.local_alcohol, snap.local_alcohol_max,
                    snap.local_tp, snap.local_alcohol_state, snap.local_busted);

        void* bartender = ue::read_mem<void*>(mgs, ue::off::MGS_Bartender);
        read_status(bartender, snap.peer_alcohol, snap.peer_alcohol_max,
                    snap.peer_tp, snap.peer_alcohol_state, snap.peer_busted);
    }

    void* progress = progress_sub_.load();
    if (valid(progress)) {
        snap.local_coins   = ue::read_mem<int32_t>(progress, ue::off::Progress_CurrentCoins);
        snap.local_lp      = ue::read_mem<int32_t>(progress, ue::off::Progress_CurrentLP);
        snap.skill_count   = array_count(progress, ue::off::Progress_CurrentSkillItems);
        snap.soul_count    = ue::read_mem<int32_t>(progress, ue::off::Progress_CurrentSoulVariety);
    }

    void* soul = soul_sub_.load();
    if (valid(soul)) {
        snap.soul_modifiers = ue::read_mem<ue::FBCS_SoulModifierTotals>(soul, ue::off::Soul_ActiveRoundTotals);
    }

    publish_snapshot(snap);
}

void GameContext::publish_snapshot(const LiveGameSnapshotV2& snap) {
    snapshot_cache_.update(snap);
}

LiveGameSnapshotV2 GameContext::snapshot() const {
    return snapshot_cache_.get();
}

UiSnapshotCache& GameContext::snapshot_cache() {
    return snapshot_cache_;
}

const UiSnapshotCache& GameContext::snapshot_cache() const {
    return snapshot_cache_;
}

} // namespace pgmp
