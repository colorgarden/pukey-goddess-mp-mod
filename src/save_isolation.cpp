// allow: SIZE_OK — cohesive isolation unit: achievement patch, UE save detours, and Win32 IAT redirect/firewall share lifecycle state.
#include "save_isolation.hpp"

#include <atomic>
#include <cstring>
#include <utility>

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #include <windows.h>
#endif

namespace pgmp {

namespace {

std::atomic<SaveIsolation*> g_active_isolation{nullptr};

constexpr uint8_t kAchievementOriginal[5] = {0xE9, 0xFB, 0xF6, 0x6E, 0xFF};
constexpr uint8_t kAchievementPatched[5] = {0xB0, 0x01, 0xC3, 0x90, 0x90};
constexpr uint8_t kAchievementCallPatched[5] = {0xB8, 0x01, 0x00, 0x00, 0x00};

bool write_code_bytes_5(uint8_t* addr, const uint8_t expected[5], const uint8_t desired[5]) noexcept {
    if (!addr || !expected || !desired) return false;
    if (std::memcmp(addr, expected, 5) != 0) return false;
#ifdef _WIN32
    DWORD old_prot = 0;
    if (!VirtualProtect(addr, 5, PAGE_EXECUTE_READWRITE, &old_prot)) {
        return false;
    }
    std::memcpy(addr, desired, 5);
    DWORD dummy = 0;
    VirtualProtect(addr, 5, old_prot, &dummy);
    FlushInstructionCache(GetCurrentProcess(), addr, 5);
#else
    std::memcpy(addr, desired, 5);
#endif
    return true;
}

#ifdef _WIN32

constexpr uint32_t kGenericWrite = 0x40000000u;
constexpr uint32_t kGenericAll = 0x10000000u;
constexpr uint32_t kFileWriteData = 0x00000002u;
constexpr uint32_t kFileAppendData = 0x00000004u;
constexpr uint32_t kDeleteAccess = 0x00010000u;
constexpr uint32_t kCreateNew = 1u;
constexpr uint32_t kCreateAlways = 2u;
constexpr uint32_t kOpenAlways = 4u;
constexpr uint32_t kTruncateExisting = 5u;
constexpr uint32_t kFileFlagDeleteOnClose = 0x04000000u;
constexpr uint32_t kOpenExisting = 3u;

char ascii_lower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

bool ascii_equals_ci(const char* a, const char* b) noexcept {
    if (!a || !b) return false;
    while (*a && *b) {
        if (ascii_lower(*a) != ascii_lower(*b)) return false;
        ++a;
        ++b;
    }
    return *a == *b;
}

bool ascii_prefix_ci(const char* s, const char* prefix) noexcept {
    if (!s || !prefix) return false;
    while (*prefix) {
        if (!*s || ascii_lower(*s) != ascii_lower(*prefix)) return false;
        ++s;
        ++prefix;
    }
    return true;
}

bool is_file_import_module(const char* dll_name) noexcept {
    return ascii_equals_ci(dll_name, "kernel32.dll") ||
           ascii_equals_ci(dll_name, "kernelbase.dll") ||
           ascii_prefix_ci(dll_name, "api-ms-win-core-file-") ||
           ascii_prefix_ci(dll_name, "api-ms-win-core-files-");
}

bool is_write_or_create_mode(uint32_t desired_access, uint32_t creation_disposition,
                             uint32_t flags_and_attributes) noexcept {
    if ((desired_access & (kGenericWrite | kGenericAll | kFileWriteData |
                           kFileAppendData | kDeleteAccess)) != 0) {
        return true;
    }
    if (creation_disposition == kCreateNew || creation_disposition == kCreateAlways ||
        creation_disposition == kOpenAlways || creation_disposition == kTruncateExisting) {
        return true;
    }
    return (flags_and_attributes & kFileFlagDeleteOnClose) != 0;
}

using CreateFileWFn = void* (__stdcall*)(const wchar_t*, uint32_t, uint32_t, void*,
                                         uint32_t, uint32_t, void*);
using CreateFile2Fn = void* (__stdcall*)(const wchar_t*, uint32_t, uint32_t, uint32_t, void*);
using DeleteFileWFn = int (__stdcall*)(const wchar_t*);
using MoveFileWFn = int (__stdcall*)(const wchar_t*, const wchar_t*);
using ReplaceFileWFn = int (__stdcall*)(const wchar_t*, const wchar_t*, const wchar_t*,
                                        uint32_t, void*, void*);
using GetFileAttributesWFn = uint32_t (__stdcall*)(const wchar_t*);
using GetFileAttributesExWFn = int (__stdcall*)(const wchar_t*, int, void*);
using FindFirstFileWFn = void* (__stdcall*)(const wchar_t*, void*);
using CreateDirectoryWFn = int (__stdcall*)(const wchar_t*, void*);

template <typename Fn>
Fn resolve_kernel32_fn(void* stored, const char* name) {
    if (stored) return reinterpret_cast<Fn>(stored);
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    return reinterpret_cast<Fn>(k32 ? GetProcAddress(k32, name) : nullptr);
}

#endif

} // namespace

bool apply_achievement_patch(uint8_t* addr, bool enable) noexcept {
    const uint8_t* expected = enable ? kAchievementOriginal : kAchievementPatched;
    const uint8_t* desired = enable ? kAchievementPatched : kAchievementOriginal;
    return write_code_bytes_5(addr, expected, desired);
}

bool apply_achievement_callsite_patch(uint8_t* addr, const uint8_t original[5], bool enable) noexcept {
    if (!original) return false;
    const uint8_t* expected = enable ? original : kAchievementCallPatched;
    const uint8_t* desired = enable ? kAchievementCallPatched : original;
    return write_code_bytes_5(addr, expected, desired);
}

bool apply_all_achievement_patches(uintptr_t module_base, bool enable) noexcept {
    if (module_base == 0) return false;

    uint8_t* thunk = reinterpret_cast<uint8_t*>(module_base + ue::rva::Achievement_IsDisabled);
    const uint8_t* expected_thunk = enable ? kAchievementOriginal : kAchievementPatched;
    if (std::memcmp(thunk, expected_thunk, 5) != 0) {
        return false;
    }
    for (const AchievementCallsitePatch& site : kAchievementCallsitePatches) {
        uint8_t* call_addr = reinterpret_cast<uint8_t*>(module_base + site.rva);
        const uint8_t* expected_call = enable ? site.original : kAchievementCallPatched;
        if (std::memcmp(call_addr, expected_call, 5) != 0) {
            return false;
        }
    }

    if (!apply_achievement_patch(thunk, enable)) {
        return false;
    }
    size_t applied = 0;
    for (size_t i = 0; i < kAchievementCallsitePatches.size(); ++i) {
        const AchievementCallsitePatch& site = kAchievementCallsitePatches[i];
        uint8_t* call_addr = reinterpret_cast<uint8_t*>(module_base + site.rva);
        if (!apply_achievement_callsite_patch(call_addr, site.original, enable)) {
            for (size_t r = applied; r > 0; --r) {
                const AchievementCallsitePatch& prev = kAchievementCallsitePatches[r - 1];
                apply_achievement_callsite_patch(
                    reinterpret_cast<uint8_t*>(module_base + prev.rva), prev.original, !enable);
            }
            apply_achievement_patch(thunk, !enable);
            return false;
        }
        ++applied;
    }
    return true;
}

SaveIsolation& SaveIsolation::instance() {
    static SaveIsolation isolation;
    return isolation;
}

SaveIsolation::~SaveIsolation() {
    if (active_.load(std::memory_order_acquire)) {
        disable_protection(module_base_);
    }
}

void SaveIsolation::set_mode(SaveIsolationMode mode) {
    std::lock_guard<std::mutex> lock(settings_mtx_);
    mode_ = mode;
}

SaveIsolationMode SaveIsolation::mode() const {
    std::lock_guard<std::mutex> lock(settings_mtx_);
    return mode_;
}

void SaveIsolation::set_mp_save_folder(std::wstring folder) {
    if (folder.empty()) folder = L"SaveGames_MP";
    std::lock_guard<std::mutex> lock(settings_mtx_);
    mp_save_folder_ = std::move(folder);
}

std::wstring SaveIsolation::mp_save_folder() const {
    std::lock_guard<std::mutex> lock(settings_mtx_);
    return mp_save_folder_;
}

bool SaveIsolation::mp_active() const {
    if (active_.load(std::memory_order_acquire)) return true;
    const LiveGameSnapshotV2 snap = GameContext::instance().snapshot();
    return snap.save_guard_active ||
           (!snap.net_status.empty() && snap.net_status != "offline");
}

bool SaveIsolation::on_async_save_internal(void* self, SaveBoolCall original,
                                           void* a2, void* a3, void* a4) {
    if (mp_active() && mode() == SaveIsolationMode::Block) {
        blocked_saves_.fetch_add(1, std::memory_order_relaxed);
        return true;
    }
    return original ? original(self, a2, a3, a4) : false;
}

bool SaveIsolation::on_delete_save_data(void* self, SaveBoolCall original,
                                        void* a2, void* a3, void* a4) {
    if (mp_active() && mode() == SaveIsolationMode::Block) {
        blocked_saves_.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    return original ? original(self, a2, a3, a4) : false;
}

void SaveIsolation::on_save_skill_to_save(void* self, SaveVoidCall original,
                                          void* a2, void* a3, void* a4) {
    if (mp_active() && mode() == SaveIsolationMode::Block) {
        blocked_saves_.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if (original) original(self, a2, a3, a4);
}

#ifdef _WIN32

bool SaveIsolation::ensure_directory_exists(SaveIsolation* iso, const std::wstring& dir) {
    if (dir.empty()) return false;
    CreateDirectoryWFn create_dir = resolve_kernel32_fn<CreateDirectoryWFn>(
        iso ? iso->create_directory_w_original_ : nullptr, "CreateDirectoryW");
    if (!create_dir) return false;
    if (create_dir(dir.c_str(), nullptr)) return true;
    const DWORD err = GetLastError();
    if (err == ERROR_ALREADY_EXISTS) return true;
    if (err != ERROR_PATH_NOT_FOUND) return false;
    const std::wstring parent = parent_directory_of(dir);
    if (parent.empty() || parent.size() >= dir.size()) return false;
    if (!ensure_directory_exists(iso, parent)) return false;
    if (create_dir(dir.c_str(), nullptr)) return true;
    return GetLastError() == ERROR_ALREADY_EXISTS;
}

bool SaveIsolation::detour_async_save_internal(void* self, void* a2, void* a3, void* a4) {
    SaveIsolation* iso = g_active_isolation.load(std::memory_order_acquire);
    if (!iso) return false;
    SaveBoolCall original = iso->registry_
        ? iso->registry_->original<SaveBoolCall>(HookId::Progress_AsyncSaveInternal)
        : nullptr;
    return iso->on_async_save_internal(self, original, a2, a3, a4);
}

bool SaveIsolation::detour_delete_save_data(void* self, void* a2, void* a3, void* a4) {
    SaveIsolation* iso = g_active_isolation.load(std::memory_order_acquire);
    if (!iso) return false;
    SaveBoolCall original = iso->registry_
        ? iso->registry_->original<SaveBoolCall>(HookId::Progress_DeleteSaveData)
        : nullptr;
    return iso->on_delete_save_data(self, original, a2, a3, a4);
}

void SaveIsolation::detour_save_skill_to_save(void* self, void* a2, void* a3, void* a4) {
    SaveIsolation* iso = g_active_isolation.load(std::memory_order_acquire);
    if (!iso) return;
    SaveVoidCall original = iso->registry_
        ? iso->registry_->original<SaveVoidCall>(HookId::Progress_SaveSkillToSave)
        : nullptr;
    iso->on_save_skill_to_save(self, original, a2, a3, a4);
}

void* __stdcall SaveIsolation::create_file_w_detour(
    const wchar_t* file_name, uint32_t desired_access, uint32_t share_mode,
    void* security_attributes, uint32_t creation_disposition,
    uint32_t flags_and_attributes, void* template_file) {
    SaveIsolation* iso = g_active_isolation.load(std::memory_order_acquire);
    const std::wstring_view path = file_name ? std::wstring_view(file_name) : std::wstring_view();
    std::wstring redirected;
    const wchar_t* effective_name = file_name;

    if (iso && iso->mp_active()) {
        const SaveIsolationMode current_mode = iso->mode();
        if (current_mode == SaveIsolationMode::Redirect) {
            if (redirect_save_path(path, redirected, iso->mp_save_folder())) {
                if (is_write_or_create_mode(desired_access, creation_disposition,
                                            flags_and_attributes)) {
                    const std::wstring parent = parent_directory_of(redirected);
                    if (!parent.empty()) ensure_directory_exists(iso, parent);
                }
                iso->redirected_file_ops_.fetch_add(1, std::memory_order_relaxed);
                effective_name = redirected.c_str();
            }
        } else {
            const CreateFileRequest req{desired_access, creation_disposition,
                                        flags_and_attributes};
            if (should_block_save_path(path, req, true)) {
                iso->blocked_file_writes_.fetch_add(1, std::memory_order_relaxed);
                SetLastError(ERROR_ACCESS_DENIED);
                return INVALID_HANDLE_VALUE;
            }
        }
    }

    CreateFileWFn original = resolve_kernel32_fn<CreateFileWFn>(
        iso ? iso->create_file_w_original_ : nullptr, "CreateFileW");
    if (!original) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }
    return original(effective_name, desired_access, share_mode, security_attributes,
                    creation_disposition, flags_and_attributes, template_file);
}

void* __stdcall SaveIsolation::create_file_2_detour(
    const wchar_t* file_name, uint32_t desired_access, uint32_t share_mode,
    uint32_t creation_disposition, void* extended_params) {
    SaveIsolation* iso = g_active_isolation.load(std::memory_order_acquire);
    const std::wstring_view path = file_name ? std::wstring_view(file_name) : std::wstring_view();
    std::wstring redirected;
    const wchar_t* effective_name = file_name;

    if (iso && iso->mp_active()) {
        const SaveIsolationMode current_mode = iso->mode();
        if (current_mode == SaveIsolationMode::Redirect) {
            if (redirect_save_path(path, redirected, iso->mp_save_folder())) {
                if (is_write_or_create_mode(desired_access, creation_disposition, 0)) {
                    const std::wstring parent = parent_directory_of(redirected);
                    if (!parent.empty()) ensure_directory_exists(iso, parent);
                }
                iso->redirected_file_ops_.fetch_add(1, std::memory_order_relaxed);
                effective_name = redirected.c_str();
            }
        } else {
            const CreateFileRequest req{desired_access, creation_disposition, 0};
            if (should_block_save_path(path, req, true)) {
                iso->blocked_file_writes_.fetch_add(1, std::memory_order_relaxed);
                SetLastError(ERROR_ACCESS_DENIED);
                return INVALID_HANDLE_VALUE;
            }
        }
    }

    CreateFile2Fn original = resolve_kernel32_fn<CreateFile2Fn>(
        iso ? iso->create_file_2_original_ : nullptr, "CreateFile2");
    if (!original) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }
    return original(effective_name, desired_access, share_mode, creation_disposition,
                    extended_params);
}

int __stdcall SaveIsolation::delete_file_w_detour(const wchar_t* file_name) {
    SaveIsolation* iso = g_active_isolation.load(std::memory_order_acquire);
    const std::wstring_view path = file_name ? std::wstring_view(file_name) : std::wstring_view();
    std::wstring redirected;
    const wchar_t* effective_name = file_name;

    if (iso && iso->mp_active()) {
        if (iso->mode() == SaveIsolationMode::Redirect) {
            if (redirect_save_path(path, redirected, iso->mp_save_folder())) {
                iso->redirected_file_ops_.fetch_add(1, std::memory_order_relaxed);
                effective_name = redirected.c_str();
            }
        } else {
            const CreateFileRequest delete_req{kDeleteAccess, kOpenExisting, 0};
            if (should_block_save_path(path, delete_req, true)) {
                iso->blocked_file_writes_.fetch_add(1, std::memory_order_relaxed);
                SetLastError(ERROR_ACCESS_DENIED);
                return 0;
            }
        }
    }

    DeleteFileWFn original = resolve_kernel32_fn<DeleteFileWFn>(
        iso ? iso->delete_file_w_original_ : nullptr, "DeleteFileW");
    if (!original) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return 0;
    }
    return original(effective_name);
}

