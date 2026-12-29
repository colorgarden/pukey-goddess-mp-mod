// allow: SIZE_OK — single overlay module owns DXGI/D3D12 hooks, CJK font
// loading and the full Simplified Chinese Dear ImGui panel per project spec.

#include "imgui_overlay.hpp"

#include <string>

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #include <windows.h>
  #include <d3d11.h>
  #include <d3d12.h>
  #include <dxgi1_4.h>

  #include "imgui.h"
  #include "imgui_impl_win32.h"
  #include "imgui_impl_dx11.h"
  #include "imgui_impl_dx12.h"

  #include "liquid_glass.hpp"

  #include "config.hpp"
  #include "game_context.hpp"
  #include "game_hooks.hpp"
  #include "pvp/pvp_runtime.hpp"
  #include "save_isolation.hpp"

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
  #include <mutex>
  #include <thread>
  #include <vector>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(
    HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
#endif

namespace pgmp {

namespace {

void replace_all_ascii(std::string& s, const char* from, const char* to) {
    const std::string needle(from);
    const std::string repl(to);
    if (needle.empty()) return;
    size_t pos = 0;
    while ((pos = s.find(needle, pos)) != std::string::npos) {
        s.replace(pos, needle.size(), repl);
        pos += repl.size();
    }
}

} // namespace

std::string localize_net_status(const std::string& raw) {
    if (raw.empty() || raw == "offline") return u8"离线 (单机模式)";
    std::string s = raw;
    replace_all_ascii(s, "[Host]", u8"[房主]");
    replace_all_ascii(s, "[Client]", u8"[客机]");
    replace_all_ascii(s, "[Offline]", u8"[离线]");
    replace_all_ascii(s, "Disconnected", u8"未连接");
    replace_all_ascii(s, "Handshaking", u8"握手同步中");
    replace_all_ascii(s, "Connecting", u8"连接中");
    replace_all_ascii(s, "Connected", u8"已连接");
    replace_all_ascii(s, "Listening", u8"监听中");
    replace_all_ascii(s, "RTT ", u8"延迟 ");
    replace_all_ascii(s, "Peer", u8"对手");
    return s;
}

#ifdef _WIN32

namespace {

// Swapchain / command queue vtable slots (stable COM ABI across Windows & Wine).
constexpr size_t kPresentSlot = 8;
constexpr size_t kResizeBuffersSlot = 13;
constexpr size_t kExecuteCommandListsSlot = 10;

constexpr UINT kMaxQueuedMessages = 1024;
constexpr size_t kMaxLogLines = 300;
constexpr UINT kSrvHeapCapacity = 16;

enum class RenderApi { None, Dx11, Dx12 };

struct PendingMessage {
    UINT msg;
    WPARAM wp;
    LPARAM lp;
};

struct UiState {
    bool config_loaded = false;
    int role = 0;
    std::string host;
    int port = 0;
    std::string player_name;
    bool fair_pvp = true;
    bool save_guard = true;
    int save_mode = 0;
    std::string mp_folder = "SaveGames_MP";
    bool auto_reconnect = true;
    bool glass_enabled = true;
    float glass_blur_radius = 14.0f;
    float glass_refraction_amount = -62.0f;
    float glass_chromatic_aberration = 0.55f;
    float glass_tint_opacity = 0.32f;
    std::string chat;
    std::vector<std::string> logs;
    bool auto_scroll = true;
    bool focus_chat_next = false;
};

struct Dx12State {
    ID3D12Device* device = nullptr;
    ID3D12CommandQueue* queue = nullptr;
    IDXGISwapChain* swapchain = nullptr;
    ID3D12DescriptorHeap* srv_heap = nullptr;
    ID3D12DescriptorHeap* rtv_heap = nullptr;
    UINT srv_inc = 0;
    UINT srv_capacity = 0;
    UINT srv_next = 0;
    UINT rtv_inc = 0;
    UINT rtv_capacity = 0;
    UINT rtv_count_hint = 2;
    ID3D12CommandAllocator* allocator = nullptr;
    ID3D12GraphicsCommandList* cmd_list = nullptr;
    ID3D12Fence* fence = nullptr;
    HANDLE fence_event = nullptr;
    UINT64 fence_value = 0;
    bool backend_initialized = false;
};

struct OverlayState {
    RenderApi api = RenderApi::None;
    HWND bound_hwnd = nullptr;
    bool imgui_context = false;
    bool win32_backend = false;
    ID3D11Device* d11_device = nullptr;
    ID3D11DeviceContext* d11_ctx = nullptr;
    LiquidGlassDX11 glass11;
    LiquidGlassDX12 glass12;
    Dx12State d12;
};

using PresentFn = HRESULT(WINAPI*)(IDXGISwapChain*, UINT, UINT);
using ResizeBuffersFn = HRESULT(WINAPI*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using ExecuteCommandListsFn = void(STDMETHODCALLTYPE*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);
using D3D11CreateDeviceAndSwapChainFn = HRESULT(WINAPI*)(
    IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*,
    UINT, UINT, const DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**,
    ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);

std::mutex g_lifecycle_mtx;
std::mutex g_render_mtx;
std::mutex g_msg_mtx;
std::mutex g_queue_mtx;
std::mutex g_vtable_mtx;

std::thread g_watcher_thread;
bool g_started = false;
UiState g_ui;

OverlayState g_state;
std::deque<PendingMessage> g_msg_queue;
std::vector<LiquidGlassRect> g_glass_rects;
bool g_glass_drew_last_frame = false;

std::atomic<bool> g_stop{false};
std::atomic<bool> g_ready{false};
std::atomic<bool> g_visible{true};
std::atomic<bool> g_overlay_active{false};
std::atomic<bool> g_capture_mouse{false};
std::atomic<bool> g_capture_keyboard{false};

std::atomic<HWND> g_game_hwnd{nullptr};
std::atomic<WNDPROC> g_orig_wndproc{nullptr};

PresentFn g_present_orig = nullptr;
ResizeBuffersFn g_resize_orig = nullptr;
ExecuteCommandListsFn g_execute_orig = nullptr;
void** g_swapchain_vtable = nullptr;
void** g_cmdqueue_vtable = nullptr;

ID3D12CommandQueue* g_captured_queue = nullptr;

struct ChainedInlinePatch {
    bool active = false;
    uint8_t* site = nullptr;
    size_t size = 0;
    uint8_t saved[8] = {};
    void* relay = nullptr;
};

ChainedInlinePatch g_present_inline_patch;
ChainedInlinePatch g_resize_inline_patch;
ChainedInlinePatch g_queue_inline_patch;
bool g_present_vtable_hooked = false;
bool g_resize_vtable_hooked = false;
bool g_queue_vtable_hooked = false;

// ---------------------------------------------------------------------------
// String helpers
// ---------------------------------------------------------------------------

std::string wide_to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()),
                                        nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()),
                        out.data(), len, nullptr, nullptr);
    return out;
}

std::string truncate_utf8(const std::string& s, size_t max_bytes) {
    if (s.size() <= max_bytes) return s;
    size_t cut = max_bytes;
    while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0u) == 0x80u) --cut;
    return s.substr(0, cut);
}

