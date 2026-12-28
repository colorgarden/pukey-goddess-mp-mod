#pragma once

namespace pgmp {

// Launches the in-game Dear ImGui overlay as the primary Multiplayer Control
// Panel (DX11 + DX12 via DXGI Present hooks), with a Simplified Chinese
// Unicode Win32 fallback window if no DXGI Present is observed within 6s.
// Press F8 in-game to toggle visibility; F9 to force board/status resync.
void start_ui_thread();
void stop_ui_thread();

} // namespace pgmp