int __stdcall SaveIsolation::move_file_w_detour(const wchar_t* existing_name,
                                                 const wchar_t* new_name) {
    SaveIsolation* iso = g_active_isolation.load(std::memory_order_acquire);
    const std::wstring_view existing_path = existing_name
        ? std::wstring_view(existing_name) : std::wstring_view();
    const std::wstring_view new_path = new_name
        ? std::wstring_view(new_name) : std::wstring_view();
    std::wstring redirected_existing;
    std::wstring redirected_new;
    const wchar_t* effective_existing = existing_name;
    const wchar_t* effective_new = new_name;

    if (iso && iso->mp_active()) {
        if (iso->mode() == SaveIsolationMode::Redirect) {
            const std::wstring folder = iso->mp_save_folder();
            if (redirect_save_path(existing_path, redirected_existing, folder)) {
                iso->redirected_file_ops_.fetch_add(1, std::memory_order_relaxed);
                effective_existing = redirected_existing.c_str();
            }
            if (redirect_save_path(new_path, redirected_new, folder)) {
                const std::wstring parent = parent_directory_of(redirected_new);
                if (!parent.empty()) ensure_directory_exists(iso, parent);
                iso->redirected_file_ops_.fetch_add(1, std::memory_order_relaxed);
                effective_new = redirected_new.c_str();
            }
        } else {
            const CreateFileRequest req{kGenericWrite, kOpenExisting, 0};
            if (should_block_save_path(existing_path, req, true) ||
                should_block_save_path(new_path, req, true)) {
                iso->blocked_file_writes_.fetch_add(1, std::memory_order_relaxed);
                SetLastError(ERROR_ACCESS_DENIED);
                return 0;
            }
        }
    }

    MoveFileWFn original = resolve_kernel32_fn<MoveFileWFn>(
        iso ? iso->move_file_w_original_ : nullptr, "MoveFileW");
    if (!original) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return 0;
    }
    return original(effective_existing, effective_new);
}

