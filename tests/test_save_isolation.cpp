#include "../src/save_isolation.hpp"
#include "test_support.hpp"

#include <cstdio>
#include <cstring>

using namespace pgmp;

namespace {

struct CallLog {
    int async_calls = 0;
    int delete_calls = 0;
    int skill_calls = 0;
    bool async_return = false;
    bool delete_return = false;
    void* self = nullptr;
    void* a2 = nullptr;
    void* a3 = nullptr;
    void* a4 = nullptr;
};

CallLog g_log{};

void reset_log() {
    g_log = CallLog{};
}

bool fake_async_save(void* self, void* a2, void* a3, void* a4) {
    ++g_log.async_calls;
    g_log.self = self;
    g_log.a2 = a2;
    g_log.a3 = a3;
    g_log.a4 = a4;
    return g_log.async_return;
}

bool fake_delete_save(void* self, void* a2, void* a3, void* a4) {
    ++g_log.delete_calls;
    g_log.self = self;
    g_log.a2 = a2;
    g_log.a3 = a3;
    g_log.a4 = a4;
    return g_log.delete_return;
}

void fake_save_skill(void* self, void* a2, void* a3, void* a4) {
    ++g_log.skill_calls;
    g_log.self = self;
    g_log.a2 = a2;
    g_log.a3 = a3;
    g_log.a4 = a4;
}

void set_context_mode(bool mp_active) {
    GameContext& ctx = GameContext::instance();
    ctx.set_test_mode(true);
    ctx.set_live_pointers(nullptr, nullptr, nullptr, nullptr);
    ctx.set_save_guard_active(mp_active);
    ctx.set_net_status(mp_active ? "connected" : "offline");
    ctx.refresh_snapshot();
}

void test_achievement_patch() {
    alignas(16) uint8_t code[8] = {0xE9, 0xFB, 0xF6, 0x6E, 0xFF, 0xCC, 0xCC, 0xCC};
    uint8_t backup[8];
    std::memcpy(backup, code, sizeof(code));

    PGMP_ASSERT(!apply_achievement_patch(nullptr, true));
    PGMP_ASSERT(!apply_achievement_patch(nullptr, false));

    PGMP_ASSERT(!apply_achievement_patch(code, false));
    PGMP_ASSERT(std::memcmp(code, backup, sizeof(code)) == 0);

    PGMP_ASSERT(apply_achievement_patch(code, true));
    PGMP_ASSERT_EQ(code[0], uint8_t{0xB0});
    PGMP_ASSERT_EQ(code[1], uint8_t{0x01});
    PGMP_ASSERT_EQ(code[2], uint8_t{0xC3});
    PGMP_ASSERT_EQ(code[3], uint8_t{0x90});
    PGMP_ASSERT_EQ(code[4], uint8_t{0x90});
    PGMP_ASSERT(code[5] == backup[5] && code[7] == backup[7]);

    PGMP_ASSERT(!apply_achievement_patch(code, true));
    PGMP_ASSERT_EQ(code[0], uint8_t{0xB0});

    PGMP_ASSERT(apply_achievement_patch(code, false));
    PGMP_ASSERT(std::memcmp(code, backup, sizeof(code)) == 0);

    PGMP_ASSERT(!apply_achievement_patch(code, false));

    alignas(16) uint8_t wrong_enable[5] = {0x32, 0xC0, 0xC3, 0x90, 0x90};
    PGMP_ASSERT(!apply_achievement_patch(wrong_enable, true));
    PGMP_ASSERT_EQ(wrong_enable[0], uint8_t{0x32});

    alignas(16) uint8_t wrong_disable[5] = {0xB0, 0x00, 0xC3, 0x90, 0x90};
    PGMP_ASSERT(!apply_achievement_patch(wrong_disable, false));
    PGMP_ASSERT_EQ(wrong_disable[1], uint8_t{0x00});

    const uint8_t orig_call[5] = {0xE8, 0x1E, 0x49, 0x6A, 0xFF};
    alignas(16) uint8_t call_buf[8] = {0xE8, 0x1E, 0x49, 0x6A, 0xFF, 0x84, 0xC0, 0x75};
    PGMP_ASSERT(!apply_achievement_callsite_patch(nullptr, orig_call, true));
    PGMP_ASSERT(!apply_achievement_callsite_patch(call_buf, nullptr, true));
    PGMP_ASSERT(!apply_achievement_callsite_patch(call_buf, orig_call, false));
    PGMP_ASSERT(apply_achievement_callsite_patch(call_buf, orig_call, true));
    PGMP_ASSERT_EQ(call_buf[0], uint8_t{0xB8});
    PGMP_ASSERT_EQ(call_buf[1], uint8_t{0x01});
    PGMP_ASSERT_EQ(call_buf[2], uint8_t{0x00});
    PGMP_ASSERT_EQ(call_buf[3], uint8_t{0x00});
    PGMP_ASSERT_EQ(call_buf[4], uint8_t{0x00});
    PGMP_ASSERT_EQ(call_buf[5], uint8_t{0x84});
    PGMP_ASSERT(!apply_achievement_callsite_patch(call_buf, orig_call, true));
    PGMP_ASSERT(apply_achievement_callsite_patch(call_buf, orig_call, false));
    PGMP_ASSERT(std::memcmp(call_buf, orig_call, 5) == 0);
    PGMP_ASSERT(!apply_all_achievement_patches(0, true));
    PGMP_ASSERT(ue::rva::Achievement_IsDisabled != 0x04480680u);
}

void test_defaults_and_settings() {
    SaveIsolation isolation;
    PGMP_ASSERT(isolation.mode() == SaveIsolationMode::Redirect);
    PGMP_ASSERT(isolation.mp_save_folder() == L"SaveGames_MP");
    PGMP_ASSERT_EQ(isolation.redirected_file_op_count(), uint64_t{0});

    isolation.set_mode(SaveIsolationMode::Block);
    PGMP_ASSERT(isolation.mode() == SaveIsolationMode::Block);
    isolation.set_mp_save_folder(L"Custom_MP");
    PGMP_ASSERT(isolation.mp_save_folder() == L"Custom_MP");
    isolation.set_mp_save_folder(L"");
    PGMP_ASSERT(isolation.mp_save_folder() == L"SaveGames_MP");
    isolation.set_mode(SaveIsolationMode::Redirect);
    PGMP_ASSERT(isolation.mode() == SaveIsolationMode::Redirect);
}

void test_ue_hooks_pass_through_in_redirect_mp() {
    set_context_mode(true);
    SaveIsolation isolation;
    PGMP_ASSERT(isolation.mode() == SaveIsolationMode::Redirect);

    int self = 0;
    int arg2 = 0;
    int arg3 = 0;
    int arg4 = 0;
    reset_log();

    g_log.async_return = true;
    PGMP_ASSERT(isolation.on_async_save_internal(&self, &fake_async_save, &arg2, &arg3, &arg4));
    PGMP_ASSERT_EQ(g_log.async_calls, 1);
    PGMP_ASSERT(g_log.self == &self && g_log.a2 == &arg2 &&
                 g_log.a3 == &arg3 && g_log.a4 == &arg4);

    g_log.delete_return = true;
    PGMP_ASSERT(isolation.on_delete_save_data(&self, &fake_delete_save, &arg2, &arg3, &arg4));
    PGMP_ASSERT_EQ(g_log.delete_calls, 1);

    isolation.on_save_skill_to_save(&self, &fake_save_skill, &arg2, &arg3, &arg4);
    PGMP_ASSERT_EQ(g_log.skill_calls, 1);
    PGMP_ASSERT_EQ(isolation.blocked_save_count(), uint64_t{0});
    PGMP_ASSERT_EQ(isolation.blocked_file_write_count(), uint64_t{0});

    PGMP_ASSERT(!isolation.on_async_save_internal(&self, nullptr));
    PGMP_ASSERT(!isolation.on_delete_save_data(&self, nullptr));
    isolation.on_save_skill_to_save(&self, nullptr);
    PGMP_ASSERT_EQ(isolation.blocked_save_count(), uint64_t{0});
    PGMP_ASSERT_EQ(g_log.async_calls, 1);
    PGMP_ASSERT_EQ(g_log.delete_calls, 1);
    PGMP_ASSERT_EQ(g_log.skill_calls, 1);

    set_context_mode(false);
    g_log.async_return = false;
    PGMP_ASSERT(!isolation.on_async_save_internal(&self, &fake_async_save));
    PGMP_ASSERT_EQ(g_log.async_calls, 2);
    PGMP_ASSERT_EQ(isolation.blocked_save_count(), uint64_t{0});
}

void test_active_protection_marks_mp_active() {
    SaveIsolation isolation;
    isolation.set_mode(SaveIsolationMode::Block);
    set_context_mode(false);
    PGMP_ASSERT(isolation.enable_protection(0));
    PGMP_ASSERT(isolation.is_protection_active());

    int self = 0;
    reset_log();
    g_log.async_return = false;
    PGMP_ASSERT(isolation.on_async_save_internal(&self, &fake_async_save));
    PGMP_ASSERT_EQ(g_log.async_calls, 0);
    PGMP_ASSERT_EQ(isolation.blocked_save_count(), uint64_t{1});

    isolation.disable_protection(0);
    set_context_mode(false);
    reset_log();
    g_log.async_return = true;
    PGMP_ASSERT(isolation.on_async_save_internal(&self, &fake_async_save));
    PGMP_ASSERT_EQ(g_log.async_calls, 1);
    PGMP_ASSERT_EQ(isolation.blocked_save_count(), uint64_t{1});
}

void test_ue_hooks_bypass_in_mp_and_passthrough_offline() {
    set_context_mode(true);
    SaveIsolation isolation;
    isolation.set_mode(SaveIsolationMode::Block);
    int self = 0;
    int arg2 = 0;
    int arg3 = 0;
    int arg4 = 0;
    reset_log();

    g_log.async_return = false;
    PGMP_ASSERT(isolation.on_async_save_internal(&self, &fake_async_save, &arg2, &arg3, &arg4));
    PGMP_ASSERT_EQ(g_log.async_calls, 0);
    PGMP_ASSERT_EQ(isolation.blocked_save_count(), uint64_t{1});

    g_log.delete_return = true;
    PGMP_ASSERT(!isolation.on_delete_save_data(&self, &fake_delete_save, &arg2, &arg3, &arg4));
    PGMP_ASSERT_EQ(g_log.delete_calls, 0);
    PGMP_ASSERT_EQ(isolation.blocked_save_count(), uint64_t{2});

    isolation.on_save_skill_to_save(&self, &fake_save_skill, &arg2, &arg3, &arg4);
    PGMP_ASSERT_EQ(g_log.skill_calls, 0);
    PGMP_ASSERT_EQ(isolation.blocked_save_count(), uint64_t{3});
    PGMP_ASSERT_EQ(isolation.blocked_file_write_count(), uint64_t{0});

    PGMP_ASSERT(isolation.on_async_save_internal(&self, nullptr));
    PGMP_ASSERT(!isolation.on_delete_save_data(&self, nullptr));
    isolation.on_save_skill_to_save(&self, nullptr);
    PGMP_ASSERT_EQ(isolation.blocked_save_count(), uint64_t{6});

    set_context_mode(false);
    reset_log();
    g_log.async_return = true;
    PGMP_ASSERT(isolation.on_async_save_internal(&self, &fake_async_save, &arg2, &arg3, &arg4));
    PGMP_ASSERT_EQ(g_log.async_calls, 1);
    PGMP_ASSERT(g_log.self == &self && g_log.a2 == &arg2 &&
                 g_log.a3 == &arg3 && g_log.a4 == &arg4);

    g_log.delete_return = true;
    PGMP_ASSERT(isolation.on_delete_save_data(&self, &fake_delete_save, &arg2, &arg3, &arg4));
    PGMP_ASSERT_EQ(g_log.delete_calls, 1);
    PGMP_ASSERT(g_log.self == &self && g_log.a2 == &arg2);

    g_log.async_return = false;
    PGMP_ASSERT(!isolation.on_async_save_internal(&self, &fake_async_save));
    PGMP_ASSERT_EQ(g_log.async_calls, 2);

    isolation.on_save_skill_to_save(&self, &fake_save_skill, &arg2, &arg3, &arg4);
    PGMP_ASSERT_EQ(g_log.skill_calls, 1);
    PGMP_ASSERT(g_log.self == &self && g_log.a4 == &arg4);
    PGMP_ASSERT_EQ(isolation.blocked_save_count(), uint64_t{6});

    PGMP_ASSERT(!isolation.on_async_save_internal(&self, nullptr));
    PGMP_ASSERT(!isolation.on_delete_save_data(&self, nullptr));
    isolation.on_save_skill_to_save(&self, nullptr);
    PGMP_ASSERT_EQ(isolation.blocked_save_count(), uint64_t{6});

    set_context_mode(true);
    isolation.on_save_skill_to_save(&self, &fake_save_skill);
    PGMP_ASSERT_EQ(isolation.blocked_save_count(), uint64_t{7});
    set_context_mode(false);
}

void test_protection_lifecycle_and_sandbox_accessor() {
    SaveIsolation isolation;
    PGMP_ASSERT(!isolation.is_protection_active());
    PGMP_ASSERT_EQ(isolation.blocked_save_count(), uint64_t{0});
    PGMP_ASSERT_EQ(isolation.blocked_file_write_count(), uint64_t{0});

    SaveSandbox& sandbox = isolation.sandbox();
    const SaveIsolation& const_isolation = isolation;
    PGMP_ASSERT(&const_isolation.sandbox() == &sandbox);
    PGMP_ASSERT(!sandbox.has_snapshot());

    PGMP_ASSERT(isolation.enable_early_iat_redirect(0));
    PGMP_ASSERT(isolation.is_iat_firewall_active());
    PGMP_ASSERT(isolation.is_protection_active());
    PGMP_ASSERT(isolation.enable_protection(0));
    PGMP_ASSERT(isolation.is_protection_active());
    PGMP_ASSERT(isolation.enable_protection(0));
    PGMP_ASSERT(isolation.is_protection_active());

    isolation.disable_protection(0);
    PGMP_ASSERT(!isolation.is_protection_active());
    PGMP_ASSERT(!isolation.is_iat_firewall_active());
    isolation.disable_protection(0);
    PGMP_ASSERT(!isolation.is_protection_active());

    {
        SaveIsolation scoped;
        PGMP_ASSERT(scoped.enable_protection(0));
        PGMP_ASSERT(scoped.is_protection_active());
    }
    PGMP_ASSERT(!SaveIsolation::instance().is_protection_active());
}

} // namespace

void run_save_isolation_tests() {
    test_achievement_patch();
    test_defaults_and_settings();
    test_ue_hooks_pass_through_in_redirect_mp();
    test_active_protection_marks_mp_active();
    test_ue_hooks_bypass_in_mp_and_passthrough_offline();
    test_protection_lifecycle_and_sandbox_accessor();
    set_context_mode(false);
    std::printf("[PASS] save isolation tests\n");
}