std::string find_cjk_font_path() {
    wchar_t windir[MAX_PATH]{};
    const UINT n = GetWindowsDirectoryW(windir, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return {};
    const wchar_t* candidates[] = {
        L"msyh.ttc", L"msyh.ttf", L"msyhbd.ttc", L"msyhbd.ttf",
        L"simhei.ttf", L"simsun.ttc", L"Deng.ttf", L"simkai.ttf",
    };
    for (const wchar_t* file : candidates) {
        std::wstring full = std::wstring(windir) + L"\\Fonts\\" + file;
        const DWORD attr = GetFileAttributesW(full.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            return wide_to_utf8(full);
        }
    }
    return {};
}

// ---------------------------------------------------------------------------
// ImGui theme + CJK font
// ---------------------------------------------------------------------------

const char* const kUiTexts[] = {
    u8"酒鬼女神的酒诡 · TCP 联机面板  [F8 显隐 | F9 强同步]",
    u8"联机大厅", u8"对局监控", u8"聊天与日志",
    u8"独立联机存档已启用: %s (已重定向 %llu 次) | 成就已隔离",
    u8"只读存档隔离已启用 (已拦截 %llu 次) | 成就已隔离",
    u8"存档隔离未启用 (单机模式)",
    u8"网络:", u8"正在等待对手操作...",
    u8"联机设置", u8"联机模式",
    u8"房间成员", u8"房主", u8"客机", u8"单机",
    u8"本机: %s [%s] (你)",
    u8"对手: %s [已连接] (延迟 %u ms)", u8"未知玩家",
    u8"对手: 等待玩家加入 (监听 0.0.0.0:%u)",
    u8"对手: 等待连接房主 (%s:%u)",
    u8"对手: 无 (单机模式)", u8"房间人数: %d / 2",
    u8"房主 (Host)", u8"客机 (Client)", u8"单机离线 (Offline)",
    u8"房主 IP", u8"端口", u8"玩家昵称",
    u8"联机选项", u8"公平对战 (统一初始金币与灵魂修正)",
    u8"启用联机存档与成就隔离", u8"存档隔离模式",
    u8"独立联机存档目录 (推荐)", u8"严格阻断写入",
    u8"独立存档目录名",
    u8"启动 / 连接", u8"断开联机", u8"强制全量同步 (F9)",
    u8"对局状态", u8"当前回合: %d", u8"游戏阶段: %s", u8"等待对局",
    u8"项目", u8"本机玩家 (你)", u8"联机对手",
    u8"酒精度", u8"爆杯状态", u8"已爆杯!", u8"正常",
    u8"女神规则与牌局",
    u8"当前女神规则: #%d + #%d", u8"当前女神规则: 尚未生效",
    u8"规则槽 %d / %d",
    u8"饮品牌库: %d    手牌: %d    技巧卡: %d    灵魂: %d",
    u8"灵魂被动修正",
    u8"酒量上限 +%d    手牌上限 +%d    免费换规则 +%d    金币倍率 x%.2f",
    u8"自动滚底", u8"清空日志", u8"共 %d 条记录",
    u8"输入聊天内容，回车发送...", u8"发送",
    u8"TCP联机 [F8展开] | 独立存档: ",
    u8"TCP联机 [F8展开] | 存档隔离: 严格阻断",
    u8"TCP联机 [F8展开] | 存档隔离: 未启用",
    u8"离线 (单机模式)", u8"[房主]", u8"[客机]", u8"[离线]",
    u8"未连接", u8"握手同步中", u8"连接中", u8"已连接", u8"监听中",
    u8"延迟 ", u8"对手",
    u8"掉线自动重连 (AutoReconnect)", u8"立即重连",
    u8"连接中断，正在自动重连...", u8"连接中断，请点击 立即重连",
    u8"请先进入游戏（3D 场景）后再开启联机",
    u8"液态玻璃效果", u8"启用液态玻璃特效 (Liquid Glass)",
    u8"模糊半径", u8"折射强度", u8"色散强度", u8"玻璃着色浓度",
    u8"PvP房间与规则", u8"PvP 对战邀请", u8"PvP 本地预览 / 对局",
    u8"开始本地 PvP 预览", u8"客机视角: 仅查看房主下发的房间设置",
    u8"梵", u8"梵金币池", u8"梵侧选杯（保密承诺）:", u8"梵侧付费规则施放:",
    u8"施放 ", u8"金币)", u8"房主/玩家", u8"客机/梵", u8"默认预设",
    u8"经典预设", u8"全解锁预设", u8"对局模式", u8"可解锁饮品", u8"激活卡牌",
};

const char* const kExtraUiGlyphs =
    u8"掉线自动重连立即连接中断正在请点击液态玻璃效果启用特效模糊半径折射强度色散着色浓度";

ImVector<ImWchar> g_glyph_ranges;

void apply_theme() {
    ImGuiStyle& style = ImGui::GetStyle();
    ImVec4* c = style.Colors;

    c[ImGuiCol_Text]                 = ImVec4(0.96f, 0.92f, 0.94f, 1.00f);
    c[ImGuiCol_TextDisabled]         = ImVec4(0.58f, 0.50f, 0.58f, 1.00f);
    c[ImGuiCol_WindowBg]             = ImVec4(0.07f, 0.05f, 0.10f, 0.92f);
    c[ImGuiCol_ChildBg]              = ImVec4(0.09f, 0.06f, 0.12f, 0.65f);
    c[ImGuiCol_PopupBg]              = ImVec4(0.11f, 0.07f, 0.14f, 0.96f);
    c[ImGuiCol_Border]               = ImVec4(0.55f, 0.24f, 0.40f, 0.55f);
    c[ImGuiCol_BorderShadow]         = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    c[ImGuiCol_FrameBg]              = ImVec4(0.18f, 0.10f, 0.16f, 0.90f);
    c[ImGuiCol_FrameBgHovered]       = ImVec4(0.28f, 0.13f, 0.22f, 0.95f);
    c[ImGuiCol_FrameBgActive]        = ImVec4(0.38f, 0.15f, 0.26f, 1.00f);
    c[ImGuiCol_TitleBg]              = ImVec4(0.14f, 0.06f, 0.11f, 0.95f);
    c[ImGuiCol_TitleBgActive]        = ImVec4(0.36f, 0.10f, 0.22f, 0.96f);
    c[ImGuiCol_TitleBgCollapsed]     = ImVec4(0.16f, 0.07f, 0.12f, 0.90f);
    c[ImGuiCol_MenuBarBg]            = ImVec4(0.12f, 0.07f, 0.14f, 0.95f);
    c[ImGuiCol_ScrollbarBg]          = ImVec4(0.08f, 0.05f, 0.10f, 0.60f);
    c[ImGuiCol_ScrollbarGrab]        = ImVec4(0.45f, 0.16f, 0.30f, 0.85f);
    c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.60f, 0.22f, 0.40f, 0.95f);
    c[ImGuiCol_ScrollbarGrabActive]  = ImVec4(0.74f, 0.28f, 0.48f, 1.00f);
    c[ImGuiCol_CheckMark]            = ImVec4(0.95f, 0.42f, 0.62f, 1.00f);
    c[ImGuiCol_SliderGrab]           = ImVec4(0.80f, 0.30f, 0.50f, 1.00f);
    c[ImGuiCol_SliderGrabActive]     = ImVec4(0.95f, 0.42f, 0.62f, 1.00f);
    c[ImGuiCol_Button]               = ImVec4(0.45f, 0.14f, 0.28f, 0.85f);
    c[ImGuiCol_ButtonHovered]        = ImVec4(0.62f, 0.20f, 0.38f, 0.95f);
    c[ImGuiCol_ButtonActive]         = ImVec4(0.75f, 0.28f, 0.46f, 1.00f);
    c[ImGuiCol_Header]               = ImVec4(0.45f, 0.14f, 0.28f, 0.80f);
    c[ImGuiCol_HeaderHovered]        = ImVec4(0.62f, 0.20f, 0.38f, 0.90f);
    c[ImGuiCol_HeaderActive]         = ImVec4(0.70f, 0.24f, 0.42f, 1.00f);
    c[ImGuiCol_Separator]            = ImVec4(0.55f, 0.24f, 0.40f, 0.45f);
    c[ImGuiCol_SeparatorHovered]     = ImVec4(0.72f, 0.30f, 0.50f, 0.76f);
    c[ImGuiCol_SeparatorActive]      = ImVec4(0.90f, 0.38f, 0.60f, 1.00f);
    c[ImGuiCol_Tab]                  = ImVec4(0.25f, 0.10f, 0.19f, 0.90f);
    c[ImGuiCol_TabHovered]           = ImVec4(0.62f, 0.20f, 0.38f, 0.95f);
    c[ImGuiCol_TabSelected]          = ImVec4(0.45f, 0.14f, 0.28f, 1.00f);
    c[ImGuiCol_TabSelectedOverline]  = ImVec4(0.95f, 0.42f, 0.62f, 1.00f);
    c[ImGuiCol_TabDimmed]            = ImVec4(0.19f, 0.08f, 0.15f, 0.85f);
    c[ImGuiCol_TabDimmedSelected]    = ImVec4(0.36f, 0.12f, 0.23f, 0.95f);
    c[ImGuiCol_PlotLines]            = ImVec4(0.78f, 0.34f, 0.56f, 1.00f);
    c[ImGuiCol_PlotHistogram]        = ImVec4(0.72f, 0.26f, 0.48f, 1.00f);
    c[ImGuiCol_TableHeaderBg]        = ImVec4(0.25f, 0.09f, 0.18f, 0.90f);
    c[ImGuiCol_TableBorderStrong]    = ImVec4(0.55f, 0.24f, 0.40f, 0.60f);
    c[ImGuiCol_TableBorderLight]     = ImVec4(0.40f, 0.18f, 0.30f, 0.40f);
    c[ImGuiCol_TableRowBg]           = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    c[ImGuiCol_TableRowBgAlt]        = ImVec4(0.16f, 0.08f, 0.13f, 0.35f);

    style.WindowPadding       = ImVec2(14.0f, 12.0f);
    style.FramePadding        = ImVec2(9.0f, 5.0f);
    style.CellPadding         = ImVec2(8.0f, 5.0f);
    style.ItemSpacing         = ImVec2(10.0f, 7.0f);
    style.ItemInnerSpacing    = ImVec2(8.0f, 5.0f);
    style.ScrollbarSize       = 12.0f;
    style.WindowRounding      = 20.0f;
    style.ChildRounding       = 6.0f;
    style.FrameRounding       = 5.0f;
    style.PopupRounding       = 6.0f;
    style.ScrollbarRounding   = 6.0f;
    style.GrabRounding        = 4.0f;
    style.TabRounding         = 5.0f;
    style.WindowBorderSize    = 1.0f;
    style.FrameBorderSize     = 1.0f;
    style.WindowTitleAlign    = ImVec2(0.0f, 0.5f);
}

void load_cjk_font(ImGuiIO& io) {
    ImFontGlyphRangesBuilder builder;
    builder.AddRanges(io.Fonts->GetGlyphRangesChineseFull());
    for (const char* text : kUiTexts) builder.AddText(text);
    builder.AddText(kExtraUiGlyphs);
    g_glyph_ranges.clear();
    builder.BuildRanges(&g_glyph_ranges);

    ImFont* font = nullptr;
    const std::string path = find_cjk_font_path();
    if (!path.empty()) {
        ImFontConfig cfg;
        cfg.OversampleH = 2;
        cfg.OversampleV = 2;
        cfg.PixelSnapH = true;
        font = io.Fonts->AddFontFromFileTTF(path.c_str(), 17.0f, &cfg, g_glyph_ranges.Data);
    }
    if (!font) {
        ImFontConfig cfg;
        cfg.SizePixels = 17.0f;
        font = io.Fonts->AddFontDefault(&cfg);
    }
    io.FontDefault = font;
}

// ---------------------------------------------------------------------------
// Drawing helpers
// ---------------------------------------------------------------------------

void draw_status_pill(const char* text, ImU32 bg, ImU32 border) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const ImVec2 text_size = ImGui::CalcTextSize(text);
    const float height = text_size.y + 12.0f;
    dl->AddRectFilled(pos, ImVec2(pos.x + width, pos.y + height), bg, 6.0f);
    dl->AddRect(pos, ImVec2(pos.x + width, pos.y + height), border, 6.0f);
    dl->AddText(ImVec2(pos.x + 10.0f, pos.y + (height - text_size.y) * 0.5f),
                IM_COL32(255, 250, 252, 255), text);
    ImGui::Dummy(ImVec2(width, height));
}

bool accent_button(const char* label, const ImVec2& size = ImVec2(0.0f, 0.0f)) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.64f, 0.18f, 0.38f, 0.98f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.80f, 0.26f, 0.48f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.90f, 0.34f, 0.56f, 1.00f));
    const bool clicked = ImGui::Button(label, size);
    ImGui::PopStyleColor(3);
    return clicked;
}

int input_text_resize_callback(ImGuiInputTextCallbackData* data) {
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto* str = static_cast<std::string*>(data->UserData);
        str->resize(static_cast<size_t>(data->BufTextLen));
        data->Buf = const_cast<char*>(str->c_str());
    }
    return 0;
}

bool input_text_string(const char* label, std::string& str,
                       ImGuiInputTextFlags flags = 0) {
    flags |= ImGuiInputTextFlags_CallbackResize;
    if (str.capacity() < 32) str.reserve(32);
    return ImGui::InputText(label, const_cast<char*>(str.c_str()), str.capacity() + 1,
                            flags, input_text_resize_callback, &str);
}

bool input_text_chat(const char* label, std::string& str) {
    if (str.capacity() < 32) str.reserve(32);
    return ImGui::InputTextWithHint(
        label, u8"输入聊天内容，回车发送...",
        const_cast<char*>(str.c_str()), str.capacity() + 1,
        ImGuiInputTextFlags_CallbackResize | ImGuiInputTextFlags_EnterReturnsTrue,
        input_text_resize_callback, &str);
}

void load_ui_state_from_config(const ModConfig& cfg) {
    g_ui.role = (cfg.net.role == Role::Host) ? 0 : (cfg.net.role == Role::Client ? 1 : 2);
    g_ui.host = cfg.net.host;
    g_ui.port = static_cast<int>(cfg.net.port);
    g_ui.player_name = cfg.net.player_name;
    g_ui.fair_pvp = cfg.fair_pvp;
    g_ui.save_guard = cfg.save_guard;
    g_ui.save_mode = (cfg.save_mode == SaveIsolationMode::Block) ? 1 : 0;
    g_ui.mp_folder = cfg.mp_save_folder;
    g_ui.auto_reconnect = cfg.net.auto_reconnect;
    g_ui.config_loaded = true;
}

ModConfig collect_lobby_config(const MultiplayerEngine& engine) {
    ModConfig next = engine.config();
    next.net.role = (g_ui.role == 0) ? Role::Host
                  : (g_ui.role == 1 ? Role::Client : Role::Offline);
    const std::string host = trim_str(g_ui.host);
    if (!host.empty()) next.net.host = host;
    if (g_ui.port > 0 && g_ui.port <= 65535) next.net.port = static_cast<uint16_t>(g_ui.port);
    const std::string name = trim_str(g_ui.player_name);
    if (!name.empty()) next.net.player_name = truncate_utf8(name, 31);
    next.net.auto_reconnect = g_ui.auto_reconnect;
    next.fair_pvp = g_ui.fair_pvp;
    next.save_guard = g_ui.save_guard;
    next.save_mode = (g_ui.save_mode == 1) ? SaveIsolationMode::Block : SaveIsolationMode::Redirect;
    const std::string folder = trim_str(g_ui.mp_folder);
    if (!folder.empty()) next.mp_save_folder = folder;
    return next;
}

