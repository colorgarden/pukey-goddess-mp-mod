#pragma once

#include "sync_state.hpp"
#include "sync_transport.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>

namespace pgmp {

class SyncRules {
public:
    using FnSelectFamSkill = void* (*)(void* main_game_sub);
    using FnExecAddRuleGauge = void (*)(void* main_game_sub, void* stack, void* result);
    using FnResetRuleGauge = void (*)(void* main_game_sub);
    using FnApplyFamSkillCombo = void (*)(void* main_game_sub, void* primary, void* partner);

    SyncRules() = default;
    explicit SyncRules(ISyncTransport* transport);

    void set_transport(ISyncTransport* transport);
    void set_timeout_ms(uint32_t timeout_ms);

    RuleState capture_rule_state(void* main_game_sub) const;
    void apply_rule_state(void* main_game_sub, const RuleState& state);
    bool handle_packet(const DecodedPacket& pkt, CanonicalMatchState& canonical);

    void* on_select_fam_skill(void* main_game_sub, FnSelectFamSkill original);
    void on_add_rule_gauge(void* main_game_sub, void* stack, void* result,
                           FnExecAddRuleGauge original);
    void on_reset_rule_gauge(void* main_game_sub, FnResetRuleGauge original);
    void on_apply_fam_skill_combo(void* main_game_sub, void* primary, void* partner,
                                  FnApplyFamSkillCombo original);
    void notify_reroll(int32_t cost_paid, void* main_game_sub = nullptr);
    void broadcast_rule_state(void* main_game_sub);

private:
    void send_rule_state(const RuleState& state);
    bool wait_for_fam_skill(uint32_t timeout_ms, MsgFamSkillSync& out);

    std::atomic<ISyncTransport*> transport_{nullptr};
    std::atomic<uint32_t> timeout_ms_{3000};
    mutable std::atomic<void*> last_main_game_sub_{nullptr};
    std::atomic<int32_t> gauge_max_{0};
    std::atomic<int32_t> partner_id_{0};
    std::atomic<int32_t> reroll_cost_paid_{0};
    std::atomic<bool> is_reroll_{false};

    std::mutex rx_mtx_;
    std::condition_variable rx_cv_;
    std::deque<MsgFamSkillSync> rx_fam_skills_;
};

} // namespace pgmp