int __stdcall SaveIsolation::replace_file_w_detour(
    const wchar_t* replaced_name, const wchar_t* replacement_name,
    const wchar_t* backup_name, uint32_t flags, void* exclude, void* reserved) {
    SaveIsolation* iso = g_active_isolation.load(std::memory_order_acquire);
    const std::wstring_view replaced_path = replaced_name
        ? std::wstring_view(replaced_name) : std::wstring_view();
    const std::wstring_view replacement_path = replacement_name
        ? std::wstring_view(replacement_name) : std::wstring_view();
    const std::wstring_view backup_path = backup_name
        ? std::wstring_view(backup_name) : std::wstring_view();
    std::wstring redirected_replaced;
    std::wstring redirected_replacement;
    std::wstring redirected_backup;
    const wchar_t* effective_replaced = replaced_name;
    const wchar_t* effective_replacement = replacement_name;
    const wchar_t* effective_backup = backup_name;

    if (iso && iso->mp_active()) {
        if (iso->mode() == SaveIsolationMode::Redirect) {
            const std::wstring folder = iso->mp_save_folder();
            if (redirect_save_path(replaced_path, redirected_replaced, folder)) {
                const std::wstring parent = parent_directory_of(redirected_replaced);
                if (!parent.empty()) ensure_directory_exists(iso, parent);
                iso->redirected_file_ops_.fetch_add(1, std::memory_order_relaxed);
                effective_replaced = redirected_replaced.c_str();
            }
            if (redirect_save_path(replacement_path, redirected_replacement, folder)) {
                const std::wstring parent = parent_directory_of(redirected_replacement);
                if (!parent.empty()) ensure_directory_exists(iso, parent);
                iso->redirected_file_ops_.fetch_add(1, std::memory_order_relaxed);
                effective_replacement = redirected_replacement.c_str();
            }
            if (backup_name &&
                redirect_save_path(backup_path, redirected_backup, folder)) {
                const std::wstring parent = parent_directory_of(redirected_backup);
                if (!parent.empty()) ensure_directory_exists(iso, parent);
                iso->redirected_file_ops_.fetch_add(1, std::memory_order_relaxed);
                effective_backup = redirected_backup.c_str();
            }
        } else {
            const CreateFileRequest req{kGenericWrite, kOpenExisting, 0};
            if (should_block_save_path(replaced_path, req, true) ||
                should_block_save_path(replacement_path, req, true) ||
                (backup_name && should_block_save_path(backup_path, req, true))) {
                iso->blocked_file_writes_.fetch_add(1, std::memory_order_relaxed);
                SetLastError(ERROR_ACCESS_DENIED);
                return 0;
            }
        }
    }

    ReplaceFileWFn original = resolve_kernel32_fn<ReplaceFileWFn>(
        iso ? iso->replace_file_w_original_ : nullptr, "ReplaceFileW");
    if (!original) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return 0;
    }
    return original(effective_replaced, effective_replacement, effective_backup,
                    flags, exclude, reserved);
}