void apply_lobby_settings(MultiplayerEngine& engine) {
    engine.apply_and_start_pvp_v3(collect_lobby_config(engine));
}

void queue_overlay_glass_rect(const ImVec2& min, const ImVec2& max,
                              const CornerRadii& radii) {
    if (max.x <= min.x || max.y <= min.y) return;
    LiquidGlassRect rect;
    rect.x0 = min.x;
    rect.y0 = min.y;
    rect.x1 = max.x;
    rect.y1 = max.y;
    rect.radii = radii;
    rect.style.refractionHeight = 20.0f;
    rect.style.refractionAmount = g_ui.glass_refraction_amount;
    rect.style.depthEffect = 0.3f;
    rect.style.chromaticAberration = g_ui.glass_chromatic_aberration;
    rect.style.tint = ImVec4(0.14f, 0.06f, 0.16f, g_ui.glass_tint_opacity);
    rect.style.lighting = GlassLighting{};
    rect.is_circle = false;
    rect.blur_mix = 1.0f;
    rect.opacity = 1.0f;
    g_glass_rects.push_back(rect);
}

void draw_top_bar(const LiveGameSnapshotV2& snap, const ModConfig& cfg, MultiplayerEngine& engine) {
    std::string pill;
    ImU32 bg = IM_COL32(78, 72, 88, 205);
    ImU32 border = IM_COL32(130, 120, 145, 225);
    if (snap.save_guard_active) {
        char buf[384];
        if (cfg.save_mode == SaveIsolationMode::Redirect) {
            std::snprintf(buf, sizeof(buf),
                          u8"独立联机存档已启用: %s (已重定向 %llu 次) | 成就已隔离",
                          cfg.mp_save_folder.c_str(),
                          static_cast<unsigned long long>(engine.redirected_save_op_count()));
            bg = IM_COL32(40, 150, 86, 215);
            border = IM_COL32(96, 220, 148, 235);
        } else {
            const uint64_t blocked = engine.blocked_save_count() + engine.blocked_file_write_count();
            std::snprintf(buf, sizeof(buf),
                          u8"只读存档隔离已启用 (已拦截 %llu 次) | 成就已隔离",
                          static_cast<unsigned long long>(blocked));
            bg = IM_COL32(196, 132, 34, 220);
            border = IM_COL32(255, 196, 96, 240);
        }
        pill = buf;
    } else {
        pill = u8"存档隔离未启用 (单机模式)";
    }
    draw_status_pill(pill.c_str(), bg, border);

    const std::string net =
        pvp::PvpRuntime::instance().is_v3_active()
            ? pvp::PvpRuntime::instance().v3_status_text()
            : localize_net_status(snap.net_status);
    ImGui::TextColored(ImVec4(0.78f, 0.64f, 0.78f, 1.0f), u8"网络:");
    ImGui::SameLine(0.0f, 6.0f);
    ImGui::TextUnformatted(net.c_str());

    if (snap.waiting_peer) {
        std::string wait_text = u8"正在等待对手操作...";
        if (!snap.waiting_reason.empty()) {
            wait_text += " (";
            wait_text += snap.waiting_reason;
            wait_text += ")";
        }
        ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.40f, 1.0f), "%s", wait_text.c_str());
    }
}

void draw_lobby_tab(MultiplayerEngine& engine, const LiveGameSnapshotV2& snap) {
    const ImVec4 section(0.96f, 0.55f, 0.74f, 1.0f);
    const Role ui_role = (g_ui.role == 0) ? Role::Host
                       : (g_ui.role == 1 ? Role::Client : Role::Offline);
    auto& pvp = pvp::PvpRuntime::instance();
    const bool v3_active = pvp.is_v3_active();
    const bool v3_connected = pvp.is_v3_connected();
    const std::string v3_status = pvp.v3_status_text();
    const std::string v3_peer = pvp.v3_peer_name();
    const bool peer_connected = snap.peer_connected || v3_connected;
    const std::string peer_display = !v3_peer.empty() ? v3_peer : snap.peer_name;

    ImGui::TextColored(section, "%s", u8"房间成员");
    {
        const std::string local_name = g_ui.player_name.empty()
            ? snap.local_player_name : g_ui.player_name;
        const char* role_cn = (ui_role == Role::Host) ? u8"房主"
                            : (ui_role == Role::Client ? u8"客机" : u8"单机");
        ImGui::BulletText(u8"本机: %s [%s] (你)", local_name.c_str(), role_cn);
        if (peer_connected) {
            ImGui::BulletText(u8"对手: %s [已连接]",
                              peer_display.empty() ? u8"未知玩家" : peer_display.c_str());
        } else if (v3_active) {
            ImGui::BulletText(u8"对手: %s", u8"等待连接/重连...");
        } else if (ui_role == Role::Host) {
            ImGui::BulletText(u8"对手: 等待启动监听后加入 (端口 %d)", g_ui.port);
        } else if (ui_role == Role::Client) {
            ImGui::BulletText(u8"对手: 等待连接房主 (%s:%d)",
                              g_ui.host.c_str(), g_ui.port);
        } else {
            ImGui::BulletText(u8"对手: 无 (单机模式)");
        }
        const int members = (ui_role == Role::Offline) ? 0 : (peer_connected ? 2 : 1);
        ImGui::TextDisabled(u8"房间人数: %d / 2", members);
    }
    ImGui::TextWrapped(u8"PGMP v3 状态: %s", v3_status.c_str());

    ImGui::Separator();
    ImGui::TextColored(section, "%s", u8"联机设置");
    ImGui::SetNextItemWidth(230.0f);
    ImGui::Combo(u8"联机模式", &g_ui.role,
                 u8"房主 (Host)\0客机 (Client)\0单机离线 (Offline)\0");

    ImGui::SetNextItemWidth(230.0f);
    input_text_string(u8"房主 IP", g_ui.host);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120.0f);
    ImGui::InputInt(u8"端口", &g_ui.port);
    if (g_ui.port < 1) g_ui.port = 1;
    if (g_ui.port > 65535) g_ui.port = 65535;

    ImGui::SetNextItemWidth(230.0f);
    input_text_string(u8"玩家昵称", g_ui.player_name);

    ImGui::Separator();
    ImGui::TextColored(section, "%s", u8"联机选项");
    ImGui::TextDisabled(u8"模式 A/B 与 FairPvP 开局参数在「PvP房间与规则」页签配置");
    ImGui::Checkbox(u8"启用联机存档与成就隔离", &g_ui.save_guard);

    ImGui::BeginDisabled(!g_ui.save_guard);
    ImGui::SetNextItemWidth(300.0f);
    ImGui::Combo(u8"存档隔离模式", &g_ui.save_mode,
                 u8"独立联机存档目录 (推荐)\0严格阻断写入\0");
    if (g_ui.save_mode == 0) {
        ImGui::SetNextItemWidth(230.0f);
        input_text_string(u8"独立存档目录名", g_ui.mp_folder);
    }
    ImGui::EndDisabled();

    ImGui::Separator();
    ImGui::BeginDisabled(g_ui.role == 2);
    if (accent_button(u8"启动 / 连接", ImVec2(140.0f, 0.0f))) {
        apply_lobby_settings(engine);
    }
    if (g_ui.role == 1) {
        ImGui::SameLine();
        if (accent_button(u8"立即重连", ImVec2(120.0f, 0.0f))) {
            apply_lobby_settings(engine);
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(u8"断开联机", ImVec2(110.0f, 0.0f))) {
        engine.disconnect_network();
    }
    ImGui::SameLine();
    if (ImGui::Button(u8"强制全量同步 (F9)", ImVec2(150.0f, 0.0f))) {
        engine.force_resync();
    }

    ImGui::Separator();
    ImGui::TextColored(section, "%s", u8"液态玻璃效果");
    ImGui::Checkbox(u8"启用液态玻璃特效 (Liquid Glass)", &g_ui.glass_enabled);
    ImGui::BeginDisabled(!g_ui.glass_enabled);
    ImGui::SetNextItemWidth(300.0f);
    ImGui::SliderFloat(u8"模糊半径", &g_ui.glass_blur_radius, 0.0f, 40.0f, "%.0f px");
    ImGui::SetNextItemWidth(300.0f);
    ImGui::SliderFloat(u8"折射强度", &g_ui.glass_refraction_amount, -140.0f, 0.0f, "%.0f");
    ImGui::SetNextItemWidth(300.0f);
    ImGui::SliderFloat(u8"色散强度", &g_ui.glass_chromatic_aberration, 0.0f, 1.0f, "%.2f");
    ImGui::SetNextItemWidth(300.0f);
    ImGui::SliderFloat(u8"玻璃着色浓度", &g_ui.glass_tint_opacity, 0.0f, 0.8f, "%.2f");
    ImGui::EndDisabled();
}

void draw_alcohol_cell(int32_t current, int32_t maximum, const ImVec4& color) {
    float frac = (maximum > 0) ? static_cast<float>(current) / static_cast<float>(maximum) : 0.0f;
    if (frac < 0.0f) frac = 0.0f;
    if (frac > 1.0f) frac = 1.0f;
    char label[64];
    std::snprintf(label, sizeof(label), "%d / %d", current, maximum);
    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, color);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.16f, 0.09f, 0.14f, 0.90f));
    ImGui::ProgressBar(frac, ImVec2(-FLT_MIN, 0.0f), label);
    ImGui::PopStyleColor(2);
}

void draw_bust_cell(bool busted) {
    if (busted) {
        ImGui::TextColored(ImVec4(1.0f, 0.38f, 0.44f, 1.0f), "%s", u8"已爆杯!");
    } else {
        ImGui::TextColored(ImVec4(0.55f, 0.90f, 0.65f, 1.0f), "%s", u8"正常");
    }
}

