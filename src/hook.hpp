#pragma once

#include "hook_manifest.hpp"

#include <cstddef>
#include <cstdint>
#include <string>

namespace pgmp {

// ============================================================================
// Lightweight x64 Inline Detour Engine (14-byte absolute indirect jump)
// Requires patch_len >= 14 on a clean instruction boundary with no RIP-relative
// operands inside the stolen prologue bytes (all target RVAs verified via objdump).
// ============================================================================
class InlineHook {
public:
    InlineHook() = default;
    ~InlineHook();

    InlineHook(const InlineHook&) = delete;
    InlineHook& operator=(const InlineHook&) = delete;

    bool install(void* target, void* detour, size_t patch_len);
    bool install_verified(void* target, void* detour, const PrologueSpec& spec);
    void remove();

    template <typename Fn>
    Fn original() const {
        return reinterpret_cast<Fn>(trampoline_);
    }

    bool active() const { return active_; }

private:
    void*   target_      = nullptr;
    void*   trampoline_  = nullptr;
    size_t  patch_len_   = 0;
    uint8_t orig_bytes_[32]{};
    bool    active_      = false;
};

class HookRegistry {
public:
    explicit HookRegistry(uintptr_t module_base);
    ~HookRegistry();

    HookRegistry(const HookRegistry&) = delete;
    HookRegistry& operator=(const HookRegistry&) = delete;

    bool add(HookId id, void* detour);
    bool preflight_all();
    bool install_all();
    void remove_all();

    bool installed() const { return installed_; }
    size_t hook_count() const { return count_; }
    const std::string& last_error() const { return last_error_; }

    template <typename Fn>
    Fn original(HookId id) const {
        for (size_t i = 0; i < count_; ++i) {
            if (entries_[i].id == id) {
                return entries_[i].hook.original<Fn>();
            }
        }
        return nullptr;
    }

private:
    struct Entry {
        HookId id = HookId::UObject_ProcessEvent;
        void* detour = nullptr;
        InlineHook hook;
    };

    uintptr_t module_base_ = 0;
    Entry entries_[kPrologueSpecCount];
    size_t count_ = 0;
    bool installed_ = false;
    std::string last_error_;
};

} // namespace pgmp