uint32_t __stdcall SaveIsolation::get_file_attributes_w_detour(const wchar_t* file_name) {
    SaveIsolation* iso = g_active_isolation.load(std::memory_order_acquire);
    const std::wstring_view path = file_name ? std::wstring_view(file_name) : std::wstring_view();
    std::wstring redirected;
    const wchar_t* effective_name = file_name;

    if (iso && iso->mp_active() && iso->mode() == SaveIsolationMode::Redirect) {
        if (redirect_save_path(path, redirected, iso->mp_save_folder())) {
            iso->redirected_file_ops_.fetch_add(1, std::memory_order_relaxed);
            effective_name = redirected.c_str();
        }
    }

    GetFileAttributesWFn original = resolve_kernel32_fn<GetFileAttributesWFn>(
        iso ? iso->get_file_attributes_w_original_ : nullptr, "GetFileAttributesW");
    if (!original) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return 0xFFFFFFFFu;
    }
    return original(effective_name);
}

int __stdcall SaveIsolation::get_file_attributes_ex_w_detour(
    const wchar_t* file_name, int info_level, void* info) {
    SaveIsolation* iso = g_active_isolation.load(std::memory_order_acquire);
    const std::wstring_view path = file_name ? std::wstring_view(file_name) : std::wstring_view();
    std::wstring redirected;
    const wchar_t* effective_name = file_name;

    if (iso && iso->mp_active() && iso->mode() == SaveIsolationMode::Redirect) {
        if (redirect_save_path(path, redirected, iso->mp_save_folder())) {
            iso->redirected_file_ops_.fetch_add(1, std::memory_order_relaxed);
            effective_name = redirected.c_str();
        }
    }

    GetFileAttributesExWFn original = resolve_kernel32_fn<GetFileAttributesExWFn>(
        iso ? iso->get_file_attributes_ex_w_original_ : nullptr, "GetFileAttributesExW");
    if (!original) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return 0;
    }
    return original(effective_name, info_level, info);
}

