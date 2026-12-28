#include "../src/hook.hpp"
#include "../src/hook_manifest.hpp"
#include "../src/remote_apply_guard.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

using namespace pgmp;

namespace {

void test_require(bool cond, const char* what) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] hook test: %s\n", what);
        std::abort();
    }
}

void test_manifest_integrity() {
    test_require(kPrologueManifest.size() == 36, "manifest must contain 36 specs");
    test_require(kPrologueSpecCount == 36, "spec count constant must be 36");

    bool seen[36] = {};
    for (const auto& spec : kPrologueManifest) {
        const size_t ordinal = static_cast<size_t>(spec.id);
        test_require(ordinal < 36, "hook id ordinal out of range");
        test_require(!seen[ordinal], "duplicate hook id in manifest");
        seen[ordinal] = true;
        test_require(spec.name != nullptr && spec.name[0] != '\0', "manifest name non-empty");
        test_require(spec.patch_len > 0 && spec.patch_len <= sizeof(spec.expected),
                     "manifest patch_len within expected capacity");
        test_require(find_prologue_spec(spec.id) == &spec, "find_prologue_spec returns manifest entry");
        test_require(std::strcmp(hook_id_name(spec.id), spec.name) == 0, "hook_id_name matches");
    }
    test_require(find_prologue_spec(HookId::Count) == nullptr, "sentinel id has no spec");
}

void test_prologue_accept_reject_single_byte_mutation() {
    for (const auto& spec : kPrologueManifest) {
        std::vector<uint8_t> bytes(spec.patch_len);
        std::memcpy(bytes.data(), spec.expected, spec.patch_len);
        test_require(verify_prologue_bytes(spec, bytes.data(), bytes.size()),
                     "exact prologue bytes accepted");

        for (size_t i = 0; i < spec.patch_len; ++i) {
            bytes[i] ^= 0x01u;
            test_require(!verify_prologue_bytes(spec, bytes.data(), bytes.size()),
                         "single flipped bit rejected");
            bytes[i] ^= 0x01u;
        }

        test_require(!verify_prologue_bytes(spec, bytes.data(), spec.patch_len - 1),
                     "short availability rejected");
        test_require(!verify_prologue_bytes(spec, nullptr, spec.patch_len),
                     "null buffer rejected");
    }
}

void test_preflight_synthetic_image() {
    constexpr size_t kImageSpan = 0x05000000u;
    std::vector<uint8_t> image(kImageSpan, 0);
    for (const auto& spec : kPrologueManifest) {
        test_require(spec.rva + spec.patch_len <= image.size(), "rva fits synthetic image");
        std::memcpy(image.data() + spec.rva, spec.expected, spec.patch_len);
    }

    const uintptr_t base = reinterpret_cast<uintptr_t>(image.data());
    std::string reason = "unset";
    test_require(preflight_all_prologues(base, &reason), "preflight passes on synthetic image");
    test_require(reason.empty(), "preflight clears reason on success");

    image[0x04D2A4B0u + 3] ^= 0xFFu;
    test_require(!preflight_all_prologues(base, &reason), "preflight detects single byte mismatch");
    test_require(!reason.empty(), "preflight reports failure reason");

    test_require(!preflight_all_prologues(0, nullptr), "preflight rejects null module base");
}

void test_inline_hook_fail_closed() {
    const PrologueSpec* spec = find_prologue_spec(HookId::SelectGlass_Algorithm);
    test_require(spec != nullptr, "lookup SelectGlass_Algorithm");
    test_require(spec->patch_len >= 14, "inline spec has >= 14 bytes");

    std::vector<uint8_t> code(spec->patch_len, 0);
    std::memcpy(code.data(), spec->expected, spec->patch_len);
    code[2] ^= 0x80u;

    InlineHook hook;
    void* detour = reinterpret_cast<void*>(0x1234);
    test_require(!hook.install_verified(code.data(), detour, *spec),
                 "install_verified rejects mismatched prologue");
    test_require(!hook.active(), "rejected install leaves hook inactive");

    const PrologueSpec* short_spec = find_prologue_spec(HookId::Achievement_IsDisabled);
    test_require(short_spec != nullptr && short_spec->patch_len < 14, "short spec present");
    std::vector<uint8_t> short_code(short_spec->patch_len, 0);
    std::memcpy(short_code.data(), short_spec->expected, short_spec->patch_len);
    test_require(!hook.install_verified(short_code.data(), detour, *short_spec),
                 "install_verified rejects short patch spec");
    test_require(!hook.active(), "short spec leaves hook inactive");

    test_require(!hook.install_verified(nullptr, detour, *spec), "null target rejected");
    test_require(!hook.install_verified(code.data(), nullptr, *spec), "null detour rejected");
}

