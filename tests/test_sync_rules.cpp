#include "../src/sync_rules.hpp"

#include "../src/game_context.hpp"
#include "../src/remote_apply_guard.hpp"
#include "test_support.hpp"

#include <chrono>
#include <cstring>
#include <vector>

using namespace pgmp;

namespace {

constexpr size_t kMainGameSize = 0x800u;

struct SentPacket {
    MsgType type{};
    std::vector<uint8_t> payload;
};

class FakeTransport : public ISyncTransport {
public:
    bool send_raw(MsgType type, const void* payload, uint32_t len) override {
        if (is_remote_apply_active()) sent_under_guard = true;
        SentPacket pkt;
        pkt.type = type;
        if (len > 0 && payload != nullptr) {
            const auto* bytes = static_cast<const uint8_t*>(payload);
            pkt.payload.assign(bytes, bytes + len);
        }
        sent.push_back(std::move(pkt));
        return true;
    }

    bool is_connected() const override { return connected; }
    Role role() const override { return role_; }
    uint32_t session_seed() const override { return 0x1234u; }

    bool connected = true;
    Role role_ = Role::Host;
    bool sent_under_guard = false;
    std::vector<SentPacket> sent;
};

struct TestGame {
    std::vector<uint8_t> mem = std::vector<uint8_t>(kMainGameSize, 0);
    std::vector<void*> active_storage = std::vector<void*>(8, nullptr);

    TestGame() {
        ue::TArray<void*> arr{};
        arr.Data = active_storage.data();
        arr.Num = 0;
        arr.Max = static_cast<int32_t>(active_storage.size());
        put(ue::off::MGS_CurrentFamSkills, arr);
    }

    template <typename T>
    void put(uintptr_t offset, const T& value) {
        std::memcpy(mem.data() + offset, &value, sizeof(T));
    }

    template <typename T>
    T get(uintptr_t offset) const {
        T value{};
        std::memcpy(&value, mem.data() + offset, sizeof(T));
        return value;
    }