void* __stdcall SaveIsolation::find_first_file_w_detour(const wchar_t* file_name,
                                                         void* find_data) {
    SaveIsolation* iso = g_active_isolation.load(std::memory_order_acquire);
    const std::wstring_view path = file_name ? std::wstring_view(file_name) : std::wstring_view();
    std::wstring redirected;
    const wchar_t* effective_name = file_name;

    if (iso && iso->mp_active() && iso->mode() == SaveIsolationMode::Redirect) {
        if (redirect_save_path(path, redirected, iso->mp_save_folder())) {
            iso->redirected_file_ops_.fetch_add(1, std::memory_order_relaxed);
            effective_name = redirected.c_str();
        }
    }

    FindFirstFileWFn original = resolve_kernel32_fn<FindFirstFileWFn>(
        iso ? iso->find_first_file_w_original_ : nullptr, "FindFirstFileW");
    if (!original) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }
    return original(effective_name, find_data);
}

int __stdcall SaveIsolation::create_directory_w_detour(const wchar_t* path_name,
                                                        void* security_attributes) {
    SaveIsolation* iso = g_active_isolation.load(std::memory_order_acquire);
    const std::wstring_view path = path_name ? std::wstring_view(path_name) : std::wstring_view();
    std::wstring redirected;
    const wchar_t* effective_name = path_name;

    if (iso && iso->mp_active() && iso->mode() == SaveIsolationMode::Redirect) {
        if (redirect_save_path(path, redirected, iso->mp_save_folder())) {
            const std::wstring parent = parent_directory_of(redirected);
            if (!parent.empty()) ensure_directory_exists(iso, parent);
            iso->redirected_file_ops_.fetch_add(1, std::memory_order_relaxed);
            effective_name = redirected.c_str();
        }
    }

    CreateDirectoryWFn original = resolve_kernel32_fn<CreateDirectoryWFn>(
        iso ? iso->create_directory_w_original_ : nullptr, "CreateDirectoryW");
    if (!original) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return 0;
    }
    return original(effective_name, security_attributes);
}

