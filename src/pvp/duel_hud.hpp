#pragma once

#include "duel_state.hpp"
#include "duel_types.hpp"
#include "stage_api.hpp"

#include <string>
#include <vector>

namespace pgmp::pvp {

// Pure headless Simplified Chinese HUD view-model lines. Available on both
// Linux and Windows. Never emits LP/candle fields and never leaks the remote
// seat's private hand contents.
std::vector<std::string> build_duel_hud_lines(const StageFrame& frame,
                                              const DuelState* state,
                                              SeatId viewer);

// Lobby invite prompt lines (E/Enter accept, E send when aiming at remote).
std::vector<std::string> build_invite_prompt_lines(bool has_pending_incoming_invite,
                                                   bool in_idle_lobby);

// Dear ImGui renderer for the duel HUD. Emits StageInputEvents for button
// clicks. On platforms without ImGui enabled this is a harmless no-op.
bool render_duel_hud_imgui(const StageFrame& frame,
                           const DuelState* state,
                           SeatId viewer,
                           std::vector<StageInputEvent>& out_inputs);

} // namespace pgmp::pvp