void draw_match_tab(const LiveGameSnapshotV2& snap) {
    const ImVec4 section(0.96f, 0.55f, 0.74f, 1.0f);

    ImGui::TextColored(section, "%s", u8"对局状态");
    ImGui::Text(u8"当前回合: %d", snap.turn);
    ImGui::SameLine(0.0f, 28.0f);
    const std::string phase = snap.state_name.empty() ? std::string(u8"等待对局") : snap.state_name;
    ImGui::Text(u8"游戏阶段: %s", phase.c_str());
    ImGui::Separator();

    if (ImGui::BeginTable("##pgmp_versus", 3,
                          ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg |
                          ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn(u8"项目", ImGuiTableColumnFlags_WidthFixed, 86.0f);
        ImGui::TableSetupColumn(u8"本机玩家 (你)", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(u8"联机对手", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();

        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(u8"酒精度");
        ImGui::TableSetColumnIndex(1);
        draw_alcohol_cell(snap.local_alcohol, snap.local_alcohol_max,
                          ImVec4(0.86f, 0.32f, 0.56f, 1.0f));
        ImGui::TableSetColumnIndex(2);
        draw_alcohol_cell(snap.peer_alcohol, snap.peer_alcohol_max,
                          ImVec4(0.88f, 0.62f, 0.30f, 1.0f));

        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(u8"爆杯状态");
        ImGui::TableSetColumnIndex(1);
        draw_bust_cell(snap.local_busted);
        ImGui::TableSetColumnIndex(2);
        draw_bust_cell(snap.peer_busted);

        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::TextUnformatted("TP");
        ImGui::TableSetColumnIndex(1);
        ImGui::Text("%d", snap.local_tp);
        ImGui::TableSetColumnIndex(2);
        ImGui::Text("%d", snap.peer_tp);

        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::TextUnformatted("LP");
        ImGui::TableSetColumnIndex(1);
        ImGui::Text("%d", snap.local_lp);
        ImGui::TableSetColumnIndex(2);
        ImGui::Text("%d", snap.peer_lp);

        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::TextUnformatted(u8"金币");
        ImGui::TableSetColumnIndex(1);
        ImGui::Text("%d", snap.local_coins);
        ImGui::TableSetColumnIndex(2);
        ImGui::Text("%d", snap.peer_coins);
        ImGui::EndTable();
    }

    ImGui::Separator();
    ImGui::TextColored(section, "%s", u8"女神规则与牌局");
    if (snap.active_fam_rule > 0 || snap.active_fam_rule_partner > 0) {
        ImGui::Text(u8"当前女神规则: #%d + #%d",
                    snap.active_fam_rule, snap.active_fam_rule_partner);
    } else {
        ImGui::TextUnformatted(u8"当前女神规则: 尚未生效");
    }

    float gauge_frac = (snap.fam_rule_gauge_max > 0)
        ? static_cast<float>(snap.fam_rule_gauge) / static_cast<float>(snap.fam_rule_gauge_max)
        : 0.0f;
    if (gauge_frac < 0.0f) gauge_frac = 0.0f;
    if (gauge_frac > 1.0f) gauge_frac = 1.0f;
    char gauge_label[64];
    std::snprintf(gauge_label, sizeof(gauge_label), u8"规则槽 %d / %d",
                  snap.fam_rule_gauge, snap.fam_rule_gauge_max);
    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.58f, 0.36f, 0.86f, 1.0f));
    ImGui::ProgressBar(gauge_frac, ImVec2(-FLT_MIN, 0.0f), gauge_label);
    ImGui::PopStyleColor();

    ImGui::Text(u8"饮品牌库: %d    手牌: %d    技巧卡: %d    灵魂: %d",
                snap.deck_count, snap.hand_count, snap.skill_count, snap.soul_count);

    ImGui::TextColored(section, "%s", u8"灵魂被动修正");
    ImGui::Text(u8"酒量上限 +%d    手牌上限 +%d    免费换规则 +%d    金币倍率 x%.2f",
                snap.soul_modifiers.AlcoholMaxBonus,
                snap.soul_modifiers.HandLimitBonus,
                snap.soul_modifiers.FreeChangeCountBonus,
                snap.soul_modifiers.CoinGainedMultiplier);
}

void draw_chat_tab(MultiplayerEngine& engine) {
    ImGui::Checkbox(u8"自动滚底", &g_ui.auto_scroll);
    ImGui::SameLine();
    if (ImGui::Button(u8"清空日志", ImVec2(96.0f, 0.0f))) {
        g_ui.logs.clear();
    }
    ImGui::SameLine();
    ImGui::TextDisabled(u8"共 %d 条记录", static_cast<int>(g_ui.logs.size()));

    ImGui::BeginChild("##pgmp_log", ImVec2(0.0f, -ImGui::GetFrameHeightWithSpacing() - 6.0f),
                      true, ImGuiWindowFlags_HorizontalScrollbar);
    for (const std::string& line : g_ui.logs) {
        ImVec4 color(0.86f, 0.82f, 0.86f, 1.0f);
        if (line.rfind("[CHAT]", 0) == 0) {
            color = ImVec4(1.0f, 0.62f, 0.80f, 1.0f);
        } else if (line.rfind("[SYNC]", 0) == 0 || line.rfind("[NET]", 0) == 0) {
            color = ImVec4(0.66f, 0.82f, 1.0f, 1.0f);
        } else if (line.rfind("[SAVE]", 0) == 0) {
            color = ImVec4(0.60f, 0.92f, 0.72f, 1.0f);
        } else if (line.rfind("[MOD]", 0) == 0) {
            color = ImVec4(0.95f, 0.82f, 0.55f, 1.0f);
        } else if (line.find("failed") != std::string::npos ||
                   line.rfind("[ERROR]", 0) == 0) {
            color = ImVec4(1.0f, 0.50f, 0.50f, 1.0f);
        }
        ImGui::PushStyleColor(ImGuiCol_Text, color);
        ImGui::TextUnformatted(line.c_str());
        ImGui::PopStyleColor();
    }
    if (g_ui.auto_scroll) ImGui::SetScrollHereY(1.0f);
    ImGui::EndChild();

    if (g_ui.focus_chat_next) {
        ImGui::SetKeyboardFocusHere();
        g_ui.focus_chat_next = false;
    }
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 86.0f);
    const bool enter = input_text_chat("##pgmp_chat", g_ui.chat);
    ImGui::SameLine();
    const bool clicked = ImGui::Button(u8"发送", ImVec2(76.0f, 0.0f));
    if ((enter || clicked) && !g_ui.chat.empty()) {
        engine.send_chat(g_ui.chat);
        g_ui.chat.clear();
        g_ui.focus_chat_next = true;
    }
}

void draw_main_panel(MultiplayerEngine& engine) {
    const LiveGameSnapshotV2 snap = engine.snapshot();
    const ModConfig cfg = engine.config();

    ImGui::SetNextWindowSize(ImVec2(600.0f, 700.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(480.0f, 380.0f), ImVec2(FLT_MAX, FLT_MAX));
    ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f), ImGuiCond_FirstUseEver);

    const bool glass_bg = g_ui.glass_enabled && g_glass_drew_last_frame;
    if (glass_bg) {
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.07f, 0.05f, 0.10f, 0.0f));
        ImGui::PushStyleColor(ImGuiCol_TitleBg, ImVec4(0.07f, 0.05f, 0.10f, 0.0f));
        ImGui::PushStyleColor(ImGuiCol_TitleBgActive, ImVec4(0.07f, 0.05f, 0.10f, 0.0f));
        ImGui::PushStyleColor(ImGuiCol_TitleBgCollapsed, ImVec4(0.07f, 0.05f, 0.10f, 0.0f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    }

    bool open = true;
    const ImGuiWindowFlags flags = ImGuiWindowFlags_None;
    if (ImGui::Begin(u8"酒鬼女神的酒诡 · TCP 联机面板  [F8 显隐 | F9 强同步]###PGMP_OVERLAY",
                     &open, flags)) {
        if (g_ui.glass_enabled) {
            const ImVec2 wpos = ImGui::GetWindowPos();
            const ImVec2 wsize = ImGui::GetWindowSize();
            queue_overlay_glass_rect(wpos, ImVec2(wpos.x + wsize.x, wpos.y + wsize.y),
                                     CornerRadii::all(20.0f));
        }
        draw_top_bar(snap, cfg, engine);
        ImGui::Separator();
        if (ImGui::BeginTabBar("##pgmp_tabs")) {
            if (ImGui::BeginTabItem(u8"联机大厅")) {
                draw_lobby_tab(engine, snap);
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem(u8"对局监控")) {
                draw_match_tab(snap);
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem(u8"聊天与日志")) {
                draw_chat_tab(engine);
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem(u8"PvP房间与规则")) {
                const bool is_host = (g_ui.role != 1);
                pvp::PvpRuntime::instance().render_imgui_pvp_tab(is_host);
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
    }
    ImGui::End();
    if (glass_bg) ImGui::PopStyleColor(5);
    if (!open) g_visible.store(false);
}

void draw_mini_pill() {
    ImGuiIO& io = ImGui::GetIO();
    const ModConfig cfg = MultiplayerEngine::instance().config();
    std::string text;
    if (cfg.save_guard && cfg.save_mode == SaveIsolationMode::Redirect) {
        text = u8"TCP联机 [F8展开] | 独立存档: " + cfg.mp_save_folder;
    } else if (cfg.save_guard) {
        text = u8"TCP联机 [F8展开] | 存档隔离: 严格阻断";
    } else {
        text = u8"TCP联机 [F8展开] | 存档隔离: 未启用";
    }

    const bool glass_bg = g_ui.glass_enabled && g_glass_drew_last_frame;
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 16.0f, 16.0f),
                            ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    if (!glass_bg) ImGui::SetNextWindowBgAlpha(0.72f);
    if (glass_bg) {
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.07f, 0.05f, 0.10f, 0.0f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    }
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                   ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin("###PGMP_MINI", nullptr, flags)) {
        if (g_ui.glass_enabled) {
            const ImVec2 wpos = ImGui::GetWindowPos();
            const ImVec2 wsize = ImGui::GetWindowSize();
            queue_overlay_glass_rect(wpos, ImVec2(wpos.x + wsize.x, wpos.y + wsize.y),
                                     CornerRadii::all(14.0f));
        }
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.98f, 0.82f, 0.90f, 0.95f));
        ImGui::TextUnformatted(text.c_str());
        ImGui::PopStyleColor();
    }
    ImGui::End();
    if (glass_bg) ImGui::PopStyleColor(2);
}

void draw_overlay_ui() {
    g_glass_rects.clear();
    MultiplayerEngine& engine = MultiplayerEngine::instance();
    const std::vector<std::string> fresh = engine.drain_recent_logs();
    for (const std::string& line : fresh) {
        g_ui.logs.push_back(line);
    }
    if (g_ui.logs.size() > kMaxLogLines) {
        g_ui.logs.erase(g_ui.logs.begin(),
                        g_ui.logs.begin() + static_cast<std::ptrdiff_t>(g_ui.logs.size() - kMaxLogLines));
    }
    if (!g_ui.config_loaded) {
        load_ui_state_from_config(engine.config());
    }
    if (g_visible.load()) {
        draw_main_panel(engine);
    } else {
        draw_mini_pill();
    }
    pvp::PvpRuntime::instance().render_imgui_duel_hud_overlay();
}

// ---------------------------------------------------------------------------
// Input message queue (filled by WndProc, drained on render thread)
// ---------------------------------------------------------------------------

void drain_messages_into_imgui() {
    std::deque<PendingMessage> local;
    {
        std::lock_guard<std::mutex> lk(g_msg_mtx);
        local.swap(g_msg_queue);
    }
    HWND hwnd = g_game_hwnd.load();
    if (!hwnd) return;
    for (const PendingMessage& m : local) {
        ImGui_ImplWin32_WndProcHandler(hwnd, m.msg, m.wp, m.lp);
    }
}

// ---------------------------------------------------------------------------
// ImGui context + renderer lifecycle
// ---------------------------------------------------------------------------

void wait_dx12_gpu_locked() {
    Dx12State& d = g_state.d12;
    if (!d.fence || !d.queue || d.fence_value == 0) return;
    if (d.fence->GetCompletedValue() < d.fence_value && d.fence_event) {
        d.fence->SetEventOnCompletion(d.fence_value, d.fence_event);
        WaitForSingleObject(d.fence_event, 2000);
    }
}

