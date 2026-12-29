// allow: SIZE_OK — overlay launcher plus Unicode Win32 fallback panel required by spec.

#include "ui_window.hpp"
#include "game_context.hpp"
#include "game_hooks.hpp"
#include "imgui_overlay.hpp"
#include "pvp/pvp_runtime.hpp"

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #include <windows.h>

  #include <atomic>
  #include <cstdint>
  #include <cstdio>
  #include <cstdlib>
  #include <cwchar>
  #include <mutex>
  #include <string>
  #include <thread>
  #include <vector>

namespace pgmp {

namespace {

constexpr int IDC_MODE_COMBO     = 101;
constexpr int IDC_HOST_EDIT      = 102;
constexpr int IDC_PORT_EDIT      = 103;
constexpr int IDC_NAME_EDIT      = 104;
constexpr int IDC_BTN_START      = 105;
constexpr int IDC_BTN_STOP       = 106;
constexpr int IDC_BTN_RESYNC     = 107;
constexpr int IDC_STATUS_LBL     = 108;
constexpr int IDC_DRINK_LBL      = 109;
constexpr int IDC_GAME_LBL       = 110;
constexpr int IDC_LOG_EDIT       = 111;
constexpr int IDC_CHAT_EDIT      = 112;
constexpr int IDC_BTN_CHAT       = 113;
constexpr int IDC_CHK_FAIR       = 114;
constexpr int IDC_CHK_SAVEGUARD  = 115;
constexpr int IDC_GUARD_LBL      = 116;
constexpr UINT_PTR IDT_TICK      = 1;
constexpr ULONGLONG kOverlayProbeTimeoutMs = 6000;

std::mutex        g_ui_lifecycle_mtx;
std::atomic<bool> g_ui_running{false};
std::atomic<HWND> g_fallback_hwnd{nullptr};
std::thread       g_ui_thread;

HWND g_mode_cb       = nullptr;
HWND g_host_ed       = nullptr;
HWND g_port_ed       = nullptr;
HWND g_name_ed       = nullptr;
HWND g_chk_fair      = nullptr;
HWND g_chk_saveguard = nullptr;
HWND g_guard_lbl     = nullptr;
HWND g_stat_lbl      = nullptr;
HWND g_drink_lbl     = nullptr;
HWND g_game_lbl      = nullptr;
HWND g_log_ed        = nullptr;
HWND g_chat_ed       = nullptr;

HFONT  g_font = nullptr;
HBRUSH g_brush_guard_ok  = nullptr;
HBRUSH g_brush_guard_off = nullptr;
bool   g_guard_protected = false;
bool   g_f8_prev = false;
bool   g_f9_prev = false;

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    const int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()),
                                        nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

std::string wide_to_utf8(const std::wstring& s) {
    if (s.empty()) return {};
    const int len = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()),
                                        nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()),
                        out.data(), len, nullptr, nullptr);
    return out;
}

std::string truncate_utf8(const std::string& s, size_t max_bytes) {
    if (s.size() <= max_bytes) return s;
    size_t cut = max_bytes;
    while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0u) == 0x80u) --cut;
    return s.substr(0, cut);
}

std::wstring get_ctrl_text_w(HWND h) {
    if (!h) return {};
    const int len = GetWindowTextLengthW(h);
    if (len <= 0) return {};
    std::wstring buf(static_cast<size_t>(len) + 1, L'\0');
    const int copied = GetWindowTextW(h, buf.data(), len + 1);
    if (copied <= 0) return {};
    buf.resize(static_cast<size_t>(copied));
    return buf;
}

void append_log_box(const std::string& line) {
    if (!g_log_ed) return;
    int len = GetWindowTextLengthW(g_log_ed);
    if (len > 24000) {
        SetWindowTextW(g_log_ed, L"");
        len = 0;
    }
    std::wstring wline = utf8_to_wide(line);
    wline += L"\r\n";
    SendMessageW(g_log_ed, EM_SETSEL, static_cast<WPARAM>(len), static_cast<LPARAM>(len));
    SendMessageW(g_log_ed, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(wline.c_str()));
}

