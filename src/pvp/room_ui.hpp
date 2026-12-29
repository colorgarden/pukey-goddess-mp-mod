#pragma once

#include "room_model.hpp"

#include <string>
#include <vector>

namespace pgmp::pvp {

class RoomPresetStore;

const char* room_mode_label(PvpMode mode);
const char* room_lock_label(RoomLockState state);

// Pure headless summary used by Linux tests and the Windows UI client view.
// The Mode B Client/Fam ownership lines mark player-kit fields as N/A（梵侧）
// and show the Fam coin pool separately.
std::vector<std::string> build_room_summary_lines(const RoomModel& model, bool is_host);

// Draws the Simplified Chinese Room Settings & FairPvP panel in the current
// ImGui window. Returns true when a host-side edit was applied this frame.
// When ImGui is unavailable this is a harmless no-op returning false.
bool render_room_settings_ui(RoomModel& model, bool is_host, std::string* err = nullptr,
                             bool* invalidated_invite = nullptr,
                             RoomPresetStore* presets = nullptr);

} // namespace pgmp::pvp