void release_dx12_locked() {
    Dx12State& d = g_state.d12;
    wait_dx12_gpu_locked();
    if (d.cmd_list) { d.cmd_list->Release(); d.cmd_list = nullptr; }
    if (d.allocator) { d.allocator->Release(); d.allocator = nullptr; }
    if (d.fence) { d.fence->Release(); d.fence = nullptr; }
    if (d.fence_event) { CloseHandle(d.fence_event); d.fence_event = nullptr; }
    if (d.rtv_heap) { d.rtv_heap->Release(); d.rtv_heap = nullptr; }
    if (d.srv_heap) { d.srv_heap->Release(); d.srv_heap = nullptr; }
    if (d.queue) { d.queue->Release(); d.queue = nullptr; }
    if (d.swapchain) { d.swapchain->Release(); d.swapchain = nullptr; }
    if (d.device) { d.device->Release(); d.device = nullptr; }
    d.srv_inc = 0;
    d.srv_capacity = 0;
    d.srv_next = 0;
    d.rtv_inc = 0;
    d.rtv_capacity = 0;
    d.rtv_count_hint = 2;
    d.fence_value = 0;
    d.backend_initialized = false;
}

void shutdown_imgui_locked() {
    g_ready.store(false);
    if (g_state.d12.backend_initialized) {
        ImGui_ImplDX12_Shutdown();
        g_state.d12.backend_initialized = false;
    }
    if (g_state.api == RenderApi::Dx11 && g_state.d11_device) {
        ImGui_ImplDX11_Shutdown();
    }
    if (g_state.win32_backend) {
        ImGui_ImplWin32_Shutdown();
        g_state.win32_backend = false;
    }
    if (g_state.imgui_context) {
        ImGui::DestroyContext();
        g_state.imgui_context = false;
    }
    wait_dx12_gpu_locked();
    g_state.glass11.shutdown();
    g_state.glass12.shutdown();
    g_glass_drew_last_frame = false;
    if (g_state.d11_device) { g_state.d11_device->Release(); g_state.d11_device = nullptr; }
    if (g_state.d11_ctx) { g_state.d11_ctx->Release(); g_state.d11_ctx = nullptr; }
    release_dx12_locked();
    g_state.api = RenderApi::None;
    g_state.bound_hwnd = nullptr;
    g_capture_mouse.store(false);
    g_capture_keyboard.store(false);
}

bool create_imgui_context_and_platform() {
    HWND hwnd = g_game_hwnd.load();
    if (!hwnd || !IsWindow(hwnd)) return false;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    static std::string s_imgui_ini_path;
    if (s_imgui_ini_path.empty()) {
        wchar_t exe_path[MAX_PATH]{};
        const DWORD n = GetModuleFileNameW(nullptr, exe_path, MAX_PATH);
        std::wstring dir = (n > 0 && n < MAX_PATH) ? std::wstring(exe_path, n) : std::wstring();
        const size_t slash = dir.find_last_of(L"\\/");
        if (slash != std::wstring::npos) dir.resize(slash + 1);
        dir += L"pukey_imgui.ini";
        s_imgui_ini_path = wide_to_utf8(dir);
    }
    io.IniFilename = s_imgui_ini_path.empty() ? nullptr : s_imgui_ini_path.c_str();
    io.LogFilename = nullptr;
    apply_theme();
    load_cjk_font(io);
    if (!ImGui_ImplWin32_Init(hwnd)) {
        ImGui::DestroyContext();
        return false;
    }
    g_state.imgui_context = true;
    g_state.win32_backend = true;
    g_state.bound_hwnd = hwnd;
    {
        std::lock_guard<std::mutex> lk(g_msg_mtx);
        g_msg_queue.clear();
    }
    g_ready.store(true);
    return true;
}

bool init_imgui_dx11_locked(ID3D11Device* dev, ID3D11DeviceContext* ctx) {
    shutdown_imgui_locked();
    if (!create_imgui_context_and_platform()) return false;
    if (!ImGui_ImplDX11_Init(dev, ctx)) {
        shutdown_imgui_locked();
        return false;
    }
    dev->AddRef();
    ctx->AddRef();
    g_state.d11_device = dev;
    g_state.d11_ctx = ctx;
    g_state.api = RenderApi::Dx11;
    g_state.glass11.init(dev, ctx);
    g_glass_drew_last_frame = false;
    return true;
}

void dx12_srv_alloc_cb(ImGui_ImplDX12_InitInfo*, D3D12_CPU_DESCRIPTOR_HANDLE* out_cpu,
                       D3D12_GPU_DESCRIPTOR_HANDLE* out_gpu) {
    Dx12State& d = g_state.d12;
    UINT idx = d.srv_next++;
    if (idx >= d.srv_capacity) idx = 0;
    D3D12_CPU_DESCRIPTOR_HANDLE cpu = d.srv_heap->GetCPUDescriptorHandleForHeapStart();
    cpu.ptr += static_cast<SIZE_T>(idx) * d.srv_inc;
    D3D12_GPU_DESCRIPTOR_HANDLE gpu = d.srv_heap->GetGPUDescriptorHandleForHeapStart();
    gpu.ptr += static_cast<UINT64>(idx) * d.srv_inc;
    *out_cpu = cpu;
    *out_gpu = gpu;
}

void dx12_srv_free_cb(ImGui_ImplDX12_InitInfo*, D3D12_CPU_DESCRIPTOR_HANDLE,
                      D3D12_GPU_DESCRIPTOR_HANDLE) {}

bool create_dx12_rtv_heap_locked(UINT count) {
    Dx12State& d = g_state.d12;
    if (!d.device) return false;
    if (d.rtv_heap) {
        d.rtv_heap->Release();
        d.rtv_heap = nullptr;
    }
    if (count < 2) count = 2;
    D3D12_DESCRIPTOR_HEAP_DESC desc{};
    desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    desc.NumDescriptors = count;
    desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    if (FAILED(d.device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&d.rtv_heap))) || !d.rtv_heap) {
        return false;
    }
    d.rtv_inc = d.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    d.rtv_capacity = count;
    d.rtv_count_hint = count;
    return true;
}

bool create_dx12_srv_heap_locked() {
    Dx12State& d = g_state.d12;
    if (!d.device) return false;
    if (d.srv_heap) {
        d.srv_heap->Release();
        d.srv_heap = nullptr;
    }
    D3D12_DESCRIPTOR_HEAP_DESC desc{};
    desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    desc.NumDescriptors = kSrvHeapCapacity;
    desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(d.device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&d.srv_heap))) || !d.srv_heap) {
        return false;
    }
    d.srv_inc = d.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    d.srv_capacity = kSrvHeapCapacity;
    d.srv_next = 0;
    return true;
}

bool init_imgui_dx12_locked(IDXGISwapChain* sc, ID3D12Device* dev, ID3D12CommandQueue* queue) {
    shutdown_imgui_locked();
    if (!create_imgui_context_and_platform()) return false;

    DXGI_SWAP_CHAIN_DESC sd{};
    if (FAILED(sc->GetDesc(&sd))) {
        shutdown_imgui_locked();
        return false;
    }

    Dx12State& d = g_state.d12;
    d.device = dev;
    dev->AddRef();
    d.queue = queue;
    queue->AddRef();
    d.swapchain = sc;
    sc->AddRef();
    d.rtv_count_hint = sd.BufferCount > 0 ? sd.BufferCount : 2;

    bool ok = create_dx12_srv_heap_locked() && create_dx12_rtv_heap_locked(d.rtv_count_hint);
    if (ok) {
        D3D12_COMMAND_QUEUE_DESC qd = queue->GetDesc();
        if (FAILED(dev->CreateCommandAllocator(qd.Type, IID_PPV_ARGS(&d.allocator))) || !d.allocator) {
            ok = false;
        }
    }
    if (ok) {
        if (FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, d.allocator,
                                          nullptr, IID_PPV_ARGS(&d.cmd_list))) || !d.cmd_list) {
            ok = false;
        } else {
            d.cmd_list->Close();
        }
    }
    if (ok) {
        if (FAILED(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&d.fence))) || !d.fence) {
            ok = false;
        }
    }
    if (ok) {
        d.fence_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!d.fence_event) ok = false;
    }
    if (!ok) {
        shutdown_imgui_locked();
        return false;
    }

    ImGui_ImplDX12_InitInfo info;
    info.Device = dev;
    info.CommandQueue = queue;
    info.NumFramesInFlight = 2;
    info.RTVFormat = sd.BufferDesc.Format != DXGI_FORMAT_UNKNOWN
        ? sd.BufferDesc.Format : DXGI_FORMAT_R8G8B8A8_UNORM;
    info.DSVFormat = DXGI_FORMAT_UNKNOWN;
    info.UserData = nullptr;
    info.SrvDescriptorHeap = d.srv_heap;
    info.SrvDescriptorAllocFn = dx12_srv_alloc_cb;
    info.SrvDescriptorFreeFn = dx12_srv_free_cb;
    if (!ImGui_ImplDX12_Init(&info)) {
        shutdown_imgui_locked();
        return false;
    }
    d.backend_initialized = true;
    g_state.api = RenderApi::Dx12;
    g_state.glass12.init(dev);
    g_glass_drew_last_frame = false;
    return true;
}

void render_dx11_locked(IDXGISwapChain* sc, ID3D11Device* dev) {
    ID3D11DeviceContext* ctx = nullptr;
    dev->GetImmediateContext(&ctx);
    if (!ctx) return;

    if (!g_state.imgui_context || g_state.api != RenderApi::Dx11 ||
        g_state.d11_device != dev || g_state.bound_hwnd != g_game_hwnd.load()) {
        if (!init_imgui_dx11_locked(dev, ctx)) {
            ctx->Release();
            return;
        }
    }

    drain_messages_into_imgui();
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    ImGuiIO& io = ImGui::GetIO();
    draw_overlay_ui();
    const bool expanded = g_visible.load();
    g_capture_mouse.store(expanded && io.WantCaptureMouse);
    g_capture_keyboard.store(expanded && io.WantCaptureKeyboard);
    ImGui::Render();

    ImDrawData* dd = ImGui::GetDrawData();
    if (dd && dd->Valid && dd->DisplaySize.x > 0.0f && dd->DisplaySize.y > 0.0f) {
        ID3D11Texture2D* backbuffer = nullptr;
        if (SUCCEEDED(sc->GetBuffer(0, IID_PPV_ARGS(&backbuffer))) && backbuffer) {
            ID3D11RenderTargetView* rtv = nullptr;
            if (SUCCEEDED(dev->CreateRenderTargetView(backbuffer, nullptr, &rtv)) && rtv) {
                ID3D11RenderTargetView* old_rtv = nullptr;
                ID3D11DepthStencilView* old_dsv = nullptr;
                ctx->OMGetRenderTargets(1, &old_rtv, &old_dsv);
                ctx->OMSetRenderTargets(1, &rtv, nullptr);
                bool glass_ok = false;
                if (g_ui.glass_enabled && !g_glass_rects.empty()) {
                    GlassBackdropStyle backdrop;
                    backdrop.blurRadius = g_ui.glass_blur_radius;
                    backdrop.quality = GlassQuality::Full;
                    glass_ok = g_state.glass11.render(backbuffer, rtv, g_glass_rects, backdrop);
                }
                g_glass_drew_last_frame = glass_ok;
                ImGui_ImplDX11_RenderDrawData(dd);
                if (old_rtv) {
                    ctx->OMSetRenderTargets(1, &old_rtv, old_dsv);
                } else {
                    ctx->OMSetRenderTargets(0, nullptr, old_dsv);
                }
                if (old_rtv) old_rtv->Release();
                if (old_dsv) old_dsv->Release();
                rtv->Release();
            }
            backbuffer->Release();
        }
    }
    ctx->Release();
    g_overlay_active.store(true);
}