void apply_ui_settings() {
    MultiplayerEngine& engine = MultiplayerEngine::instance();
    ModConfig cfg = engine.config();

    const int sel = static_cast<int>(SendMessageW(g_mode_cb, CB_GETCURSEL, 0, 0));
    if (sel == 0) cfg.net.role = Role::Host;
    else if (sel == 1) cfg.net.role = Role::Client;
    else cfg.net.role = Role::Offline;

    const std::string host = trim_str(wide_to_utf8(get_ctrl_text_w(g_host_ed)));
    if (!host.empty()) cfg.net.host = host;

    const std::wstring port_text = get_ctrl_text_w(g_port_ed);
    const long port = wcstol(port_text.c_str(), nullptr, 10);
    if (port > 0 && port <= 65535) cfg.net.port = static_cast<uint16_t>(port);

    const std::string name = trim_str(wide_to_utf8(get_ctrl_text_w(g_name_ed)));
    if (!name.empty()) cfg.net.player_name = truncate_utf8(name, 31);

    cfg.fair_pvp = (SendMessageW(g_chk_fair, BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg.save_guard = (SendMessageW(g_chk_saveguard, BM_GETCHECK, 0, 0) == BST_CHECKED);

    engine.apply_and_start_pvp_v3(cfg);
}

void update_ui() {
    MultiplayerEngine& engine = MultiplayerEngine::instance();
    const LiveGameSnapshotV2 snap = engine.snapshot();

    std::string status_utf8 =
        pvp::PvpRuntime::instance().is_v3_active()
            ? pvp::PvpRuntime::instance().v3_status_text()
            : localize_net_status(snap.net_status);
    if (snap.waiting_peer) {
        status_utf8 += u8" | 正在等待对手操作...";
        if (!snap.waiting_reason.empty()) {
            status_utf8 += " (";
            status_utf8 += snap.waiting_reason;
            status_utf8 += ")";
        }
    }
    if (g_stat_lbl) {
        const std::wstring status_w = L"状态: " + utf8_to_wide(status_utf8);
        SetWindowTextW(g_stat_lbl, status_w.c_str());
    }

    wchar_t drink_buf[512];
    swprintf(drink_buf, 512,
             L"你: 酒精度 %d/%d  TP %d  LP %d  金币 %d%ls  |  对手: 酒精度 %d/%d  TP %d  LP %d  金币 %d%ls",
             snap.local_alcohol, snap.local_alcohol_max, snap.local_tp, snap.local_lp,
             snap.local_coins, snap.local_busted ? L" [已爆杯!]" : L"",
             snap.peer_alcohol, snap.peer_alcohol_max, snap.peer_tp, snap.peer_lp,
             snap.peer_coins, snap.peer_busted ? L" [已爆杯!]" : L"");
    if (g_drink_lbl) SetWindowTextW(g_drink_lbl, drink_buf);

    wchar_t game_buf[512];
    swprintf(game_buf, 512,
             L"规则: #%d + #%d  规则槽 %d/%d  |  牌库 %d  手牌 %d  技巧卡 %d  灵魂 %d",
             snap.active_fam_rule, snap.active_fam_rule_partner,
             snap.fam_rule_gauge, snap.fam_rule_gauge_max,
             snap.deck_count, snap.hand_count, snap.skill_count, snap.soul_count);
    if (g_game_lbl) SetWindowTextW(g_game_lbl, game_buf);

    if (g_guard_lbl) {
        const uint64_t blocked = static_cast<uint64_t>(engine.blocked_save_count()) +
                                 static_cast<uint64_t>(engine.blocked_file_write_count());
        const ModConfig cfg = engine.config();
        g_guard_protected = snap.save_guard_active;
        wchar_t badge[256];
        if (snap.save_guard_active) {
            if (cfg.save_mode == SaveIsolationMode::Redirect) {
                swprintf(badge, 256, L"[存档隔离: 独立目录 %ls (已重定向 %llu 次)]",
                         utf8_to_wide(cfg.mp_save_folder).c_str(),
                         static_cast<unsigned long long>(engine.redirected_save_op_count()));
            } else {
                swprintf(badge, 256, L"[存档隔离: 只读阻断 (已拦截 %llu 次)]",
                         static_cast<unsigned long long>(blocked));
            }
        } else {
            swprintf(badge, 256, L"[存档隔离: 未启用]");
        }
        SetWindowTextW(g_guard_lbl, badge);
        InvalidateRect(g_guard_lbl, nullptr, TRUE);
    }

    const std::vector<std::string> logs = engine.drain_recent_logs();
    for (const std::string& line : logs) {
        append_log_box(line);
    }
}

LRESULT CALLBACK fallback_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE: {
            g_font = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS,
                                 L"Microsoft YaHei");
            g_brush_guard_ok  = CreateSolidBrush(RGB(24, 120, 72));
            g_brush_guard_off = CreateSolidBrush(RGB(140, 44, 48));
            g_f8_prev = false;
            g_f9_prev = false;

            HFONT font = g_font ? g_font
                                : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
            auto mk = [&](const wchar_t* cls, const wchar_t* txt, DWORD style, int x, int y,
                          int w, int h, int id) {
                HWND c = CreateWindowExW(
                    0, cls, txt, WS_CHILD | WS_VISIBLE | style, x, y, w, h, hwnd,
                    reinterpret_cast<HMENU>(static_cast<intptr_t>(id)), nullptr, nullptr);
                if (c) SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
                return c;
            };

            ModConfig cfg = MultiplayerEngine::instance().config();

            mk(L"STATIC", L"联机模式:", 0, 10, 14, 66, 18, 0);
            g_mode_cb = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL,
                           80, 10, 110, 140, IDC_MODE_COMBO);
            SendMessageW(g_mode_cb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"房主 (Host)"));
            SendMessageW(g_mode_cb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"客机 (Client)"));
            SendMessageW(g_mode_cb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"单机离线 (Offline)"));
            const int init_sel = (cfg.net.role == Role::Host) ? 0
                               : (cfg.net.role == Role::Client ? 1 : 2);
            SendMessageW(g_mode_cb, CB_SETCURSEL, static_cast<WPARAM>(init_sel), 0);

            mk(L"STATIC", L"房主 IP:", 0, 200, 14, 56, 18, 0);
            g_host_ed = mk(L"EDIT", utf8_to_wide(cfg.net.host).c_str(), WS_BORDER | ES_AUTOHSCROLL,
                           258, 10, 140, 22, IDC_HOST_EDIT);

            mk(L"STATIC", L"端口:", 0, 408, 14, 36, 18, 0);
            g_port_ed = mk(L"EDIT", std::to_wstring(cfg.net.port).c_str(), WS_BORDER | ES_NUMBER,
                           448, 10, 76, 22, IDC_PORT_EDIT);

            mk(L"STATIC", L"玩家昵称:", 0, 10, 44, 66, 18, 0);
            g_name_ed = mk(L"EDIT", utf8_to_wide(cfg.net.player_name).c_str(),
                           WS_BORDER | ES_AUTOHSCROLL, 80, 40, 140, 22, IDC_NAME_EDIT);

            g_chk_fair = mk(L"BUTTON", L"公平对战", BS_AUTOCHECKBOX,
                            232, 41, 90, 20, IDC_CHK_FAIR);
            SendMessageW(g_chk_fair, BM_SETCHECK,
                         cfg.fair_pvp ? BST_CHECKED : BST_UNCHECKED, 0);

            g_chk_saveguard = mk(L"BUTTON", L"启用联机存档隔离", BS_AUTOCHECKBOX,
                                 326, 41, 160, 20, IDC_CHK_SAVEGUARD);
            SendMessageW(g_chk_saveguard, BM_SETCHECK,
                         cfg.save_guard ? BST_CHECKED : BST_UNCHECKED, 0);

            mk(L"BUTTON", L"启动 / 连接", BS_PUSHBUTTON,
               10, 70, 112, 26, IDC_BTN_START);
            mk(L"BUTTON", L"断开联机", BS_PUSHBUTTON,
               128, 70, 80, 26, IDC_BTN_STOP);
            mk(L"BUTTON", L"强制同步 (F9)", BS_PUSHBUTTON,
               214, 70, 108, 26, IDC_BTN_RESYNC);
            g_guard_lbl = mk(L"STATIC", L"[存档隔离: 未启用]",
                             WS_BORDER | SS_CENTER | SS_CENTERIMAGE,
                             328, 70, 200, 26, IDC_GUARD_LBL);

            g_stat_lbl = mk(L"STATIC", L"状态: 正在初始化...", 0,
                            10, 104, 520, 20, IDC_STATUS_LBL);

            g_drink_lbl = mk(L"STATIC",
                             L"你: 酒精度 0/0  TP 0  LP 0  金币 0  |  对手: 酒精度 0/0  TP 0  LP 0  金币 0",
                             0, 10, 128, 520, 20, IDC_DRINK_LBL);

            g_game_lbl = mk(L"STATIC",
                            L"规则: #0 + #0  规则槽 0/0  |  牌库 0  手牌 0  技巧卡 0  灵魂 0",
                            0, 10, 152, 520, 20, IDC_GAME_LBL);

            g_log_ed = mk(L"EDIT", L"",
                          WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
                          10, 176, 520, 250, IDC_LOG_EDIT);

            g_chat_ed = mk(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL,
                           10, 438, 430, 26, IDC_CHAT_EDIT);
            mk(L"BUTTON", L"发送", BS_PUSHBUTTON,
               446, 438, 84, 26, IDC_BTN_CHAT);

            SetTimer(hwnd, IDT_TICK, 50, nullptr);
            update_ui();
            return 0;
        }
        case WM_COMMAND: {
            const int id = LOWORD(wp);
            if (id == IDC_BTN_START) {
                apply_ui_settings();
            } else if (id == IDC_BTN_STOP) {
                MultiplayerEngine::instance().disconnect_network();
            } else if (id == IDC_BTN_RESYNC) {
                MultiplayerEngine::instance().force_resync();
            } else if (id == IDC_BTN_CHAT) {
                const std::string txt = wide_to_utf8(get_ctrl_text_w(g_chat_ed));
                if (!txt.empty()) {
                    MultiplayerEngine::instance().send_chat(txt);
                    SetWindowTextW(g_chat_ed, L"");
                }
            }
            return 0;
        }
        case WM_TIMER: {
            if (wp == IDT_TICK) {
                const bool f8_now = (GetAsyncKeyState(VK_F8) & 0x8000) != 0;
                const bool f9_now = (GetAsyncKeyState(VK_F9) & 0x8000) != 0;
                if (f8_now && !g_f8_prev) {
                    ShowWindow(hwnd, IsWindowVisible(hwnd) ? SW_HIDE : SW_SHOWNOACTIVATE);
                }
                if (f9_now && !g_f9_prev) {
                    MultiplayerEngine::instance().force_resync();
                }
                g_f8_prev = f8_now;
                g_f9_prev = f9_now;

                update_ui();
            }
            return 0;
        }
        case WM_CTLCOLORSTATIC: {
            HDC hdc = reinterpret_cast<HDC>(wp);
            HWND ctrl = reinterpret_cast<HWND>(lp);
            if (ctrl == g_guard_lbl && hdc) {
                SetBkMode(hdc, OPAQUE);
                SetTextColor(hdc, RGB(255, 255, 255));
                if (g_guard_protected) {
                    SetBkColor(hdc, RGB(24, 120, 72));
                    return reinterpret_cast<LRESULT>(g_brush_guard_ok);
                }
                SetBkColor(hdc, RGB(140, 44, 48));
                return reinterpret_cast<LRESULT>(g_brush_guard_off);
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        }
        case WM_CLOSE:
            ShowWindow(hwnd, SW_HIDE);
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd, IDT_TICK);
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void run_fallback_window() {
    WNDCLASSW wc{};
    wc.lpfnWndProc   = fallback_wnd_proc;
    wc.hInstance     = GetModuleHandleW(nullptr);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"PGMP_MultiplayerPanel";
    wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&wc);

    const DWORD ex_style = WS_EX_TOPMOST | WS_EX_TOOLWINDOW;
    const DWORD style    = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    HWND hwnd = CreateWindowExW(
        ex_style,
        wc.lpszClassName,
        L"酒鬼女神的酒诡 · TCP 联机面板（兼容窗口）",
        style,
        30, 30, 560, 535,
        nullptr, nullptr, wc.hInstance, nullptr
    );
    if (!hwnd) return;

    g_fallback_hwnd.store(hwnd);
    if (!g_ui_running.load()) {
        DestroyWindow(hwnd);
        g_fallback_hwnd.store(nullptr);
        return;
    }

    if (MultiplayerEngine::instance().config().show_overlay_on_start) {
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (IsWindow(hwnd)) DestroyWindow(hwnd);
    g_fallback_hwnd.store(nullptr);

    if (g_font) {
        DeleteObject(g_font);
        g_font = nullptr;
    }
    if (g_brush_guard_ok) {
        DeleteObject(g_brush_guard_ok);
        g_brush_guard_ok = nullptr;
    }
    if (g_brush_guard_off) {
        DeleteObject(g_brush_guard_off);
        g_brush_guard_off = nullptr;
    }
}

