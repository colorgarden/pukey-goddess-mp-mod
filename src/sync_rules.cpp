#include "sync_rules.hpp"

#include "game_context.hpp"
#include "remote_apply_guard.hpp"
#include "ue_types.hpp"

#include <algorithm>
#include <chrono>

namespace pgmp {

namespace {

bool valid_obj(const void* ptr) {
    if (!ptr) return false;
    const auto& ctx = GameContext::instance();
    if (ctx.test_mode()) return true;
    const uintptr_t base = ctx.module_base();
    if (base == 0) return false;
    return ue::is_valid_uobject(base, ptr);
}

int32_t read_skill_id(const void* obj) {
    if (!valid_obj(obj)) return 0;
    void* asset = ue::read_mem<void*>(obj, ue::off::SkillItem_DataAsset);
    if (valid_obj(asset)) {
        const int32_t id = ue::read_mem<int32_t>(asset, ue::off::SkillData_SkillItemID);
        if (id != 0) return id;
    }
    return ue::read_mem<int32_t>(obj, ue::off::SkillData_SkillItemID);
}

std::vector<int32_t> read_active_ids(void* main_game_sub) {
    std::vector<int32_t> ids;
    if (!valid_obj(main_game_sub)) return ids;
    const auto arr = ue::read_mem<ue::TArray<void*>>(main_game_sub, ue::off::MGS_CurrentFamSkills);
    if (!arr.Data || arr.Num <= 0) return ids;
    ids.reserve(static_cast<size_t>(arr.Num));
    for (int32_t i = 0; i < arr.Num; ++i) {
        const int32_t id = read_skill_id(arr.Data[i]);
        if (id != 0) ids.push_back(id);
    }
    return ids;
}

MsgRuleStateSync to_msg(const RuleState& state) {
    MsgRuleStateSync msg{};
    msg.turn = state.turn;
    msg.gauge = state.gauge;
    msg.gauge_max = state.gauge_max;
    msg.primary_id = state.primary_id;
    msg.partner_id = state.partner_id;
    msg.last_suggested_id = state.last_suggested_id;
    msg.last_suggested_partner_id = state.last_suggested_partner_id;
    msg.reroll_cost_paid = state.reroll_cost_paid;
    msg.is_reroll = state.is_reroll ? 1u : 0u;
    msg.active_skill_ids = state.active_skill_ids;
    return msg;
}

RuleState from_msg(const MsgRuleStateSync& msg) {
    RuleState state{};
    state.turn = msg.turn;
    state.gauge = msg.gauge;
    state.gauge_max = msg.gauge_max;
    state.primary_id = msg.primary_id;
    state.partner_id = msg.partner_id;
    state.last_suggested_id = msg.last_suggested_id;
    state.last_suggested_partner_id = msg.last_suggested_partner_id;
    state.reroll_cost_paid = msg.reroll_cost_paid;
    state.is_reroll = msg.is_reroll != 0;
    state.active_skill_ids = msg.active_skill_ids;
    return state;
}

} // namespace

SyncRules::SyncRules(ISyncTransport* transport) {
    transport_.store(transport);
}

void SyncRules::set_transport(ISyncTransport* transport) {
    transport_.store(transport);
}

void SyncRules::set_timeout_ms(uint32_t timeout_ms) {
    timeout_ms_.store(timeout_ms);
}

RuleState SyncRules::capture_rule_state(void* main_game_sub) const {
    RuleState state{};
    state.gauge_max = gauge_max_.load();
    if (state.gauge_max <= 0) {
        state.gauge_max = GameContext::instance().snapshot().fam_rule_gauge_max;
    }
    state.is_reroll = is_reroll_.load();
    state.reroll_cost_paid = reroll_cost_paid_.load();
    if (!valid_obj(main_game_sub)) return state;

    last_main_game_sub_.store(main_game_sub);
    state.turn = ue::read_mem<int32_t>(main_game_sub, ue::off::MGS_CurrentTurn);
    state.gauge = ue::read_mem<int32_t>(main_game_sub, ue::off::MGS_FamRuleGauge);
    state.primary_id = read_skill_id(
        ue::read_mem<void*>(main_game_sub, ue::off::MGS_CurrentFamSkill));
    state.last_suggested_id = read_skill_id(
        ue::read_mem<void*>(main_game_sub, ue::off::MGS_LastSuggestedFamSkill));
    state.last_suggested_partner_id = read_skill_id(
        ue::read_mem<void*>(main_game_sub, ue::off::MGS_LastSuggestedFamSkillPartner));
    state.active_skill_ids = read_active_ids(main_game_sub);

    int32_t partner = 0;
    for (int32_t id : state.active_skill_ids) {
        if (id != state.primary_id) {
            partner = id;
            break;
        }
    }
    if (partner == 0 && state.last_suggested_partner_id != 0) {
        partner = state.last_suggested_partner_id;
    }
    if (partner == 0) partner = partner_id_.load();
    state.partner_id = partner;
    return state;
}

void SyncRules::apply_rule_state(void* main_game_sub, const RuleState& state) {
    RemoteApplyGuard guard;
    gauge_max_.store(state.gauge_max);
    partner_id_.store(state.partner_id);
    is_reroll_.store(state.is_reroll);
    reroll_cost_paid_.store(state.reroll_cost_paid);
    GameContext::instance().set_fam_rule_gauge_max(state.gauge_max);
    if (main_game_sub) last_main_game_sub_.store(main_game_sub);
    if (!valid_obj(main_game_sub)) return;

    auto& ctx = GameContext::instance();
    ue::write_mem<int32_t>(main_game_sub, ue::off::MGS_FamRuleGauge, state.gauge);

    auto write_ptr = [&](uintptr_t offset, int32_t id) {
        if (id == 0) {
            void* null_ptr = nullptr;
            ue::write_mem<void*>(main_game_sub, offset, null_ptr);
            return;
        }
        if (void* obj = ctx.find_fam_skill(id)) {
            ue::write_mem<void*>(main_game_sub, offset, obj);
        }
    };
    write_ptr(ue::off::MGS_CurrentFamSkill, state.primary_id);
    write_ptr(ue::off::MGS_LastSuggestedFamSkill, state.last_suggested_id);
    write_ptr(ue::off::MGS_LastSuggestedFamSkillPartner, state.last_suggested_partner_id);

    auto arr = ue::read_mem<ue::TArray<void*>>(main_game_sub, ue::off::MGS_CurrentFamSkills);
    if (arr.Data && arr.Max > 0) {
        const int32_t count = static_cast<int32_t>(state.active_skill_ids.size());
        const int32_t n = std::min(count, arr.Max);
        for (int32_t i = 0; i < n; ++i) {
            const int32_t id = state.active_skill_ids[static_cast<size_t>(i)];
            arr.Data[i] = id != 0 ? ctx.find_fam_skill(id) : nullptr;
        }
        arr.Num = n;
        ue::write_mem<ue::TArray<void*>>(main_game_sub, ue::off::MGS_CurrentFamSkills, arr);
    }
}

bool SyncRules::handle_packet(const DecodedPacket& pkt, CanonicalMatchState& canonical) {
    if (pkt.type == MsgType::FamSkillSync) {
        MsgFamSkillSync msg{};
        if (!decode_message(pkt, MsgType::FamSkillSync, msg)) return false;
        {
            std::lock_guard<std::mutex> lock(rx_mtx_);
            rx_fam_skills_.push_back(msg);
        }
        rx_cv_.notify_all();
        canonical.rule.turn = msg.turn;
        if (msg.fam_skill_id != 0) canonical.rule.last_suggested_id = msg.fam_skill_id;
        return true;
    }
    if (pkt.type == MsgType::RuleStateSync) {
        MsgRuleStateSync msg{};
        if (!decode_message(pkt, MsgType::RuleStateSync, msg)) return false;
        const RuleState state = from_msg(msg);
        void* sub = GameContext::instance().main_game_sub();
        if (!sub) sub = last_main_game_sub_.load();
        apply_rule_state(sub, state);
        canonical.rule = state;
        return true;
    }
    return false;
}

void SyncRules::send_rule_state(const RuleState& state) {
    if (is_remote_apply_active()) return;
    ISyncTransport* transport = transport_.load();
    if (!transport || !transport->is_connected()) return;
    if (transport->role() == Role::Offline) return;
    transport->send_message(MsgType::RuleStateSync, to_msg(state));
}

bool SyncRules::wait_for_fam_skill(uint32_t timeout_ms, MsgFamSkillSync& out) {
    std::unique_lock<std::mutex> lock(rx_mtx_);
    if (rx_fam_skills_.empty()) {
        rx_cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                        [&]() { return !rx_fam_skills_.empty(); });
    }
    if (rx_fam_skills_.empty()) return false;
    out = rx_fam_skills_.front();
    rx_fam_skills_.pop_front();
    return true;
}

