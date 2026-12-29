#pragma once

#include "aim_math.hpp"
#include "stage_api.hpp"

#include <cstdint>

namespace pgmp::pvp {

struct LobbyInputSnapshot {
    bool has_native_interact_focus = false;
    bool aim_hit_remote = false;
    bool has_pending_incoming_invite = false;
    bool in_idle_lobby = false;
    bool key_e_down = false;
    bool key_enter_down = false;
};

struct DuelInputSnapshot {
    bool native_key_e = false;
    bool native_key_enter = false;
    bool native_key_space = false;
    bool ui_submit = false;
    StageInputKind kind = StageInputKind::DishAccept;
    int32_t arg0 = 0;
    int32_t arg1 = 0;
    uint64_t input_id = 0;
    uint64_t request_id = 0;
};

enum class UnifiedRouteKind : uint8_t {
    None = 0,
    LobbyRoute,
    DuelStageInput,
    NativeBlocked,
};

struct UnifiedRouteResult {
    UnifiedRouteKind kind = UnifiedRouteKind::None;
    InputRouteDecision lobby = InputRouteDecision::None;
    StageInputEvent input{};
    bool native_blocked = false;
};

// Unified single-dispatch input router for Lobby and Duel contexts.
// Lobby uses aim_math's E/Enter invite-vs-native routing; Duel turns UI button
// clicks into StageInputEvents and blocks native match keys while PvP fencing
// is active so native game logic cannot double-fire.
class InputRouter {
public:
    InputRouter() = default;
    explicit InputRouter(const StagePresentationFence* fence);
    explicit InputRouter(const StagePresentationFence& fence);
    explicit InputRouter(bool pvp_fenced);

    void attach_fence(const StagePresentationFence* fence) { fence_ = fence; }
    void set_pvp_fenced(bool active) { pvp_fenced_ = active; }
    bool pvp_fenced() const;
    bool is_pvp_fenced() const { return pvp_fenced(); }
    bool fencing_active() const { return pvp_fenced(); }
    void reset();

    // Edge-triggered lobby routing. NativeInteract is suppressed while fenced.
    InputRouteDecision route_lobby(bool has_native_interact_focus,
                                   bool aim_hit_remote,
                                   bool has_pending_incoming_invite,
                                   bool in_idle_lobby,
                                   bool key_e_down,
                                   bool key_enter_down);
    InputRouteDecision route_lobby(const LobbyInputSnapshot& snapshot);

    // Converts a UI button click into a StageInputEvent for the current frame.
    bool route_duel_click(const StageFrame& frame,
                          StageInputKind kind,
                          int32_t arg0,
                          int32_t arg1,
                          uint64_t input_id,
                          StageInputEvent& out_event,
                          uint64_t request_id = 0);
    bool route_duel_input(const StageFrame& frame,
                          StageInputKind kind,
                          int32_t arg0,
                          int32_t arg1,
                          uint64_t input_id,
                          StageInputEvent& out_event,
                          uint64_t request_id = 0);
    bool route_duel_ui(const StageFrame& frame,
                       StageInputKind kind,
                       int32_t arg0,
                       int32_t arg1,
                       uint64_t input_id,
                       StageInputEvent& out_event,
                       uint64_t request_id = 0);
    bool route_duel(const StageFrame& frame,
                    const DuelInputSnapshot& snapshot,
                    StageInputEvent& out_event);

    // True while PvP fencing owns native input (native keys must be swallowed).
    bool block_native_duel_input() const { return pvp_fenced(); }
    bool should_block_native_input() const { return pvp_fenced(); }
    bool block_native_input() const { return pvp_fenced(); }
    bool block_native_key(bool key_down) const { return pvp_fenced() && key_down; }
    bool allow_native_interact(bool has_native_interact_focus) const {
        return !pvp_fenced() && has_native_interact_focus;
    }

    // Single dispatch: produces at most one outcome (UI click, native block or
    // lobby route) for a frame.
    UnifiedRouteResult dispatch(const LobbyInputSnapshot& lobby,
                                const DuelInputSnapshot& duel,
                                bool in_duel,
                                const StageFrame& frame);

private:
    InputRouteRouter lobby_router_;
    const StagePresentationFence* fence_ = nullptr;
    bool pvp_fenced_ = false;
};

} // namespace pgmp::pvp