void ui_thread_main() {
    {
        std::lock_guard<std::mutex> lk(g_ui_lifecycle_mtx);
        if (!g_ui_running.load()) return;
        start_imgui_overlay();
    }

    const ULONGLONG start_ms = GetTickCount64();
    bool overlay_active = false;
    while (g_ui_running.load()) {
        if (is_imgui_overlay_active()) {
            overlay_active = true;
            break;
        }
        if (GetTickCount64() - start_ms >= kOverlayProbeTimeoutMs) break;
        Sleep(100);
    }

    if (!g_ui_running.load()) return;
    if (overlay_active) return;

    // DXGI Present was never observed (e.g. Vulkan/OpenGL): detach overlay hooks
    // and fall back to a Simplified Chinese Unicode Win32 control panel.
    stop_imgui_overlay();
    if (!g_ui_running.load()) return;
    run_fallback_window();
}

} // namespace

void start_ui_thread() {
    std::lock_guard<std::mutex> lk(g_ui_lifecycle_mtx);
    if (g_ui_running.exchange(true)) return;
    g_ui_thread = std::thread(ui_thread_main);
}

void stop_ui_thread() {
    {
        std::lock_guard<std::mutex> lk(g_ui_lifecycle_mtx);
        if (!g_ui_running.exchange(false)) return;
        stop_imgui_overlay();
    }
    HWND hwnd = g_fallback_hwnd.load();
    if (hwnd) PostMessageW(hwnd, WM_DESTROY, 0, 0);
    if (g_ui_thread.joinable()) {
        g_ui_thread.join();
    }
    g_fallback_hwnd.store(nullptr);
}

} // namespace pgmp

#else
namespace pgmp {
void start_ui_thread() {}
void stop_ui_thread() {}
} // namespace pgmp
#endif