bool SaveIsolation::install_iat_firewall(uintptr_t module_base) {
    if (module_base == 0) return false;
    auto* base = reinterpret_cast<uint8_t*>(module_base);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;

    const IMAGE_DATA_DIRECTORY& import_dir =
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (import_dir.VirtualAddress == 0 || import_dir.Size == 0) return false;

    struct ApiPatch {
        const char* name;
        void* detour;
        void** original;
    };
    const ApiPatch patches[] = {
        {"CreateFileW", reinterpret_cast<void*>(&SaveIsolation::create_file_w_detour),
         &create_file_w_original_},
        {"CreateFile2", reinterpret_cast<void*>(&SaveIsolation::create_file_2_detour),
         &create_file_2_original_},
        {"DeleteFileW", reinterpret_cast<void*>(&SaveIsolation::delete_file_w_detour),
         &delete_file_w_original_},
        {"MoveFileW", reinterpret_cast<void*>(&SaveIsolation::move_file_w_detour),
         &move_file_w_original_},
        {"ReplaceFileW", reinterpret_cast<void*>(&SaveIsolation::replace_file_w_detour),
         &replace_file_w_original_},
        {"GetFileAttributesW",
         reinterpret_cast<void*>(&SaveIsolation::get_file_attributes_w_detour),
         &get_file_attributes_w_original_},
        {"GetFileAttributesExW",
         reinterpret_cast<void*>(&SaveIsolation::get_file_attributes_ex_w_detour),
         &get_file_attributes_ex_w_original_},
        {"FindFirstFileW",
         reinterpret_cast<void*>(&SaveIsolation::find_first_file_w_detour),
         &find_first_file_w_original_},
        {"CreateDirectoryW",
         reinterpret_cast<void*>(&SaveIsolation::create_directory_w_detour),
         &create_directory_w_original_},
    };

    bool patched_any = false;
    for (const auto* desc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(
             base + import_dir.VirtualAddress);
         desc->Name != 0; ++desc) {
        if (desc->FirstThunk == 0) continue;
        const char* dll_name = reinterpret_cast<const char*>(base + desc->Name);
        if (!is_file_import_module(dll_name)) continue;

        const uintptr_t orig_rva = desc->OriginalFirstThunk ? desc->OriginalFirstThunk
                                                            : desc->FirstThunk;
        const auto* orig_thunk = reinterpret_cast<const IMAGE_THUNK_DATA*>(base + orig_rva);
        auto* iat = reinterpret_cast<IMAGE_THUNK_DATA*>(base + desc->FirstThunk);
        for (; orig_thunk->u1.AddressOfData != 0; ++orig_thunk, ++iat) {
            if (IMAGE_SNAP_BY_ORDINAL(orig_thunk->u1.Ordinal)) continue;
            const auto* by_name = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(
                base + orig_thunk->u1.AddressOfData);
            const char* imported_name = reinterpret_cast<const char*>(by_name->Name);
            const ApiPatch* matched = nullptr;
            for (const ApiPatch& patch : patches) {
                if (std::strcmp(imported_name, patch.name) == 0) {
                    matched = &patch;
                    break;
                }
            }
            if (!matched) continue;

            void** slot = reinterpret_cast<void**>(&iat->u1.Function);
            void* original = *slot;
            if (!original || original == matched->detour) continue;

            DWORD old_prot = 0;
            if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old_prot)) continue;
            *slot = matched->detour;
            DWORD dummy = 0;
            VirtualProtect(slot, sizeof(void*), old_prot, &dummy);

            if (!*matched->original) *matched->original = original;
            iat_slots_.push_back(IatSlot{slot, original});
            patched_any = true;
        }
    }
    return patched_any;
}