ID3D12CommandQueue* acquire_dx12_queue_for_device(ID3D12Device* device) {
    std::lock_guard<std::mutex> lk(g_queue_mtx);
    if (!g_captured_queue) return nullptr;
    ID3D12Device* qdev = nullptr;
    if (FAILED(g_captured_queue->GetDevice(IID_PPV_ARGS(&qdev))) || qdev != device) {
        if (qdev) qdev->Release();
        g_captured_queue->Release();
        g_captured_queue = nullptr;
        return nullptr;
    }
    qdev->Release();
    g_captured_queue->AddRef();
    return g_captured_queue;
}

void render_dx12_locked(IDXGISwapChain* sc, ID3D12Device* dev) {
    ID3D12CommandQueue* queue = acquire_dx12_queue_for_device(dev);
    if (!queue) return;

    if (!g_state.imgui_context || g_state.api != RenderApi::Dx12 ||
        g_state.d12.device != dev || g_state.d12.swapchain != sc ||
        g_state.bound_hwnd != g_game_hwnd.load()) {
        if (!init_imgui_dx12_locked(sc, dev, queue)) {
            queue->Release();
            return;
        }
    }

    Dx12State& d = g_state.d12;
    if (!d.rtv_heap && !create_dx12_rtv_heap_locked(d.rtv_count_hint)) {
        queue->Release();
        return;
    }

    wait_dx12_gpu_locked();
    drain_messages_into_imgui();
    ImGui_ImplDX12_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    ImGuiIO& io = ImGui::GetIO();
    draw_overlay_ui();
    const bool expanded = g_visible.load();
    g_capture_mouse.store(expanded && io.WantCaptureMouse);
    g_capture_keyboard.store(expanded && io.WantCaptureKeyboard);
    ImGui::Render();

    ImDrawData* dd = ImGui::GetDrawData();
    if (dd && dd->Valid && dd->DisplaySize.x > 0.0f && dd->DisplaySize.y > 0.0f &&
        d.allocator && d.cmd_list && d.rtv_heap && d.srv_heap) {
        UINT index = 0;
        IDXGISwapChain3* sc3 = nullptr;
        if (SUCCEEDED(sc->QueryInterface(IID_PPV_ARGS(&sc3))) && sc3) {
            index = sc3->GetCurrentBackBufferIndex();
            sc3->Release();
        }
        if (index >= d.rtv_capacity) index = 0;

        ID3D12Resource* backbuffer = nullptr;
        if (SUCCEEDED(sc->GetBuffer(index, IID_PPV_ARGS(&backbuffer))) && backbuffer) {
            D3D12_CPU_DESCRIPTOR_HANDLE rtv = d.rtv_heap->GetCPUDescriptorHandleForHeapStart();
            rtv.ptr += static_cast<SIZE_T>(index) * d.rtv_inc;
            dev->CreateRenderTargetView(backbuffer, nullptr, rtv);

            if (SUCCEEDED(d.allocator->Reset()) &&
                SUCCEEDED(d.cmd_list->Reset(d.allocator, nullptr))) {
                D3D12_RESOURCE_BARRIER barrier{};
                barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
                barrier.Transition.pResource = backbuffer;
                barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
                barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
                d.cmd_list->ResourceBarrier(1, &barrier);

                ID3D12DescriptorHeap* heaps[1] = { d.srv_heap };
                d.cmd_list->SetDescriptorHeaps(1, heaps);
                d.cmd_list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
                bool glass_ok = false;
                if (g_ui.glass_enabled && !g_glass_rects.empty()) {
                    GlassBackdropStyle backdrop;
                    backdrop.blurRadius = g_ui.glass_blur_radius;
                    backdrop.quality = GlassQuality::Full;
                    glass_ok = g_state.glass12.render(d.cmd_list, backbuffer, rtv,
                                                      g_glass_rects, backdrop);
                    if (glass_ok) {
                        d.cmd_list->SetDescriptorHeaps(1, heaps);
                        d.cmd_list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
                    }
                }
                g_glass_drew_last_frame = glass_ok;
                ImGui_ImplDX12_RenderDrawData(dd, d.cmd_list);

                barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
                barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
                d.cmd_list->ResourceBarrier(1, &barrier);

                if (SUCCEEDED(d.cmd_list->Close())) {
                    ID3D12CommandList* lists[1] = { d.cmd_list };
                    d.queue->ExecuteCommandLists(1, lists);
                    if (d.fence) {
                        ++d.fence_value;
                        d.queue->Signal(d.fence, d.fence_value);
                    }
                }
            }
            backbuffer->Release();
        }
    }
    queue->Release();
    g_overlay_active.store(true);
}

// ---------------------------------------------------------------------------
// COM vtable hooks (safe across Windows 10/11, DXVK and VKD3D-Proton)
// ---------------------------------------------------------------------------

LRESULT CALLBACK overlay_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

// Steam GameOverlayRenderer 在 swapchain 创建时会给 vtable 指向的函数入口
// 安装 inline hook（e9 rel32 或 ff 25 间接跳转）。若我们只替换 vtable 槽，
// Steam 随后会再 inline hook 我们的 detour，并把真实 Present 的 trampoline
// 覆盖成我们函数序言处的 trampoline，二者互调直至栈溢出。因此当入口已经
// 被内联跳转过时，改为在该跳转上叠加 detour：先渲染我们的 overlay，再把
// 调用转发给原 hook，由它经原始 trampoline 调回真正的 Present。

void undo_chained_inline_patch(ChainedInlinePatch& patch) {
    if (!patch.active) return;
    DWORD old_protect = 0;
    if (VirtualProtect(patch.site, patch.size, PAGE_EXECUTE_READWRITE, &old_protect)) {
        memcpy(patch.site, patch.saved, patch.size);
        VirtualProtect(patch.site, patch.size, old_protect, &old_protect);
        FlushInstructionCache(GetCurrentProcess(), patch.site, patch.size);
    }
    if (patch.relay) VirtualFree(patch.relay, 0, MEM_RELEASE);
    patch = ChainedInlinePatch{};
}

void* alloc_exec_relay_near(void* near_addr, void* target) {
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    const uintptr_t granularity = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000;
    const uintptr_t page_size = si.dwPageSize ? si.dwPageSize : 0x1000;
    const uintptr_t min_addr = reinterpret_cast<uintptr_t>(si.lpMinimumApplicationAddress);
    const uintptr_t max_addr = reinterpret_cast<uintptr_t>(si.lpMaximumApplicationAddress);
    const uintptr_t center = reinterpret_cast<uintptr_t>(near_addr) & ~(granularity - 1);
    const uintptr_t max_delta = 0x70000000ULL;
    for (uintptr_t delta = granularity; delta < max_delta; delta += granularity) {
        const uintptr_t candidates[2] = {center + delta, center - delta};
        for (int i = 0; i < 2; ++i) {
            if (i == 1 && center <= delta) continue;
            const uintptr_t addr = candidates[i];
            if (addr < min_addr || addr > max_addr || addr + page_size > max_addr) continue;
            void* mem = VirtualAlloc(reinterpret_cast<void*>(addr), page_size,
                                     MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
            if (!mem) continue;
            uint8_t* p = reinterpret_cast<uint8_t*>(mem);
            p[0] = 0xff; p[1] = 0x25; p[2] = 0; p[3] = 0; p[4] = 0; p[5] = 0;
            memcpy(p + 6, &target, sizeof(target));
            FlushInstructionCache(GetCurrentProcess(), p, 14);
            return mem;
        }
    }
    return nullptr;
}

bool hook_chained_function(void* fn, void* replacement, void** out_next,
                           ChainedInlinePatch* out_patch) {
    if (!fn || !replacement || !out_next || !out_patch) return false;
    auto* bytes = static_cast<uint8_t*>(fn);
    if (bytes[0] == 0xe9) {
        int32_t rel = 0;
        memcpy(&rel, bytes + 1, sizeof(rel));
        void* next = bytes + 5 + rel;
        int64_t rel_to_repl = static_cast<int64_t>(
            reinterpret_cast<intptr_t>(replacement) - reinterpret_cast<intptr_t>(bytes + 5));
        void* relay = nullptr;
        if (rel_to_repl < -2147483648LL || rel_to_repl > 2147483647LL) {
            relay = alloc_exec_relay_near(bytes, replacement);
            if (!relay) return false;
            rel_to_repl = static_cast<int64_t>(
                reinterpret_cast<intptr_t>(relay) - reinterpret_cast<intptr_t>(bytes + 5));
            if (rel_to_repl < -2147483648LL || rel_to_repl > 2147483647LL) {
                VirtualFree(relay, 0, MEM_RELEASE);
                return false;
            }
        }
        uint8_t code[5] = {0xe9, 0, 0, 0, 0};
        const int32_t rel32 = static_cast<int32_t>(rel_to_repl);
        memcpy(code + 1, &rel32, sizeof(rel32));
        DWORD old_protect = 0;
        if (!VirtualProtect(bytes, sizeof(code), PAGE_EXECUTE_READWRITE, &old_protect)) {
            if (relay) VirtualFree(relay, 0, MEM_RELEASE);
            return false;
        }
        out_patch->active = true;
        out_patch->site = bytes;
        out_patch->size = sizeof(code);
        memcpy(out_patch->saved, bytes, sizeof(code));
        out_patch->relay = relay;
        memcpy(bytes, code, sizeof(code));
        VirtualProtect(bytes, sizeof(code), old_protect, &old_protect);
        FlushInstructionCache(GetCurrentProcess(), bytes, sizeof(code));
        *out_next = next;
        return true;
    }
    if (bytes[0] == 0xff && bytes[1] == 0x25) {
        int32_t disp = 0;
        memcpy(&disp, bytes + 2, sizeof(disp));
        auto** slot = reinterpret_cast<void**>(bytes + 6 + disp);
        void* current = *slot;
        if (!current) return false;
        DWORD old_protect = 0;
        if (!VirtualProtect(slot, sizeof(void*), PAGE_EXECUTE_READWRITE, &old_protect)) {
            return false;
        }
        out_patch->active = true;
        out_patch->site = reinterpret_cast<uint8_t*>(slot);
        out_patch->size = sizeof(void*);
        memcpy(out_patch->saved, slot, sizeof(void*));
        *slot = replacement;
        VirtualProtect(slot, sizeof(void*), old_protect, &old_protect);
        FlushInstructionCache(GetCurrentProcess(), bytes, 6);
        *out_next = current;
        return true;
    }
    return false;
}

thread_local bool g_tls_in_present = false;
thread_local bool g_tls_in_resize_buffers = false;
thread_local bool g_tls_in_execute_command_lists = false;

HRESULT WINAPI present_detour(IDXGISwapChain* sc, UINT sync_interval, UINT flags) {
    if (g_tls_in_present) return S_OK;
    g_tls_in_present = true;
    struct PresentScopeGuard {
        ~PresentScopeGuard() { g_tls_in_present = false; }
    } scope_guard;
    if (!g_stop.load() && sc) {
        std::lock_guard<std::mutex> lk(g_render_mtx);
        if (!g_stop.load()) {
            ID3D12Device* d12 = nullptr;
            if (SUCCEEDED(sc->GetDevice(__uuidof(ID3D12Device),
                                        reinterpret_cast<void**>(&d12))) && d12) {
                render_dx12_locked(sc, d12);
                d12->Release();
            } else {
                ID3D11Device* d11 = nullptr;
                if (SUCCEEDED(sc->GetDevice(__uuidof(ID3D11Device),
                                            reinterpret_cast<void**>(&d11))) && d11) {
                    render_dx11_locked(sc, d11);
                    d11->Release();
                }
            }
        }
    }
    PresentFn orig = g_present_orig;
    return orig ? orig(sc, sync_interval, flags) : E_FAIL;
}

HRESULT WINAPI resize_buffers_detour(IDXGISwapChain* sc, UINT buffer_count, UINT width,
                                     UINT height, DXGI_FORMAT format, UINT flags) {
    if (g_tls_in_resize_buffers) return S_OK;
    g_tls_in_resize_buffers = true;
    struct ResizeScopeGuard {
        ~ResizeScopeGuard() { g_tls_in_resize_buffers = false; }
    } scope_guard;
    if (!g_stop.load()) {
        std::lock_guard<std::mutex> lk(g_render_mtx);
        if (g_state.api == RenderApi::Dx12) {
            wait_dx12_gpu_locked();
            g_state.glass12.on_resize();
            Dx12State& d = g_state.d12;
            if (d.rtv_heap) {
                d.rtv_heap->Release();
                d.rtv_heap = nullptr;
                d.rtv_capacity = 0;
            }
            d.rtv_count_hint = buffer_count > 0 ? buffer_count : 2;
        }
        g_state.glass11.on_resize();
    }
    ResizeBuffersFn orig = g_resize_orig;
    return orig ? orig(sc, buffer_count, width, height, format, flags) : E_FAIL;
}

void STDMETHODCALLTYPE execute_command_lists_detour(ID3D12CommandQueue* queue,
                                                    UINT num_lists,
                                                    ID3D12CommandList* const* lists) {
    if (g_tls_in_execute_command_lists) return;
    g_tls_in_execute_command_lists = true;
    struct ExecuteScopeGuard {
        ~ExecuteScopeGuard() { g_tls_in_execute_command_lists = false; }
    } scope_guard;
    if (queue && !g_stop.load()) {
        const D3D12_COMMAND_QUEUE_DESC desc = queue->GetDesc();
        if (desc.Type == D3D12_COMMAND_LIST_TYPE_DIRECT) {
            std::lock_guard<std::mutex> lk(g_queue_mtx);
            if (!g_captured_queue) {
                queue->AddRef();
                g_captured_queue = queue;
            }
        }
    }
    ExecuteCommandListsFn orig = g_execute_orig;
    if (orig) orig(queue, num_lists, lists);
}

bool patch_vtable_slot(void** slot, void* replacement, void** original) {
    if (!slot) return false;
    DWORD old_protect = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old_protect)) return false;
    if (original && *original == nullptr) *original = *slot;
    *slot = replacement;
    VirtualProtect(slot, sizeof(void*), old_protect, &old_protect);
    FlushInstructionCache(GetCurrentProcess(), slot, sizeof(void*));
    return true;
}