void SyncRules::broadcast_rule_state(void* main_game_sub) {
    if (is_remote_apply_active()) return;
    void* sub = main_game_sub ? main_game_sub : last_main_game_sub_.load();
    if (!valid_obj(sub)) return;
    last_main_game_sub_.store(sub);
    send_rule_state(capture_rule_state(sub));
}

void* SyncRules::on_select_fam_skill(void* main_game_sub, FnSelectFamSkill original) {
    if (main_game_sub) last_main_game_sub_.store(main_game_sub);
    if (is_remote_apply_active()) {
        void* local = original ? original(main_game_sub) : nullptr;
        const int32_t id = read_skill_id(local);
        if (id != 0) GameContext::instance().cache_fam_skill(id, local);
        return local;
    }

    ISyncTransport* transport = transport_.load();
    const bool connected = transport && transport->is_connected();
    const Role role = connected ? transport->role() : Role::Offline;

    if (connected && role == Role::Client) {
        MsgFamSkillSync rx{};
        if (wait_for_fam_skill(timeout_ms_.load(), rx) && rx.fam_skill_id != 0) {
            void* synced = GameContext::instance().find_fam_skill(rx.fam_skill_id);
            if (synced) {
                if (valid_obj(main_game_sub)) {
                    RemoteApplyGuard guard;
                    ue::write_mem<void*>(main_game_sub,
                                         ue::off::MGS_LastSuggestedFamSkill, synced);
                }
                is_reroll_.store(false);
                reroll_cost_paid_.store(0);
                return synced;
            }
        }
        void* local = original ? original(main_game_sub) : nullptr;
        const int32_t local_id = read_skill_id(local);
        if (local_id != 0) GameContext::instance().cache_fam_skill(local_id, local);
        return local;
    }

    void* chosen = original ? original(main_game_sub) : nullptr;
    const int32_t skill_id = read_skill_id(chosen);
    if (skill_id != 0) GameContext::instance().cache_fam_skill(skill_id, chosen);
    if (!connected || role == Role::Offline) return chosen;

    is_reroll_.store(false);
    reroll_cost_paid_.store(0);
    const int32_t turn = valid_obj(main_game_sub)
                             ? ue::read_mem<int32_t>(main_game_sub, ue::off::MGS_CurrentTurn)
                             : 0;
    MsgFamSkillSync out{};
    out.turn = turn;
    out.fam_skill_id = skill_id;
    transport->send_message(MsgType::FamSkillSync, out);

    RuleState state = capture_rule_state(main_game_sub);
    if (skill_id != 0) state.last_suggested_id = skill_id;
    send_rule_state(state);
    return chosen;
}