void SaveIsolation::restore_iat_firewall() {
    for (auto it = iat_slots_.rbegin(); it != iat_slots_.rend(); ++it) {
        if (!it->slot) continue;
        DWORD old_prot = 0;
        if (!VirtualProtect(it->slot, sizeof(void*), PAGE_READWRITE, &old_prot)) continue;
        *it->slot = it->original;
        DWORD dummy = 0;
        VirtualProtect(it->slot, sizeof(void*), old_prot, &dummy);
    }
    iat_slots_.clear();
    create_file_w_original_ = nullptr;
    create_file_2_original_ = nullptr;
    delete_file_w_original_ = nullptr;
    move_file_w_original_ = nullptr;
    replace_file_w_original_ = nullptr;
    get_file_attributes_w_original_ = nullptr;
    get_file_attributes_ex_w_original_ = nullptr;
    find_first_file_w_original_ = nullptr;
    create_directory_w_original_ = nullptr;
}

#endif

bool SaveIsolation::enable_early_iat_redirect(uintptr_t module_base) {
    std::lock_guard<std::mutex> lock(lifecycle_mtx_);
    if (iat_installed_.load(std::memory_order_acquire)) {
        active_.store(true, std::memory_order_release);
        return true;
    }

    module_base_ = module_base;
#ifdef _WIN32
    if (module_base != 0) {
        iat_slots_.clear();
        create_file_w_original_ = nullptr;
        create_file_2_original_ = nullptr;
        delete_file_w_original_ = nullptr;
        move_file_w_original_ = nullptr;
        replace_file_w_original_ = nullptr;
        get_file_attributes_w_original_ = nullptr;
        get_file_attributes_ex_w_original_ = nullptr;
        find_first_file_w_original_ = nullptr;
        create_directory_w_original_ = nullptr;
        g_active_isolation.store(this, std::memory_order_release);
        if (!install_iat_firewall(module_base)) {
            g_active_isolation.store(nullptr, std::memory_order_release);
            return false;
        }
    }
#endif
    iat_installed_.store(true, std::memory_order_release);
    active_.store(true, std::memory_order_release);
    return true;
}

