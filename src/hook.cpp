#include "hook.hpp"

#include <cstring>

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #include <windows.h>
#endif

namespace pgmp {

InlineHook::~InlineHook() {
    remove();
}

bool InlineHook::install(void* target, void* detour, size_t patch_len) {
#ifdef _WIN32
    if (active_ || !target || !detour || patch_len < 14 || patch_len > sizeof(orig_bytes_)) {
        return false;
    }

    // Allocate executable trampoline: [stolen bytes][FF 25 00 00 00 00 <return_addr>]
    void* tramp = VirtualAlloc(nullptr, patch_len + 14, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!tramp) {
        return false;
    }

    std::memcpy(orig_bytes_, target, patch_len);
    std::memcpy(tramp, orig_bytes_, patch_len);

    uint8_t* jmp_back = static_cast<uint8_t*>(tramp) + patch_len;
    jmp_back[0] = 0xFF;
    jmp_back[1] = 0x25;
    jmp_back[2] = 0x00;
    jmp_back[3] = 0x00;
    jmp_back[4] = 0x00;
    jmp_back[5] = 0x00;
    uint64_t ret_addr = reinterpret_cast<uintptr_t>(target) + patch_len;
    std::memcpy(jmp_back + 6, &ret_addr, sizeof(ret_addr));

    // Patch target with 14-byte absolute jump to detour + NOP padding
    DWORD old_prot = 0;
    if (!VirtualProtect(target, patch_len, PAGE_EXECUTE_READWRITE, &old_prot)) {
        VirtualFree(tramp, 0, MEM_RELEASE);
        return false;
    }

    uint8_t patch[32];
    std::memset(patch, 0x90, patch_len);
    patch[0] = 0xFF;
    patch[1] = 0x25;
    patch[2] = 0x00;
    patch[3] = 0x00;
    patch[4] = 0x00;
    patch[5] = 0x00;
    uint64_t detour_addr = reinterpret_cast<uintptr_t>(detour);
    std::memcpy(patch + 6, &detour_addr, sizeof(detour_addr));
    std::memcpy(target, patch, patch_len);

    DWORD dummy = 0;
    VirtualProtect(target, patch_len, old_prot, &dummy);
    FlushInstructionCache(GetCurrentProcess(), target, patch_len);
    FlushInstructionCache(GetCurrentProcess(), tramp, patch_len + 14);

    target_     = target;
    trampoline_ = tramp;
    patch_len_  = patch_len;
    active_     = true;
    return true;
#else
    (void)target; (void)detour; (void)patch_len;
    return false;
#endif
}

bool InlineHook::install_verified(void* target, void* detour, const PrologueSpec& spec) {
    if (active_ || !target || !detour) return false;
    if (spec.patch_len < 14 || spec.patch_len > sizeof(orig_bytes_)) return false;
    const uint8_t* actual = reinterpret_cast<const uint8_t*>(target);
    if (!verify_prologue_bytes(spec, actual, spec.patch_len)) return false;
    return install(target, detour, spec.patch_len);
}

void InlineHook::remove() {
#ifdef _WIN32
    if (!active_) return;
    DWORD old_prot = 0;
    if (VirtualProtect(target_, patch_len_, PAGE_EXECUTE_READWRITE, &old_prot)) {
        std::memcpy(target_, orig_bytes_, patch_len_);
        DWORD dummy = 0;
        VirtualProtect(target_, patch_len_, old_prot, &dummy);
        FlushInstructionCache(GetCurrentProcess(), target_, patch_len_);
    }
    if (trampoline_) {
        VirtualFree(trampoline_, 0, MEM_RELEASE);
        trampoline_ = nullptr;
    }
    active_ = false;
#endif
}

HookRegistry::HookRegistry(uintptr_t module_base) : module_base_(module_base) {}

HookRegistry::~HookRegistry() {
    remove_all();
}

bool HookRegistry::add(HookId id, void* detour) {
    if (installed_) {
        last_error_ = "registry already installed";
        return false;
    }
    if (id == HookId::Count || !detour) {
        last_error_ = "invalid hook registration";
        return false;
    }
    if (!find_prologue_spec(id)) {
        last_error_ = "hook id missing from manifest";
        return false;
    }
    if (count_ >= kPrologueSpecCount) {
        last_error_ = "registry full";
        return false;
    }
    for (size_t i = 0; i < count_; ++i) {
        if (entries_[i].id == id) {
            last_error_ = "duplicate hook registration";
            return false;
        }
    }
    entries_[count_].id = id;
    entries_[count_].detour = detour;
    ++count_;
    return true;
}

bool HookRegistry::preflight_all() {
    last_error_.clear();
    if (!preflight_all_prologues(module_base_, &last_error_)) {
        return false;
    }
    return true;
}

bool HookRegistry::install_all() {
    last_error_.clear();
    if (installed_) return true;
    if (count_ == 0) {
        last_error_ = "no hooks registered";
        return false;
    }
    if (module_base_ == 0) {
        last_error_ = "module base is null";
        return false;
    }
    for (size_t i = 0; i < count_; ++i) {
        const PrologueSpec* spec = find_prologue_spec(entries_[i].id);
        if (!spec) {
            last_error_ = "hook id missing from manifest";
            return false;
        }
        const uint8_t* actual = reinterpret_cast<const uint8_t*>(module_base_ + spec->rva);
        if (!verify_prologue_bytes(*spec, actual, spec->patch_len)) {
            last_error_ = std::string("prologue mismatch: ") + spec->name;
            return false;
        }
    }

    size_t installed_count = 0;
    for (; installed_count < count_; ++installed_count) {
        Entry& entry = entries_[installed_count];
        const PrologueSpec* spec = find_prologue_spec(entry.id);
        if (!spec) {
            last_error_ = "hook id missing from manifest";
            break;
        }
        void* target = reinterpret_cast<void*>(module_base_ + spec->rva);
        if (!entry.hook.install_verified(target, entry.detour, *spec)) {
            last_error_ = std::string("install failed: ") + spec->name;
            break;
        }
    }

    if (installed_count != count_) {
        for (size_t i = installed_count; i > 0; --i) {
            entries_[i - 1].hook.remove();
        }
        installed_ = false;
        return false;
    }
    installed_ = true;
    return true;
}

void HookRegistry::remove_all() {
    for (size_t i = count_; i > 0; --i) {
        entries_[i - 1].hook.remove();
    }
    installed_ = false;
}

} // namespace pgmp