void SyncRules::on_add_rule_gauge(void* main_game_sub, void* stack, void* result,
                                  FnExecAddRuleGauge original) {
    if (original) original(main_game_sub, stack, result);
    if (main_game_sub) last_main_game_sub_.store(main_game_sub);
    if (is_remote_apply_active()) return;
    void* sub = main_game_sub ? main_game_sub : last_main_game_sub_.load();
    if (!valid_obj(sub)) return;
    is_reroll_.store(false);
    reroll_cost_paid_.store(0);
    send_rule_state(capture_rule_state(sub));
}

void SyncRules::on_reset_rule_gauge(void* main_game_sub, FnResetRuleGauge original) {
    if (original) original(main_game_sub);
    if (main_game_sub) last_main_game_sub_.store(main_game_sub);
    if (is_remote_apply_active()) return;
    void* sub = main_game_sub ? main_game_sub : last_main_game_sub_.load();
    if (!valid_obj(sub)) return;
    is_reroll_.store(false);
    reroll_cost_paid_.store(0);
    send_rule_state(capture_rule_state(sub));
}

void SyncRules::on_apply_fam_skill_combo(void* main_game_sub, void* primary, void* partner,
                                         FnApplyFamSkillCombo original) {
    if (original) original(main_game_sub, primary, partner);
    if (main_game_sub) last_main_game_sub_.store(main_game_sub);
    if (is_remote_apply_active()) return;
    void* sub = main_game_sub ? main_game_sub : last_main_game_sub_.load();
    if (!valid_obj(sub)) return;
    is_reroll_.store(false);
    reroll_cost_paid_.store(0);
    RuleState state = capture_rule_state(sub);
    const int32_t primary_id = read_skill_id(primary);
    if (primary_id != 0) state.primary_id = primary_id;
    const int32_t partner_id = read_skill_id(partner);
    if (partner_id != 0) state.partner_id = partner_id;
    send_rule_state(state);
}

void SyncRules::notify_reroll(int32_t cost_paid, void* main_game_sub) {
    void* sub = main_game_sub ? main_game_sub : last_main_game_sub_.load();
    if (!sub) sub = GameContext::instance().main_game_sub();
    if (sub) last_main_game_sub_.store(sub);
    is_reroll_.store(true);
    reroll_cost_paid_.store(cost_paid);
    if (is_remote_apply_active() || !valid_obj(sub)) return;
    send_rule_state(capture_rule_state(sub));
}

} // namespace pgmp