    void* ptr() { return mem.data(); }
};

std::vector<uint8_t> make_asset(int32_t id) {
    std::vector<uint8_t> buf(0x400u, 0);
    ue::write_mem<int32_t>(buf.data(), ue::off::SkillData_SkillItemID, id);
    return buf;
}

void reset_context() {
    auto& ctx = GameContext::instance();
    ctx.set_test_mode(true);
    ctx.clear_asset_caches();
    ctx.set_live_pointers(nullptr, nullptr, nullptr, nullptr);
    ctx.set_fam_rule_gauge_max(0);
    ctx.refresh_snapshot();
}

template <typename T>
T decode(const SentPacket& pkt) {
    T msg{};
    PGMP_ASSERT(decode_payload(pkt.payload.data(), pkt.payload.size(), msg));
    return msg;
}

DecodedPacket to_packet(const SentPacket& sent, uint32_t seq = 1) {
    DecodedPacket pkt{};
    pkt.type = sent.type;
    pkt.seq = seq;
    pkt.payload = sent.payload;
    return pkt;
}

DecodedPacket fam_skill_packet(int32_t skill_id, int32_t turn, uint32_t seq = 1) {
    MsgFamSkillSync msg{};
    msg.turn = turn;
    msg.fam_skill_id = skill_id;
    DecodedPacket pkt{};
    pkt.type = MsgType::FamSkillSync;
    pkt.seq = seq;
    pkt.payload = encode_payload(msg);
    return pkt;
}

void* g_next_skill = nullptr;
int g_select_calls = 0;

void* fake_select_original(void*) {
    ++g_select_calls;
    return g_next_skill;
}

void fake_add_gauge(void* sub, void*, void*) {
    const int32_t gauge = ue::read_mem<int32_t>(sub, ue::off::MGS_FamRuleGauge);
    ue::write_mem<int32_t>(sub, ue::off::MGS_FamRuleGauge, gauge + 1);
}

void fake_reset_gauge(void* sub) {
    ue::write_mem<int32_t>(sub, ue::off::MGS_FamRuleGauge, 0);
}

void fake_combo_apply(void* sub, void* primary, void* partner) {
    ue::write_mem<void*>(sub, ue::off::MGS_CurrentFamSkill, primary);
    ue::write_mem<void*>(sub, ue::off::MGS_LastSuggestedFamSkill, primary);
    ue::write_mem<void*>(sub, ue::off::MGS_LastSuggestedFamSkillPartner, partner);
    auto arr = ue::read_mem<ue::TArray<void*>>(sub, ue::off::MGS_CurrentFamSkills);
    if (arr.Data && arr.Max >= 2) {
        arr.Data[0] = primary;
        arr.Data[1] = partner;
        arr.Num = 2;
        ue::write_mem<ue::TArray<void*>>(sub, ue::off::MGS_CurrentFamSkills, arr);
    }
}

void fake_combo_noop(void*, void*, void*) {}

void test_gauge_add_reset_sync() {
    reset_context();
    TestGame game;
    game.put<int32_t>(ue::off::MGS_CurrentTurn, 3);
    game.put<int32_t>(ue::off::MGS_FamRuleGauge, 2);
    FakeTransport transport;
    transport.role_ = Role::Host;
    SyncRules rules(&transport);

    rules.on_add_rule_gauge(game.ptr(), nullptr, nullptr, fake_add_gauge);
    PGMP_ASSERT_EQ(game.get<int32_t>(ue::off::MGS_FamRuleGauge), 3);
    PGMP_ASSERT_EQ(transport.sent.size(), 1u);
    PGMP_ASSERT(transport.sent[0].type == MsgType::RuleStateSync);
    const MsgRuleStateSync added = decode<MsgRuleStateSync>(transport.sent[0]);
    PGMP_ASSERT_EQ(added.turn, 3);
    PGMP_ASSERT_EQ(added.gauge, 3);
    PGMP_ASSERT_EQ(added.is_reroll, 0u);

    CanonicalMatchState canonical{};
    PGMP_ASSERT(rules.handle_packet(to_packet(transport.sent[0]), canonical));
    PGMP_ASSERT_EQ(canonical.rule.gauge, 3);

    transport.sent.clear();
    rules.on_reset_rule_gauge(game.ptr(), fake_reset_gauge);
    PGMP_ASSERT_EQ(game.get<int32_t>(ue::off::MGS_FamRuleGauge), 0);
    PGMP_ASSERT_EQ(transport.sent.size(), 1u);
    const MsgRuleStateSync reset = decode<MsgRuleStateSync>(transport.sent[0]);
    PGMP_ASSERT_EQ(reset.gauge, 0);
    PGMP_ASSERT_EQ(reset.is_reroll, 0u);
    PGMP_ASSERT(rules.handle_packet(to_packet(transport.sent[0]), canonical));
    PGMP_ASSERT_EQ(canonical.rule.gauge, 0);

    FakeTransport offline;
    offline.connected = false;
    SyncRules offline_rules(&offline);
    offline_rules.on_add_rule_gauge(game.ptr(), nullptr, nullptr, fake_add_gauge);
    PGMP_ASSERT(offline.sent.empty());
}

void test_combo_primary_partner_sync() {
    reset_context();
    auto primary = make_asset(101);
    auto partner = make_asset(202);
    GameContext::instance().cache_fam_skill(101, primary.data());
    GameContext::instance().cache_fam_skill(202, partner.data());

    TestGame host_game;
    host_game.put<int32_t>(ue::off::MGS_CurrentTurn, 5);
    host_game.put<int32_t>(ue::off::MGS_FamRuleGauge, 4);
    FakeTransport host_transport;
    host_transport.role_ = Role::Host;
    SyncRules host_rules(&host_transport);

    host_rules.on_apply_fam_skill_combo(host_game.ptr(),
                                        primary.data(),
                                        partner.data(),
                                        fake_combo_apply);
    PGMP_ASSERT_EQ(host_transport.sent.size(), 1u);
    PGMP_ASSERT(host_transport.sent[0].type == MsgType::RuleStateSync);
    const MsgRuleStateSync msg = decode<MsgRuleStateSync>(host_transport.sent[0]);
    PGMP_ASSERT_EQ(msg.primary_id, 101);
    PGMP_ASSERT_EQ(msg.partner_id, 202);
    PGMP_ASSERT_EQ(msg.last_suggested_partner_id, 202);
    PGMP_ASSERT((msg.active_skill_ids == std::vector<int32_t>{101, 202}));

    TestGame client_game;
    client_game.put<int32_t>(ue::off::MGS_CurrentTurn, 5);
    GameContext::instance().set_main_game_sub(client_game.ptr());
    FakeTransport client_transport;
    client_transport.role_ = Role::Client;
    SyncRules client_rules(&client_transport);
    CanonicalMatchState canonical{};
    PGMP_ASSERT(client_rules.handle_packet(to_packet(host_transport.sent[0]), canonical));
    PGMP_ASSERT(client_game.get<void*>(ue::off::MGS_CurrentFamSkill) == primary.data());
    PGMP_ASSERT(client_game.get<void*>(ue::off::MGS_LastSuggestedFamSkillPartner) == partner.data());
    PGMP_ASSERT_EQ(client_game.get<int32_t>(ue::off::MGS_FamRuleGauge), 4);

    const auto arr = client_game.get<ue::TArray<void*>>(ue::off::MGS_CurrentFamSkills);
    PGMP_ASSERT_EQ(arr.Num, 2);
    PGMP_ASSERT(arr.Data[0] == primary.data());
    PGMP_ASSERT(arr.Data[1] == partner.data());

    const RuleState captured = client_rules.capture_rule_state(client_game.ptr());
    PGMP_ASSERT_EQ(captured.primary_id, 101);
    PGMP_ASSERT_EQ(captured.partner_id, 202);
    PGMP_ASSERT((captured.active_skill_ids == std::vector<int32_t>{101, 202}));
    PGMP_ASSERT(client_transport.sent.empty());
}

void test_host_random_skill_authority_and_timeout() {
    reset_context();
    TestGame host_game;
    host_game.put<int32_t>(ue::off::MGS_CurrentTurn, 4);
    host_game.put<int32_t>(ue::off::MGS_FamRuleGauge, 5);
    auto host_skill = make_asset(555);
    FakeTransport host_transport;
    host_transport.role_ = Role::Host;
    SyncRules host_rules(&host_transport);

    g_next_skill = host_skill.data();
    g_select_calls = 0;
    void* chosen = host_rules.on_select_fam_skill(host_game.ptr(), fake_select_original);
    PGMP_ASSERT(chosen == host_skill.data());
    PGMP_ASSERT_EQ(g_select_calls, 1);
    PGMP_ASSERT(GameContext::instance().find_fam_skill(555) == host_skill.data());
    PGMP_ASSERT_EQ(host_transport.sent.size(), 2u);
    PGMP_ASSERT(host_transport.sent[0].type == MsgType::FamSkillSync);
    const MsgFamSkillSync fam = decode<MsgFamSkillSync>(host_transport.sent[0]);
    PGMP_ASSERT_EQ(fam.turn, 4);
    PGMP_ASSERT_EQ(fam.fam_skill_id, 555);
    PGMP_ASSERT(host_transport.sent[1].type == MsgType::RuleStateSync);
    const MsgRuleStateSync rule = decode<MsgRuleStateSync>(host_transport.sent[1]);
    PGMP_ASSERT_EQ(rule.last_suggested_id, 555);
    PGMP_ASSERT_EQ(rule.gauge, 5);

    TestGame client_game;
    client_game.put<int32_t>(ue::off::MGS_CurrentTurn, 4);
    FakeTransport client_transport;
    client_transport.role_ = Role::Client;
    SyncRules client_rules(&client_transport);
    client_rules.set_timeout_ms(50);
    CanonicalMatchState canonical{};
    PGMP_ASSERT(client_rules.handle_packet(to_packet(host_transport.sent[0]), canonical));
    PGMP_ASSERT_EQ(canonical.rule.last_suggested_id, 555);

    auto local_skill = make_asset(777);
    g_next_skill = local_skill.data();
    g_select_calls = 0;
    void* synced = client_rules.on_select_fam_skill(client_game.ptr(), fake_select_original);
    PGMP_ASSERT(synced == host_skill.data());
    PGMP_ASSERT_EQ(g_select_calls, 0);
    PGMP_ASSERT_EQ(client_rules.capture_rule_state(client_game.ptr()).last_suggested_id, 555);
    PGMP_ASSERT(client_transport.sent.empty());

    FakeTransport timeout_transport;
    timeout_transport.role_ = Role::Client;
    SyncRules timeout_rules(&timeout_transport);
    timeout_rules.set_timeout_ms(15);
    TestGame timeout_game;
    g_next_skill = local_skill.data();
    g_select_calls = 0;
    const auto start = std::chrono::steady_clock::now();
    void* fallback = timeout_rules.on_select_fam_skill(timeout_game.ptr(), fake_select_original);
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - start)
                             .count();
    PGMP_ASSERT(fallback == local_skill.data());
    PGMP_ASSERT_EQ(g_select_calls, 1);
    PGMP_ASSERT(elapsed >= 10);
    PGMP_ASSERT(elapsed < 1000);
    PGMP_ASSERT(timeout_transport.sent.empty());
    PGMP_ASSERT(GameContext::instance().find_fam_skill(777) == local_skill.data());

