#pragma once

#include "game_context.hpp"
#include "hook.hpp"
#include "save_path.hpp"
#include "save_sandbox.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace pgmp {

struct AchievementCallsitePatch {
    const char* name;
    uintptr_t rva;
    uint8_t original[5];
};

inline constexpr std::array<AchievementCallsitePatch, 10> kAchievementCallsitePatches = {{
    {"Achievement_AddStat",           0x04DD9DF9u, {0xE8, 0x82, 0x68, 0x6A, 0xFF}},
    {"Achievement_CheckStatOuter",    0x04DDA366u, {0xE8, 0x15, 0x63, 0x6A, 0xFF}},
    {"Achievement_CheckStatUnlock",   0x04DDA468u, {0xE8, 0x13, 0x62, 0x6A, 0xFF}},
    {"Achievement_TickEnsureBackend", 0x04DDAC4Fu, {0xE8, 0x2C, 0x5A, 0x6A, 0xFF}},
    {"Achievement_TickFlush",         0x04DDAC60u, {0xE8, 0x1B, 0x5A, 0x6A, 0xFF}},
    {"Achievement_RecordStat1",       0x04DDAE5Fu, {0xE8, 0x1C, 0x58, 0x6A, 0xFF}},
    {"Achievement_RecordStat2",       0x04DDAECFu, {0xE8, 0xAC, 0x57, 0x6A, 0xFF}},
    {"Achievement_SetStatMax",        0x04DDB742u, {0xE8, 0x39, 0x4F, 0x6A, 0xFF}},
    {"Achievement_EnsureBackend",     0x04DDBBA9u, {0xE8, 0xD2, 0x4A, 0x6A, 0xFF}},
    {"Achievement_Unlock",            0x04DDBD5Du, {0xE8, 0x1E, 0x49, 0x6A, 0xFF}},
}};

bool apply_achievement_patch(uint8_t* addr, bool enable) noexcept;
bool apply_achievement_callsite_patch(uint8_t* addr, const uint8_t original[5], bool enable) noexcept;
bool apply_all_achievement_patches(uintptr_t module_base, bool enable) noexcept;

using SaveBoolCall = bool (*)(void*, void*, void*, void*);
using SaveVoidCall = void (*)(void*, void*, void*, void*);

class SaveIsolation {
public:
    SaveIsolation() = default;
    ~SaveIsolation();

    SaveIsolation(const SaveIsolation&) = delete;
    SaveIsolation& operator=(const SaveIsolation&) = delete;

    static SaveIsolation& instance();

    bool enable_early_iat_redirect(uintptr_t module_base);
    bool enable_protection(uintptr_t module_base);
    void disable_protection(uintptr_t module_base);

    bool is_protection_active() const;
    bool is_iat_firewall_active() const;
    uint64_t blocked_save_count() const;
    uint64_t blocked_file_write_count() const;
    uint64_t redirected_file_op_count() const;

    void set_mode(SaveIsolationMode mode);
    SaveIsolationMode mode() const;
    void set_mp_save_folder(std::wstring folder);
    std::wstring mp_save_folder() const;

    SaveSandbox& sandbox();
    const SaveSandbox& sandbox() const;

    bool on_async_save_internal(void* self, SaveBoolCall original,
                                void* a2 = nullptr, void* a3 = nullptr, void* a4 = nullptr);
    bool on_delete_save_data(void* self, SaveBoolCall original,
                             void* a2 = nullptr, void* a3 = nullptr, void* a4 = nullptr);
    void on_save_skill_to_save(void* self, SaveVoidCall original,
                               void* a2 = nullptr, void* a3 = nullptr, void* a4 = nullptr);

private:
    struct IatSlot {
        void** slot = nullptr;
        void* original = nullptr;
    };

    bool mp_active() const;

#ifdef _WIN32
    static bool ensure_directory_exists(SaveIsolation* iso, const std::wstring& dir);
    static bool detour_async_save_internal(void* self, void* a2, void* a3, void* a4);
    static bool detour_delete_save_data(void* self, void* a2, void* a3, void* a4);
    static void detour_save_skill_to_save(void* self, void* a2, void* a3, void* a4);
    static void* __stdcall create_file_w_detour(
        const wchar_t* file_name, uint32_t desired_access, uint32_t share_mode,
        void* security_attributes, uint32_t creation_disposition,
        uint32_t flags_and_attributes, void* template_file);
    static void* __stdcall create_file_2_detour(
        const wchar_t* file_name, uint32_t desired_access, uint32_t share_mode,
        uint32_t creation_disposition, void* extended_params);
    static int __stdcall delete_file_w_detour(const wchar_t* file_name);
    static int __stdcall move_file_w_detour(const wchar_t* existing_name,
                                            const wchar_t* new_name);
    static int __stdcall replace_file_w_detour(
        const wchar_t* replaced_name, const wchar_t* replacement_name,
        const wchar_t* backup_name, uint32_t flags, void* exclude, void* reserved);
    static uint32_t __stdcall get_file_attributes_w_detour(const wchar_t* file_name);
    static int __stdcall get_file_attributes_ex_w_detour(
        const wchar_t* file_name, int info_level, void* info);
    static void* __stdcall find_first_file_w_detour(const wchar_t* file_name,
                                                    void* find_data);
    static int __stdcall create_directory_w_detour(const wchar_t* path_name,
                                                   void* security_attributes);

    bool install_iat_firewall(uintptr_t module_base);
    void restore_iat_firewall();
#endif

    mutable std::mutex lifecycle_mtx_;
    mutable std::mutex settings_mtx_;
    std::atomic<bool> active_{false};
    std::atomic<bool> iat_installed_{false};
    std::atomic<bool> hooks_installed_{false};
    std::atomic<uint64_t> blocked_saves_{0};
    std::atomic<uint64_t> blocked_file_writes_{0};
    std::atomic<uint64_t> redirected_file_ops_{0};
    SaveIsolationMode mode_ = SaveIsolationMode::Redirect;
    std::wstring mp_save_folder_ = L"SaveGames_MP";
    uintptr_t module_base_ = 0;
    std::unique_ptr<HookRegistry> registry_;
    std::vector<IatSlot> iat_slots_;
    void* create_file_w_original_ = nullptr;
    void* create_file_2_original_ = nullptr;
    void* delete_file_w_original_ = nullptr;
    void* move_file_w_original_ = nullptr;
    void* replace_file_w_original_ = nullptr;
    void* get_file_attributes_w_original_ = nullptr;
    void* get_file_attributes_ex_w_original_ = nullptr;
    void* find_first_file_w_original_ = nullptr;
    void* create_directory_w_original_ = nullptr;
    SaveSandbox sandbox_;
};

} // namespace pgmp
