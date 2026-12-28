#pragma once

#include <string>

namespace pgmp {

// Dear ImGui in-game overlay (DX11 + DX12 via DXGI Present/ResizeBuffers hooks).
// Press F8 to expand/collapse the panel; F9 to force a full board/status resync.
void start_imgui_overlay();
void stop_imgui_overlay();

// True once a DXGI Present call was observed and ImGui initialized on the
// game's swapchain. Used by ui_window to decide when to fall back to Win32.
bool is_imgui_overlay_active();

// Translates TcpPeer::status_summary() text into Simplified Chinese for display.
std::string localize_net_status(const std::string& raw);

} // namespace pgmp
