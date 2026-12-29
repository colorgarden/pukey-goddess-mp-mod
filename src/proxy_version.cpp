#ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "config.hpp"
#include "game_hooks.hpp"
#include "game_offsets.hpp"
#include "save_isolation.hpp"
#include "ui_window.hpp"

#include <atomic>
#include <string>
#include <thread>

// ============================================================================
// version.dll Proxy (all 17 Windows system exports forwarded dynamically)
// ============================================================================
namespace {

std::atomic<HMODULE> g_real_version{nullptr};
HMODULE g_self_module  = nullptr;

void load_real_version_dll() {
    if (g_real_version.load(std::memory_order_acquire)) return;
    static thread_local bool loading = false;
    if (loading) return;
    loading = true;
    wchar_t sys_dir[MAX_PATH]{};
    GetSystemDirectoryW(sys_dir, MAX_PATH);
    std::wstring full = std::wstring(sys_dir) + L"\\version.dll";
    HMODULE loaded = LoadLibraryW(full.c_str());
    HMODULE expected = nullptr;
    if (!g_real_version.compare_exchange_strong(expected, loaded, std::memory_order_acq_rel)) {
        if (loaded) FreeLibrary(loaded);
    }
    loading = false;
}

FARPROC resolve_ver(const char* name) {
    HMODULE real = g_real_version.load(std::memory_order_acquire);
    if (!real) {
        load_real_version_dll();
        real = g_real_version.load(std::memory_order_acquire);
    }
    return real ? GetProcAddress(real, name) : nullptr;
}

std::string get_module_dir(HMODULE mod) {
    char path[MAX_PATH]{};
    GetModuleFileNameA(mod, path, MAX_PATH);
    std::string s(path);
    auto pos = s.find_last_of("\\/");
    return (pos != std::string::npos) ? s.substr(0, pos) : ".";
}

bool is_expected_game_pe(uintptr_t base) {
    if (!base) return false;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
    if (nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64) return false;
    if (nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return false;
    return nt->FileHeader.TimeDateStamp == ue::PE_EXPECTED_TIMESTAMP &&
           nt->OptionalHeader.SizeOfImage == ue::PE_EXPECTED_IMAGE_SIZE;
}

std::atomic<bool> g_bootstrapped{false};

DWORD WINAPI mod_bootstrap_thread(LPVOID) {
    // Only attach inside the actual shipping game executable (skip UE CrashReportClient / launcher)
    char exe_path[MAX_PATH]{};
    GetModuleFileNameA(nullptr, exe_path, MAX_PATH);
    std::string exe_str(exe_path);
    if (exe_str.find("Win64-Shipping") == std::string::npos) {
        return 0;
    }

    uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
    std::string dir = get_module_dir(g_self_module);

    if (!is_expected_game_pe(base)) {
        pgmp::MultiplayerEngine::instance().initialize(base, dir);
        return 0;
    }

    // Wait briefly so early CRT & static initializers finish before inline hooking
    Sleep(300);

    pgmp::MultiplayerEngine::instance().initialize(base, dir);
    pgmp::start_ui_thread();
    return 0;
}

void install_early_save_redirect_from_dllmain(HMODULE self_mod) {
    char exe_path[MAX_PATH]{};
    GetModuleFileNameA(nullptr, exe_path, MAX_PATH);
    std::string exe_str(exe_path);
    if (exe_str.find("Win64-Shipping") == std::string::npos) {
        return;
    }
    const uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
    if (!is_expected_game_pe(base)) {
        return;
    }

    // Read pukey_mp.ini before the game executes WinMain so SaveGames_MP redirection
    // is active BEFORE UE reads SystemData.sav / GameData.sav!
    const std::string dir = get_module_dir(self_mod);
    const std::string ini_path = dir + "\\pukey_mp.ini";
    const pgmp::ModConfig early_cfg = pgmp::load_config_ini(ini_path);
    if (!early_cfg.save_guard) {
        return;
    }
    std::wstring mp_folder;
    mp_folder.reserve(early_cfg.mp_save_folder.size());
    for (unsigned char ch : early_cfg.mp_save_folder) {
        mp_folder.push_back(static_cast<wchar_t>(ch));
    }
    auto& iso = pgmp::SaveIsolation::instance();
    iso.set_mode(early_cfg.save_mode);
    iso.set_mp_save_folder(mp_folder.empty() ? L"SaveGames_MP" : mp_folder);
    iso.enable_early_iat_redirect(base);
}

} // namespace

// Standard 17 version.dll exports
extern "C" {

BOOL WINAPI Proxy_GetFileVersionInfoA(LPCSTR lptstrFilename, DWORD dwHandle, DWORD dwLen, LPVOID lpData) {
    using Fn = BOOL(WINAPI*)(LPCSTR, DWORD, DWORD, LPVOID);
    auto fn = reinterpret_cast<Fn>(resolve_ver("GetFileVersionInfoA"));
    return fn ? fn(lptstrFilename, dwHandle, dwLen, lpData) : FALSE;
}

int WINAPI Proxy_GetFileVersionInfoByHandle(int hMem, LPCWSTR lpFileName, int v2, int v3) {
    using Fn = int(WINAPI*)(int, LPCWSTR, int, int);
    auto fn = reinterpret_cast<Fn>(resolve_ver("GetFileVersionInfoByHandle"));
    return fn ? fn(hMem, lpFileName, v2, v3) : 0;
}

BOOL WINAPI Proxy_GetFileVersionInfoExA(DWORD dwFlags, LPCSTR lpwstrFilename, DWORD dwHandle, DWORD dwLen, LPVOID lpData) {
    using Fn = BOOL(WINAPI*)(DWORD, LPCSTR, DWORD, DWORD, LPVOID);
    auto fn = reinterpret_cast<Fn>(resolve_ver("GetFileVersionInfoExA"));
    return fn ? fn(dwFlags, lpwstrFilename, dwHandle, dwLen, lpData) : FALSE;
}

BOOL WINAPI Proxy_GetFileVersionInfoExW(DWORD dwFlags, LPCWSTR lpwstrFilename, DWORD dwHandle, DWORD dwLen, LPVOID lpData) {
    using Fn = BOOL(WINAPI*)(DWORD, LPCWSTR, DWORD, DWORD, LPVOID);
    auto fn = reinterpret_cast<Fn>(resolve_ver("GetFileVersionInfoExW"));
    return fn ? fn(dwFlags, lpwstrFilename, dwHandle, dwLen, lpData) : FALSE;
}

DWORD WINAPI Proxy_GetFileVersionInfoSizeA(LPCSTR lptstrFilename, LPDWORD lpdwHandle) {
    using Fn = DWORD(WINAPI*)(LPCSTR, LPDWORD);
    auto fn = reinterpret_cast<Fn>(resolve_ver("GetFileVersionInfoSizeA"));
    return fn ? fn(lptstrFilename, lpdwHandle) : 0;
}

DWORD WINAPI Proxy_GetFileVersionInfoSizeExA(DWORD dwFlags, LPCSTR lpwstrFilename, LPDWORD lpdwHandle) {
    using Fn = DWORD(WINAPI*)(DWORD, LPCSTR, LPDWORD);
    auto fn = reinterpret_cast<Fn>(resolve_ver("GetFileVersionInfoSizeExA"));
    return fn ? fn(dwFlags, lpwstrFilename, lpdwHandle) : 0;
}

DWORD WINAPI Proxy_GetFileVersionInfoSizeExW(DWORD dwFlags, LPCWSTR lpwstrFilename, LPDWORD lpdwHandle) {
    using Fn = DWORD(WINAPI*)(DWORD, LPCWSTR, LPDWORD);
    auto fn = reinterpret_cast<Fn>(resolve_ver("GetFileVersionInfoSizeExW"));
    return fn ? fn(dwFlags, lpwstrFilename, lpdwHandle) : 0;
}

DWORD WINAPI Proxy_GetFileVersionInfoSizeW(LPCWSTR lptstrFilename, LPDWORD lpdwHandle) {
    using Fn = DWORD(WINAPI*)(LPCWSTR, LPDWORD);
    auto fn = reinterpret_cast<Fn>(resolve_ver("GetFileVersionInfoSizeW"));
    return fn ? fn(lptstrFilename, lpdwHandle) : 0;
}

BOOL WINAPI Proxy_GetFileVersionInfoW(LPCWSTR lptstrFilename, DWORD dwHandle, DWORD dwLen, LPVOID lpData) {
    using Fn = BOOL(WINAPI*)(LPCWSTR, DWORD, DWORD, LPVOID);
    auto fn = reinterpret_cast<Fn>(resolve_ver("GetFileVersionInfoW"));
    return fn ? fn(lptstrFilename, dwHandle, dwLen, lpData) : FALSE;
}

DWORD WINAPI Proxy_VerFindFileA(DWORD uFlags, LPCSTR szFileName, LPCSTR szWinDir, LPCSTR szAppDir, LPSTR szCurDir, PUINT puCurDirLen, LPSTR szDestDir, PUINT puDestDirLen) {
    using Fn = DWORD(WINAPI*)(DWORD, LPCSTR, LPCSTR, LPCSTR, LPSTR, PUINT, LPSTR, PUINT);
    auto fn = reinterpret_cast<Fn>(resolve_ver("VerFindFileA"));
    return fn ? fn(uFlags, szFileName, szWinDir, szAppDir, szCurDir, puCurDirLen, szDestDir, puDestDirLen) : 0;
}

DWORD WINAPI Proxy_VerFindFileW(DWORD uFlags, LPCWSTR szFileName, LPCWSTR szWinDir, LPCWSTR szAppDir, LPWSTR szCurDir, PUINT puCurDirLen, LPWSTR szDestDir, PUINT puDestDirLen) {
    using Fn = DWORD(WINAPI*)(DWORD, LPCWSTR, LPCWSTR, LPCWSTR, LPWSTR, PUINT, LPWSTR, PUINT);
    auto fn = reinterpret_cast<Fn>(resolve_ver("VerFindFileW"));
    return fn ? fn(uFlags, szFileName, szWinDir, szAppDir, szCurDir, puCurDirLen, szDestDir, puDestDirLen) : 0;
}

DWORD WINAPI Proxy_VerInstallFileA(DWORD uFlags, LPCSTR szSrcFileName, LPCSTR szDestFileName, LPCSTR szSrcDir, LPCSTR szDestDir, LPCSTR szCurDir, LPSTR szTmpFile, PUINT puTmpFileLen) {
    using Fn = DWORD(WINAPI*)(DWORD, LPCSTR, LPCSTR, LPCSTR, LPCSTR, LPCSTR, LPSTR, PUINT);
    auto fn = reinterpret_cast<Fn>(resolve_ver("VerInstallFileA"));
    return fn ? fn(uFlags, szSrcFileName, szDestFileName, szSrcDir, szDestDir, szCurDir, szTmpFile, puTmpFileLen) : 0;
}

DWORD WINAPI Proxy_VerInstallFileW(DWORD uFlags, LPCWSTR szSrcFileName, LPCWSTR szDestFileName, LPCWSTR szSrcDir, LPCWSTR szDestDir, LPCWSTR szCurDir, LPWSTR szTmpFile, PUINT puTmpFileLen) {
    using Fn = DWORD(WINAPI*)(DWORD, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, LPWSTR, PUINT);
    auto fn = reinterpret_cast<Fn>(resolve_ver("VerInstallFileW"));
    return fn ? fn(uFlags, szSrcFileName, szDestFileName, szSrcDir, szDestDir, szCurDir, szTmpFile, puTmpFileLen) : 0;
}

DWORD WINAPI Proxy_VerLanguageNameA(DWORD wLang, LPSTR szLang, DWORD cchLang) {
    using Fn = DWORD(WINAPI*)(DWORD, LPSTR, DWORD);
    auto fn = reinterpret_cast<Fn>(resolve_ver("VerLanguageNameA"));
    return fn ? fn(wLang, szLang, cchLang) : 0;
}

DWORD WINAPI Proxy_VerLanguageNameW(DWORD wLang, LPWSTR szLang, DWORD cchLang) {
    using Fn = DWORD(WINAPI*)(DWORD, LPWSTR, DWORD);
    auto fn = reinterpret_cast<Fn>(resolve_ver("VerLanguageNameW"));
    return fn ? fn(wLang, szLang, cchLang) : 0;
}

BOOL WINAPI Proxy_VerQueryValueA(LPCVOID pBlock, LPCSTR lpSubBlock, LPVOID* lplpBuffer, PUINT puLen) {
    using Fn = BOOL(WINAPI*)(LPCVOID, LPCSTR, LPVOID*, PUINT);
    auto fn = reinterpret_cast<Fn>(resolve_ver("VerQueryValueA"));
    return fn ? fn(pBlock, lpSubBlock, lplpBuffer, puLen) : FALSE;
}

BOOL WINAPI Proxy_VerQueryValueW(LPCVOID pBlock, LPCWSTR lpSubBlock, LPVOID* lplpBuffer, PUINT puLen) {
    using Fn = BOOL(WINAPI*)(LPCVOID, LPCWSTR, LPVOID*, PUINT);
    auto fn = reinterpret_cast<Fn>(resolve_ver("VerQueryValueW"));
    return fn ? fn(pBlock, lpSubBlock, lplpBuffer, puLen) : FALSE;
}

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved) {
    if (fdwReason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hinstDLL);
        g_self_module = hinstDLL;
        install_early_save_redirect_from_dllmain(hinstDLL);
        if (!g_bootstrapped.exchange(true)) {
            HANDLE th = CreateThread(nullptr, 0, mod_bootstrap_thread, nullptr, 0, nullptr);
            if (th) CloseHandle(th);
        }
    } else if (fdwReason == DLL_PROCESS_DETACH) {
        // Avoid joining threads under the Windows loader lock during process termination
        if (lpvReserved == nullptr) {
            pgmp::stop_ui_thread();
            pgmp::MultiplayerEngine::instance().shutdown();
            HMODULE real = g_real_version.exchange(nullptr, std::memory_order_acq_rel);
            if (real) {
                FreeLibrary(real);
            }
        }
    }
    return TRUE;
}

} // extern "C"