bool SaveIsolation::enable_protection(uintptr_t module_base) {
    std::lock_guard<std::mutex> lock(lifecycle_mtx_);
    const bool already_iat = iat_installed_.load(std::memory_order_acquire);
    const bool already_hooks = hooks_installed_.load(std::memory_order_acquire);
    if (active_.load(std::memory_order_acquire) && already_iat && already_hooks) {
        return true;
    }

    if (module_base != 0) {
        module_base_ = module_base;
    }
    if (!already_iat && !already_hooks) {
        blocked_saves_.store(0, std::memory_order_relaxed);
        blocked_file_writes_.store(0, std::memory_order_relaxed);
        redirected_file_ops_.store(0, std::memory_order_relaxed);
    }

#ifdef _WIN32
    const uintptr_t base = module_base != 0 ? module_base : module_base_;
    if (base != 0) {
        g_active_isolation.store(this, std::memory_order_release);

        if (!already_hooks) {
            auto registry = std::make_unique<HookRegistry>(base);
            if (!registry->add(HookId::Progress_AsyncSaveInternal,
                               reinterpret_cast<void*>(&SaveIsolation::detour_async_save_internal)) ||
                !registry->add(HookId::Progress_DeleteSaveData,
                               reinterpret_cast<void*>(&SaveIsolation::detour_delete_save_data)) ||
                !registry->add(HookId::Progress_SaveSkillToSave,
                               reinterpret_cast<void*>(&SaveIsolation::detour_save_skill_to_save))) {
                return false;
            }

            registry_ = std::move(registry);
            if (!registry_->install_all()) {
                registry_.reset();
                if (!already_iat) g_active_isolation.store(nullptr, std::memory_order_release);
                return false;
            }

            if (!apply_all_achievement_patches(base, true)) {
                registry_->remove_all();
                registry_.reset();
                if (!already_iat) g_active_isolation.store(nullptr, std::memory_order_release);
                return false;
            }
        }

        if (!already_iat) {
            iat_slots_.clear();
            create_file_w_original_ = nullptr;
            create_file_2_original_ = nullptr;
            delete_file_w_original_ = nullptr;
            move_file_w_original_ = nullptr;
            replace_file_w_original_ = nullptr;
            get_file_attributes_w_original_ = nullptr;
            get_file_attributes_ex_w_original_ = nullptr;
            find_first_file_w_original_ = nullptr;
            create_directory_w_original_ = nullptr;
            if (!install_iat_firewall(base)) {
                if (!already_hooks) {
                    apply_all_achievement_patches(base, false);
                    if (registry_) {
                        registry_->remove_all();
                        registry_.reset();
                    }
                }
                g_active_isolation.store(nullptr, std::memory_order_release);
                return false;
            }
        }
    }
#endif

    iat_installed_.store(true, std::memory_order_release);
    hooks_installed_.store(true, std::memory_order_release);
    active_.store(true, std::memory_order_release);
    return true;
}

void SaveIsolation::disable_protection(uintptr_t module_base) {
    std::lock_guard<std::mutex> lock(lifecycle_mtx_);

#ifdef _WIN32
    restore_iat_firewall();
    const uintptr_t base = module_base != 0 ? module_base : module_base_;
    if (base != 0 && hooks_installed_.load(std::memory_order_acquire)) {
        apply_all_achievement_patches(base, false);
    }
    if (registry_) {
        registry_->remove_all();
        registry_.reset();
    }
#endif

    (void)module_base;
    module_base_ = 0;
    iat_installed_.store(false, std::memory_order_release);
    hooks_installed_.store(false, std::memory_order_release);
    active_.store(false, std::memory_order_release);
    g_active_isolation.store(nullptr, std::memory_order_release);
}

bool SaveIsolation::is_protection_active() const {
    return active_.load(std::memory_order_acquire);
}

bool SaveIsolation::is_iat_firewall_active() const {
    return iat_installed_.load(std::memory_order_acquire);
}

uint64_t SaveIsolation::blocked_save_count() const {
    return blocked_saves_.load(std::memory_order_relaxed);
}

uint64_t SaveIsolation::blocked_file_write_count() const {
    return blocked_file_writes_.load(std::memory_order_relaxed);
}

uint64_t SaveIsolation::redirected_file_op_count() const {
    return redirected_file_ops_.load(std::memory_order_relaxed);
}

SaveSandbox& SaveIsolation::sandbox() {
    return sandbox_;
}

const SaveSandbox& SaveIsolation::sandbox() const {
    return sandbox_;
}

} // namespace pgmp