void test_hook_registry_transactional_failures() {
    HookRegistry registry(0);
    std::string dummy = "dummy";
    test_require(!registry.add(HookId::Count, &dummy), "reject sentinel hook id");
    test_require(!registry.add(HookId::SelectGlass_Algorithm, nullptr), "reject null detour");
    test_require(registry.add(HookId::SelectGlass_Algorithm, &dummy), "accept valid registration");
    test_require(!registry.add(HookId::SelectGlass_Algorithm, &dummy), "reject duplicate registration");
    test_require(registry.hook_count() == 1, "registry tracks hook count");

    test_require(!registry.preflight_all(), "preflight fails with null module base");
    test_require(!registry.install_all(), "install_all fails transactionally");
    test_require(!registry.installed(), "registry stays uninstalled after failure");
    test_require(!registry.last_error().empty(), "failure records error");
    registry.remove_all();
    test_require(!registry.installed(), "remove_all is safe when uninstalled");
}

int early_return_with_guard() {
    RemoteApplyGuard guard;
    test_require(is_remote_apply_active(), "guard active before early return");
    test_require(remote_apply_depth() == 1, "depth is 1 before early return");
    if (true) {
        return 7;
    }
    return 0;
}

void test_remote_apply_guard() {
    test_require(!is_remote_apply_active(), "no guard active initially");
    test_require(remote_apply_depth() == 0, "initial depth 0");

    {
        RemoteApplyGuard outer;
        test_require(is_remote_apply_active(), "outer guard active");
        test_require(remote_apply_depth() == 1, "outer depth 1");
        {
            RemoteApplyGuard inner;
            test_require(remote_apply_depth() == 2, "nested depth 2");
            test_require(is_remote_apply_active(), "nested guard active");
        }
        test_require(remote_apply_depth() == 1, "depth back to 1 after inner scope");
        test_require(is_remote_apply_active(), "outer still active");
    }
    test_require(remote_apply_depth() == 0, "depth 0 after outer scope");
    test_require(!is_remote_apply_active(), "inactive after outer scope");

    test_require(early_return_with_guard() == 7, "early return value preserved");
    test_require(remote_apply_depth() == 0, "early return destructs guard");
    test_require(!is_remote_apply_active(), "inactive after early return");

    std::atomic<bool> thread_active_before{true};
    std::atomic<bool> thread_active_inside{false};
    std::atomic<bool> thread_active_after{true};
    std::thread worker([&]() {
        thread_active_before.store(is_remote_apply_active());
        {
            RemoteApplyGuard guard;
            thread_active_inside.store(is_remote_apply_active());
        }
        thread_active_after.store(is_remote_apply_active());
    });
    {
        RemoteApplyGuard main_guard;
        test_require(is_remote_apply_active(), "main thread guard active");
        worker.join();
    }
    test_require(!thread_active_before.load(), "thread starts with independent depth 0");
    test_require(thread_active_inside.load(), "thread guard active in scope");
    test_require(!thread_active_after.load(), "thread depth reset after scope");
    test_require(!is_remote_apply_active(), "main inactive after scope");
}

} // namespace

void run_hook_tests() {
    test_manifest_integrity();
    test_prologue_accept_reject_single_byte_mutation();
    test_preflight_synthetic_image();
    test_inline_hook_fail_closed();
    test_hook_registry_transactional_failures();
    test_remote_apply_guard();
    std::printf("[PASS] hook tests\n");
}