    PGMP_ASSERT(timeout_rules.handle_packet(fam_skill_packet(999, 4), canonical));
    g_select_calls = 0;
    void* missing_fallback = timeout_rules.on_select_fam_skill(timeout_game.ptr(),
                                                              fake_select_original);
    PGMP_ASSERT(missing_fallback == local_skill.data());
    PGMP_ASSERT_EQ(g_select_calls, 1);
}

void test_reroll_flag_and_cost_sync() {
    reset_context();
    TestGame game;
    game.put<int32_t>(ue::off::MGS_CurrentTurn, 6);
    game.put<int32_t>(ue::off::MGS_FamRuleGauge, 7);
    FakeTransport transport;
    transport.role_ = Role::Host;
    SyncRules rules(&transport);

    rules.notify_reroll(30, game.ptr());
    PGMP_ASSERT_EQ(transport.sent.size(), 1u);
    PGMP_ASSERT(transport.sent[0].type == MsgType::RuleStateSync);
    const MsgRuleStateSync msg = decode<MsgRuleStateSync>(transport.sent[0]);
    PGMP_ASSERT_EQ(msg.turn, 6);
    PGMP_ASSERT_EQ(msg.gauge, 7);
    PGMP_ASSERT_EQ(msg.is_reroll, 1u);
    PGMP_ASSERT_EQ(msg.reroll_cost_paid, 30);

    const RuleState captured = rules.capture_rule_state(game.ptr());
    PGMP_ASSERT(captured.is_reroll);
    PGMP_ASSERT_EQ(captured.reroll_cost_paid, 30);

    TestGame client_game;
    client_game.put<int32_t>(ue::off::MGS_CurrentTurn, 6);
    GameContext::instance().set_main_game_sub(client_game.ptr());
    FakeTransport client_transport;
    client_transport.role_ = Role::Client;
    SyncRules client_rules(&client_transport);
    CanonicalMatchState canonical{};
    PGMP_ASSERT(client_rules.handle_packet(to_packet(transport.sent[0]), canonical));
    PGMP_ASSERT(canonical.rule.is_reroll);
    PGMP_ASSERT_EQ(canonical.rule.reroll_cost_paid, 30);
    PGMP_ASSERT_EQ(client_game.get<int32_t>(ue::off::MGS_FamRuleGauge), 7);
    PGMP_ASSERT(!is_remote_apply_active());
    const RuleState client_captured = client_rules.capture_rule_state(client_game.ptr());
    PGMP_ASSERT(client_captured.is_reroll);
    PGMP_ASSERT_EQ(client_captured.reroll_cost_paid, 30);

    transport.sent.clear();
    rules.on_add_rule_gauge(game.ptr(), nullptr, nullptr, fake_add_gauge);
    PGMP_ASSERT_EQ(transport.sent.size(), 1u);
    const MsgRuleStateSync after = decode<MsgRuleStateSync>(transport.sent[0]);
    PGMP_ASSERT_EQ(after.is_reroll, 0u);
    PGMP_ASSERT_EQ(after.reroll_cost_paid, 0);
}