bool restore_vtable_slot(void** slot, void* expected, void* original) {
    if (!slot || !original) return false;
    DWORD old_protect = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old_protect)) return false;
    bool restored = false;
    if (*slot == expected) {
        *slot = original;
        restored = true;
    }
    VirtualProtect(slot, sizeof(void*), old_protect, &old_protect);
    if (restored) FlushInstructionCache(GetCurrentProcess(), slot, sizeof(void*));
    return restored;
}

bool install_swapchain_hooks_from_vtable(void** vtable) {
    std::lock_guard<std::mutex> lk(g_vtable_mtx);
    if (!vtable) return false;
    if (g_present_inline_patch.active || g_present_vtable_hooked) {
        return g_resize_inline_patch.active || g_resize_vtable_hooked;
    }
    void* const cur_present = vtable[kPresentSlot];
    void* const cur_resize = vtable[kResizeBuffersSlot];
    if (!cur_present || !cur_resize) return false;

    void* next_present = nullptr;
    ChainedInlinePatch present_patch;
    const bool present_inline = hook_chained_function(
        cur_present, reinterpret_cast<void*>(&present_detour), &next_present, &present_patch);
    if (present_inline) {
        g_present_orig = reinterpret_cast<PresentFn>(next_present);
    } else {
        g_present_orig = reinterpret_cast<PresentFn>(cur_present);
        if (!patch_vtable_slot(vtable + kPresentSlot,
                               reinterpret_cast<void*>(&present_detour), nullptr)) {
            g_present_orig = nullptr;
            return false;
        }
        g_present_vtable_hooked = true;
    }

    void* next_resize = nullptr;
    ChainedInlinePatch resize_patch;
    const bool resize_inline = hook_chained_function(
        cur_resize, reinterpret_cast<void*>(&resize_buffers_detour), &next_resize, &resize_patch);
    if (resize_inline) {
        g_resize_orig = reinterpret_cast<ResizeBuffersFn>(next_resize);
    } else {
        g_resize_orig = reinterpret_cast<ResizeBuffersFn>(cur_resize);
        if (!patch_vtable_slot(vtable + kResizeBuffersSlot,
                               reinterpret_cast<void*>(&resize_buffers_detour), nullptr)) {
            if (present_inline) {
                undo_chained_inline_patch(present_patch);
            } else if (g_present_vtable_hooked) {
                restore_vtable_slot(vtable + kPresentSlot,
                                    reinterpret_cast<void*>(&present_detour),
                                    reinterpret_cast<void*>(g_present_orig));
                g_present_vtable_hooked = false;
            }
            g_present_orig = nullptr;
            g_resize_orig = nullptr;
            return false;
        }
        g_resize_vtable_hooked = true;
    }

    if (present_inline) g_present_inline_patch = present_patch;
    if (resize_inline) g_resize_inline_patch = resize_patch;
    g_swapchain_vtable = vtable;
    return true;
}

bool install_queue_hook_from_vtable(void** vtable) {
    std::lock_guard<std::mutex> lk(g_vtable_mtx);
    if (!vtable) return false;
    if (g_queue_inline_patch.active || g_queue_vtable_hooked) return true;
    void* const cur_exec = vtable[kExecuteCommandListsSlot];
    if (!cur_exec) return false;

    void* next_exec = nullptr;
    ChainedInlinePatch queue_patch;
    if (hook_chained_function(cur_exec,
                              reinterpret_cast<void*>(&execute_command_lists_detour),
                              &next_exec, &queue_patch)) {
        g_execute_orig = reinterpret_cast<ExecuteCommandListsFn>(next_exec);
        g_queue_inline_patch = queue_patch;
    } else {
        g_execute_orig = reinterpret_cast<ExecuteCommandListsFn>(cur_exec);
        if (!patch_vtable_slot(vtable + kExecuteCommandListsSlot,
                               reinterpret_cast<void*>(&execute_command_lists_detour), nullptr)) {
            g_execute_orig = nullptr;
            return false;
        }
        g_queue_vtable_hooked = true;
    }
    g_cmdqueue_vtable = vtable;
    return true;
}

void restore_vtable_hooks() {
    std::lock_guard<std::mutex> lk(g_vtable_mtx);
    undo_chained_inline_patch(g_present_inline_patch);
    undo_chained_inline_patch(g_resize_inline_patch);
    undo_chained_inline_patch(g_queue_inline_patch);
    if (g_swapchain_vtable) {
        if (g_present_vtable_hooked && g_present_orig) {
            restore_vtable_slot(g_swapchain_vtable + kPresentSlot,
                                reinterpret_cast<void*>(&present_detour),
                                reinterpret_cast<void*>(g_present_orig));
        }
        if (g_resize_vtable_hooked && g_resize_orig) {
            restore_vtable_slot(g_swapchain_vtable + kResizeBuffersSlot,
                                reinterpret_cast<void*>(&resize_buffers_detour),
                                reinterpret_cast<void*>(g_resize_orig));
        }
    }
    if (g_cmdqueue_vtable && g_queue_vtable_hooked && g_execute_orig) {
        restore_vtable_slot(g_cmdqueue_vtable + kExecuteCommandListsSlot,
                            reinterpret_cast<void*>(&execute_command_lists_detour),
                            reinterpret_cast<void*>(g_execute_orig));
    }
    g_present_vtable_hooked = false;
    g_resize_vtable_hooked = false;
    g_queue_vtable_hooked = false;
    g_swapchain_vtable = nullptr;
    g_cmdqueue_vtable = nullptr;
    g_present_orig = nullptr;
    g_resize_orig = nullptr;
    g_execute_orig = nullptr;
}

// ---------------------------------------------------------------------------
// Dummy objects used to obtain shared DXGI / D3D12 vtables
// ---------------------------------------------------------------------------

const wchar_t* const kDummyWindowClass = L"PGMP_OverlayProbeWindow";

HWND create_dummy_window() {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = inst;
    wc.lpszClassName = kDummyWindowClass;
    RegisterClassW(&wc);
    return CreateWindowExW(0, kDummyWindowClass, L"", WS_OVERLAPPEDWINDOW,
                           0, 0, 16, 16, nullptr, nullptr, inst, nullptr);
}

bool create_d3d12_device_and_queue(ID3D12Device** out_dev, ID3D12CommandQueue** out_queue) {
    *out_dev = nullptr;
    *out_queue = nullptr;
    HMODULE d3d12 = GetModuleHandleW(L"d3d12.dll");
    if (!d3d12) return false;
    auto create_device = reinterpret_cast<decltype(&D3D12CreateDevice)>(
        GetProcAddress(d3d12, "D3D12CreateDevice"));
    if (!create_device) return false;

    ID3D12Device* dev = nullptr;
    if (FAILED(create_device(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev))) || !dev) {
        return false;
    }
    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    qd.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
    qd.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    ID3D12CommandQueue* queue = nullptr;
    if (FAILED(dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue))) || !queue) {
        dev->Release();
        return false;
    }
    *out_dev = dev;
    *out_queue = queue;
    return true;
}