void test_full_rule_state_snapshot_reconciliation() {
    reset_context();
    auto asset_primary = make_asset(1001);
    auto asset_partner = make_asset(1002);
    auto asset_suggested = make_asset(1003);
    auto asset_suggested_partner = make_asset(1004);
    GameContext::instance().cache_fam_skill(1001, asset_primary.data());
    GameContext::instance().cache_fam_skill(1002, asset_partner.data());
    GameContext::instance().cache_fam_skill(1003, asset_suggested.data());
    GameContext::instance().cache_fam_skill(1004, asset_suggested_partner.data());

    RuleState state{};
    state.turn = 9;
    state.gauge = 6;
    state.gauge_max = 10;
    state.primary_id = 1001;
    state.partner_id = 1002;
    state.last_suggested_id = 1003;
    state.last_suggested_partner_id = 1004;
    state.reroll_cost_paid = 45;
    state.is_reroll = true;
    state.active_skill_ids = {1001, 1002, 1003};

    MsgRuleStateSync msg{};
    msg.turn = state.turn;
    msg.gauge = state.gauge;
    msg.gauge_max = state.gauge_max;
    msg.primary_id = state.primary_id;
    msg.partner_id = state.partner_id;
    msg.last_suggested_id = state.last_suggested_id;
    msg.last_suggested_partner_id = state.last_suggested_partner_id;
    msg.reroll_cost_paid = state.reroll_cost_paid;
    msg.is_reroll = 1;
    msg.active_skill_ids = state.active_skill_ids;

    DecodedPacket pkt{};
    pkt.type = MsgType::RuleStateSync;
    pkt.seq = 7;
    pkt.payload = encode_payload(msg);

    TestGame client_game;
    client_game.put<int32_t>(ue::off::MGS_CurrentTurn, 9);
    GameContext::instance().set_main_game_sub(client_game.ptr());
    FakeTransport transport;
    transport.role_ = Role::Client;
    SyncRules rules(&transport);
    CanonicalMatchState canonical{};
    PGMP_ASSERT(rules.handle_packet(pkt, canonical));
    PGMP_ASSERT(canonical.rule == state);
    PGMP_ASSERT_EQ(client_game.get<int32_t>(ue::off::MGS_FamRuleGauge), 6);
    PGMP_ASSERT(client_game.get<void*>(ue::off::MGS_CurrentFamSkill) == asset_primary.data());
    PGMP_ASSERT(client_game.get<void*>(ue::off::MGS_LastSuggestedFamSkill) ==
                asset_suggested.data());
    PGMP_ASSERT(client_game.get<void*>(ue::off::MGS_LastSuggestedFamSkillPartner) ==
                asset_suggested_partner.data());
    const auto arr = client_game.get<ue::TArray<void*>>(ue::off::MGS_CurrentFamSkills);
    PGMP_ASSERT_EQ(arr.Num, 3);
    PGMP_ASSERT(arr.Data[0] == asset_primary.data());
    PGMP_ASSERT(arr.Data[1] == asset_partner.data());
    PGMP_ASSERT(arr.Data[2] == asset_suggested.data());

    const RuleState captured = rules.capture_rule_state(client_game.ptr());
    PGMP_ASSERT(captured == state);
    PGMP_ASSERT(transport.sent.empty());

    SyncRules direct;
    const RuleState raw = direct.capture_rule_state(client_game.ptr());
    PGMP_ASSERT_EQ(raw.turn, 9);
    PGMP_ASSERT_EQ(raw.gauge, 6);
    PGMP_ASSERT_EQ(raw.primary_id, 1001);
    PGMP_ASSERT_EQ(raw.partner_id, 1002);
    PGMP_ASSERT_EQ(raw.last_suggested_id, 1003);
    PGMP_ASSERT_EQ(raw.last_suggested_partner_id, 1004);
    PGMP_ASSERT((raw.active_skill_ids == state.active_skill_ids));

    DecodedPacket bad{};
    bad.type = MsgType::RuleStateSync;
    bad.payload = {1, 2, 3};
    PGMP_ASSERT(!rules.handle_packet(bad, canonical));
    DecodedPacket unknown{};
    unknown.type = MsgType::Chat;
    PGMP_ASSERT(!rules.handle_packet(unknown, canonical));
    reset_context();
}