bool install_dxgi_hooks() {
    HWND dummy_hwnd = create_dummy_window();
    if (!dummy_hwnd) return false;

    void** vtable = nullptr;

    HMODULE d3d11_mod = GetModuleHandleW(L"d3d11.dll");
    bool d3d11_loaded_here = false;
    if (!d3d11_mod) {
        d3d11_mod = LoadLibraryW(L"d3d11.dll");
        d3d11_loaded_here = true;
    }
    if (d3d11_mod) {
        auto create = reinterpret_cast<D3D11CreateDeviceAndSwapChainFn>(
            GetProcAddress(d3d11_mod, "D3D11CreateDeviceAndSwapChain"));
        if (create) {
            DXGI_SWAP_CHAIN_DESC sd{};
            sd.BufferCount = 2;
            sd.BufferDesc.Width = 16;
            sd.BufferDesc.Height = 16;
            sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            sd.OutputWindow = dummy_hwnd;
            sd.SampleDesc.Count = 1;
            sd.Windowed = TRUE;
            sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

            ID3D11Device* dev = nullptr;
            ID3D11DeviceContext* ctx = nullptr;
            IDXGISwapChain* sc = nullptr;
            D3D_FEATURE_LEVEL fl{};
            HRESULT hr = create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                D3D11_SDK_VERSION, &sd, &sc, &dev, &fl, &ctx);
            if (FAILED(hr) || !sc) {
                if (sc) { sc->Release(); sc = nullptr; }
                if (ctx) { ctx->Release(); ctx = nullptr; }
                if (dev) { dev->Release(); dev = nullptr; }
                hr = create(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
                            D3D11_SDK_VERSION, &sd, &sc, &dev, &fl, &ctx);
            }
            if (SUCCEEDED(hr) && sc) {
                vtable = *reinterpret_cast<void***>(sc);
                sc->Release();
            }
            if (ctx) ctx->Release();
            if (dev) dev->Release();
        }
        if (d3d11_loaded_here) FreeLibrary(d3d11_mod);
    }

    if (!vtable) {
        HMODULE d3d12_mod = GetModuleHandleW(L"d3d12.dll");
        HMODULE dxgi_mod = GetModuleHandleW(L"dxgi.dll");
        if (d3d12_mod && dxgi_mod) {
            ID3D12Device* dev = nullptr;
            ID3D12CommandQueue* queue = nullptr;
            if (create_d3d12_device_and_queue(&dev, &queue)) {
                auto create_factory = reinterpret_cast<decltype(&CreateDXGIFactory1)>(
                    GetProcAddress(dxgi_mod, "CreateDXGIFactory1"));
                IDXGIFactory1* f1 = nullptr;
                if (create_factory && SUCCEEDED(create_factory(IID_PPV_ARGS(&f1))) && f1) {
                    IDXGIFactory2* f2 = nullptr;
                    if (SUCCEEDED(f1->QueryInterface(IID_PPV_ARGS(&f2))) && f2) {
                        DXGI_SWAP_CHAIN_DESC1 sd1{};
                        sd1.Width = 16;
                        sd1.Height = 16;
                        sd1.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                        sd1.SampleDesc.Count = 1;
                        sd1.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
                        sd1.BufferCount = 2;
                        sd1.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
                        IDXGISwapChain1* sc1 = nullptr;
                        if (SUCCEEDED(f2->CreateSwapChainForHwnd(queue, dummy_hwnd, &sd1,
                                                                 nullptr, nullptr, &sc1)) && sc1) {
                            vtable = *reinterpret_cast<void***>(sc1);
                            sc1->Release();
                        }
                        f2->Release();
                    }
                    f1->Release();
                }
                queue->Release();
                dev->Release();
            }
        }
    }

    DestroyWindow(dummy_hwnd);
    if (!vtable) return false;
    return install_swapchain_hooks_from_vtable(vtable);
}

bool install_d3d12_queue_hook() {
    if (!GetModuleHandleW(L"d3d12.dll")) return false;
    ID3D12Device* dev = nullptr;
    ID3D12CommandQueue* queue = nullptr;
    if (!create_d3d12_device_and_queue(&dev, &queue)) return false;
    void** vtable = *reinterpret_cast<void***>(queue);
    const bool ok = install_queue_hook_from_vtable(vtable);
    queue->Release();
    dev->Release();
    return ok;
}

// ---------------------------------------------------------------------------
// Game window discovery + subclassing
// ---------------------------------------------------------------------------

struct FindWindowCtx {
    DWORD pid;
    HWND best;
    long long best_area;
};

BOOL CALLBACK find_window_cb(HWND hwnd, LPARAM lp) {
    auto* ctx = reinterpret_cast<FindWindowCtx*>(lp);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != ctx->pid) return TRUE;
    if (!IsWindowVisible(hwnd)) return TRUE;
    if (GetWindow(hwnd, GW_OWNER) != nullptr) return TRUE;
    const LONG_PTR ex_style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((ex_style & WS_EX_TOOLWINDOW) != 0) return TRUE;

    wchar_t cls[64]{};
    GetClassNameW(hwnd, cls, 64);
    if (wcscmp(cls, kDummyWindowClass) == 0) return TRUE;
    if (wcscmp(cls, L"PGMP_MultiplayerPanel") == 0) return TRUE;
    if (wcscmp(cls, L"ConsoleWindowClass") == 0) return TRUE;

    RECT rc{};
    if (!GetClientRect(hwnd, &rc)) return TRUE;
    const long long w = static_cast<long long>(rc.right - rc.left);
    const long long h = static_cast<long long>(rc.bottom - rc.top);
    if (w <= 320 || h <= 240) return TRUE;
    const long long area = w * h;
    if (area > ctx->best_area) {
        ctx->best_area = area;
        ctx->best = hwnd;
    }
    return TRUE;
}

HWND find_game_window() {
    FindWindowCtx ctx{};
    ctx.pid = GetCurrentProcessId();
    ctx.best = nullptr;
    ctx.best_area = 0;
    EnumWindows(find_window_cb, reinterpret_cast<LPARAM>(&ctx));
    return ctx.best;
}

LRESULT CALLBACK overlay_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) {
        if (wp == VK_F8) {
            if ((lp & (1 << 30)) == 0) {
                g_visible.store(!g_visible.load());
            }
            return 0;
        }
        if (wp == VK_F9) {
            if ((lp & (1 << 30)) == 0) {
                MultiplayerEngine::instance().force_resync();
            }
            return 0;
        }
    } else if (msg == WM_KEYUP || msg == WM_SYSKEYUP) {
        if (wp == VK_F8 || wp == VK_F9) return 0;
    }

    if ((msg == WM_KEYDOWN || msg == WM_KEYUP) && (wp == 0x45 || wp == 0x0D)) {
        if (pvp::PvpRuntime::instance().on_key_event(
                static_cast<uint32_t>(wp), msg == WM_KEYDOWN)) {
            return 0;
        }
    }

    const bool expanded = g_visible.load();
    if (msg == WM_SETCURSOR && LOWORD(lp) == HTCLIENT && expanded &&
        g_capture_mouse.load()) {
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        return TRUE;
    }

    bool swallow = false;
    if (g_ready.load()) {
        bool is_mouse = false;
        switch (msg) {
            case WM_MOUSEMOVE:
            case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_LBUTTONDBLCLK:
            case WM_RBUTTONDOWN: case WM_RBUTTONUP: case WM_RBUTTONDBLCLK:
            case WM_MBUTTONDOWN: case WM_MBUTTONUP: case WM_MBUTTONDBLCLK:
            case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL:
            case WM_XBUTTONDOWN: case WM_XBUTTONUP: case WM_XBUTTONDBLCLK:
            case WM_MOUSELEAVE:
            case WM_NCMOUSEMOVE: case WM_NCLBUTTONDOWN: case WM_NCLBUTTONUP:
                is_mouse = true;
                break;
            default:
                break;
        }
        bool is_key = false;
        switch (msg) {
            case WM_KEYDOWN: case WM_KEYUP:
            case WM_SYSKEYDOWN: case WM_SYSKEYUP:
            case WM_CHAR: case WM_DEADCHAR: case WM_SYSCHAR: case WM_SYSDEADCHAR:
            case WM_UNICHAR: case WM_IME_CHAR: case WM_INPUTLANGCHANGE:
                is_key = true;
                break;
            default:
                break;
        }
        if (expanded && is_mouse && g_capture_mouse.load()) swallow = true;
        if (expanded && is_key && g_capture_keyboard.load()) swallow = true;

        if (msg != WM_SETCURSOR) {
            std::lock_guard<std::mutex> lk(g_msg_mtx);
            if (g_msg_queue.size() >= kMaxQueuedMessages) g_msg_queue.pop_front();
            g_msg_queue.push_back(PendingMessage{msg, wp, lp});
        }
    }

    if (swallow) return 0;
    WNDPROC orig = g_orig_wndproc.load();
    if (orig) return CallWindowProcW(orig, hwnd, msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void restore_window_subclass() {
    HWND hwnd = g_game_hwnd.load();
    if (hwnd && IsWindow(hwnd)) {
        const LONG_PTR current = GetWindowLongPtrW(hwnd, GWLP_WNDPROC);
        if (current == reinterpret_cast<LONG_PTR>(&overlay_wnd_proc)) {
            WNDPROC orig = g_orig_wndproc.load();
            if (orig) SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(orig));
        }
    }
    g_orig_wndproc.store(nullptr);
    g_game_hwnd.store(nullptr);
}

void watcher_main() {
    bool swapchain_hooks_installed = false;
    int swapchain_attempts = 0;
    ULONGLONG next_swapchain_attempt_ms = 0;
    int queue_attempts = 0;
    ULONGLONG next_queue_attempt_ms = 0;

    while (!g_stop.load()) {
        HWND hwnd = g_game_hwnd.load();
        if (!hwnd || !IsWindow(hwnd)) {
            if (hwnd) {
                g_orig_wndproc.store(nullptr);
                g_game_hwnd.store(nullptr);
            }
            hwnd = find_game_window();
            if (hwnd) {
                LONG_PTR orig = SetWindowLongPtrW(hwnd, GWLP_WNDPROC,
                                                  reinterpret_cast<LONG_PTR>(&overlay_wnd_proc));
                if (orig != 0) {
                    g_orig_wndproc.store(reinterpret_cast<WNDPROC>(orig));
                    g_game_hwnd.store(hwnd);
                }
            }
        }

        const ULONGLONG now = GetTickCount64();
        if (!swapchain_hooks_installed && !g_stop.load() &&
            GetModuleHandleW(L"dxgi.dll") != nullptr &&
            swapchain_attempts < 5 && now >= next_swapchain_attempt_ms) {
            if (install_dxgi_hooks()) {
                swapchain_hooks_installed = true;
            } else {
                ++swapchain_attempts;
                next_swapchain_attempt_ms = now + 1000;
            }
        }

        if (!g_stop.load() && GetModuleHandleW(L"d3d12.dll") != nullptr &&
            queue_attempts < 3 && now >= next_queue_attempt_ms) {
            if (install_d3d12_queue_hook()) {
                queue_attempts = 3;
            } else {
                ++queue_attempts;
                next_queue_attempt_ms = now + 2000;
            }
        }

        for (int i = 0; i < 5 && !g_stop.load(); ++i) {
            Sleep(100);
        }
    }
}

} // namespace

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

void start_imgui_overlay() {
    std::lock_guard<std::mutex> lk(g_lifecycle_mtx);
    if (g_started) return;
    g_stop.store(false);
    g_ready.store(false);
    g_overlay_active.store(false);
    g_capture_mouse.store(false);
    g_capture_keyboard.store(false);
    g_visible.store(MultiplayerEngine::instance().config().show_overlay_on_start);
    {
        std::lock_guard<std::mutex> qlk(g_msg_mtx);
        g_msg_queue.clear();
    }
    g_started = true;
    g_watcher_thread = std::thread(watcher_main);
}

void stop_imgui_overlay() {
    std::lock_guard<std::mutex> lk(g_lifecycle_mtx);
    if (!g_started) {
        g_overlay_active.store(false);
        return;
    }
    g_stop.store(true);
    if (g_watcher_thread.joinable()) g_watcher_thread.join();
    g_started = false;
    g_overlay_active.store(false);

    restore_window_subclass();
    restore_vtable_hooks();

    {
        std::lock_guard<std::mutex> rlk(g_render_mtx);
        shutdown_imgui_locked();
    }
    {
        std::lock_guard<std::mutex> qlk(g_queue_mtx);
        if (g_captured_queue) {
            g_captured_queue->Release();
            g_captured_queue = nullptr;
        }
    }
    {
        std::lock_guard<std::mutex> ulk(g_msg_mtx);
        g_msg_queue.clear();
    }
}

bool is_imgui_overlay_active() {
    return g_overlay_active.load();
}

#else

void start_imgui_overlay() {}
void stop_imgui_overlay() {}
bool is_imgui_overlay_active() { return false; }

#endif

} // namespace pgmp