void test_zero_echo_under_remote_apply_guard() {
    reset_context();
    TestGame game;
    game.put<int32_t>(ue::off::MGS_CurrentTurn, 2);
    game.put<int32_t>(ue::off::MGS_FamRuleGauge, 1);
    auto skill = make_asset(321);
    FakeTransport transport;
    transport.role_ = Role::Host;
    SyncRules rules(&transport);
    g_next_skill = skill.data();
    g_select_calls = 0;

    RuleState applied{};
    applied.turn = 2;
    applied.gauge = 3;
    applied.gauge_max = 5;
    applied.primary_id = 321;
    applied.active_skill_ids = {321};

    PGMP_ASSERT(!is_remote_apply_active());
    {
        RemoteApplyGuard guard;
        PGMP_ASSERT(is_remote_apply_active());
        rules.on_add_rule_gauge(game.ptr(), nullptr, nullptr, fake_add_gauge);
        rules.on_reset_rule_gauge(game.ptr(), fake_reset_gauge);
        rules.on_apply_fam_skill_combo(game.ptr(), skill.data(),
                                       nullptr, fake_combo_noop);
        void* chosen = rules.on_select_fam_skill(game.ptr(), fake_select_original);
        PGMP_ASSERT(chosen == skill.data());
        rules.notify_reroll(25, game.ptr());
        rules.broadcast_rule_state(game.ptr());
        rules.apply_rule_state(game.ptr(), applied);
        PGMP_ASSERT(transport.sent.empty());
    }
    PGMP_ASSERT(!is_remote_apply_active());
    PGMP_ASSERT_EQ(remote_apply_depth(), 0);
    PGMP_ASSERT(!transport.sent_under_guard);
    PGMP_ASSERT_EQ(g_select_calls, 1);

    rules.on_add_rule_gauge(game.ptr(), nullptr, nullptr, fake_add_gauge);
    PGMP_ASSERT_EQ(transport.sent.size(), 1u);
    transport.sent.clear();
    rules.broadcast_rule_state(game.ptr());
    PGMP_ASSERT_EQ(transport.sent.size(), 1u);
    PGMP_ASSERT(!transport.sent_under_guard);
}

} // namespace

void run_sync_rules_tests() {
    test_gauge_add_reset_sync();
    test_combo_primary_partner_sync();
    test_host_random_skill_authority_and_timeout();
    test_reroll_flag_and_cost_sync();
    test_full_rule_state_snapshot_reconciliation();
    test_zero_echo_under_remote_apply_guard();
    std::printf("[PASS] sync_rules tests\n");
}
