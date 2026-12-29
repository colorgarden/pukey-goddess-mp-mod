#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")" && pwd)"
BUILD_DIR="$ROOT_DIR/build"
mkdir -p "$BUILD_DIR"

CXX="${CXX:-g++}"
SANITIZER="${SANITIZER:-}"

append_existing() {
    local -n dest="$1"
    shift
    local rel
    for rel in "$@"; do
        if [ -f "$ROOT_DIR/$rel" ]; then
            dest+=("$ROOT_DIR/$rel")
        fi
    done
}

locate_zig() {
    if command -v zig >/dev/null 2>&1; then
        ZIG_CMD=(zig)
    elif [ -x /tmp/opencode/zig/usr/bin/zig ]; then
        export LD_LIBRARY_PATH="/tmp/opencode/zig/usr/lib:/tmp/opencode/zig/usr/lib/llvm22/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
        export ZIG_LIB_DIR="/tmp/opencode/zig/usr/lib/zig"
        ZIG_CMD=(/tmp/opencode/zig/usr/bin/zig)
    else
        echo "ERROR: zig not found" >&2
        exit 1
    fi
}

NATIVE_OPT_FLAGS=(-O2)
SAN_FLAGS=()
if [ -n "$SANITIZER" ]; then
    NATIVE_OPT_FLAGS=(-O1 -g -fno-omit-frame-pointer)
    SAN_FLAGS=(-fsanitize="$SANITIZER" -fno-sanitize-recover=all)
fi

build_native() {
    local output="$1"
    shift
    "$CXX" -std=c++17 -Wall -Wextra -Werror -pthread \
        "${NATIVE_OPT_FLAGS[@]}" "${SAN_FLAGS[@]}" \
        "$@" -o "$BUILD_DIR/$output"
}

NET_SRC_RELS=(
    src/protocol.cpp
    src/stream_decoder.cpp
    src/sync_state.cpp
    src/net_tcp.cpp
    src/net_session.cpp
    src/socket_ops.cpp
)
CORE_SRC_RELS=(
    "${NET_SRC_RELS[@]}"
    src/pgmpx/wire.cpp
    src/pgmpx/messages.cpp
    src/pgmpx/session.cpp
    src/pvp/duel_rng.cpp
    src/pvp/duel_catalog.cpp
    src/pvp/duel_state.cpp
    src/pvp/duel_state_seat_codec.cpp
    src/pvp/duel_state_serialize.cpp
    src/pvp/duel_hash.cpp
    src/pvp/effect_ops.cpp
    src/pvp/duel_cards.cpp
    src/pvp/duel_rules.cpp
    src/pvp/duel_mode_a.cpp
    src/pvp/duel_mode_b.cpp
    src/pvp/duel_engine.cpp
    src/pvp/transition_journal.cpp
    src/pvp/match_authority.cpp
    src/pvp/match_mirror.cpp
    src/pvp/session_recovery.cpp
    src/pvp/pvp_runtime.cpp
    src/pvp/fair_profile.cpp
    src/pvp/room_model.cpp
    src/pvp/room_presets.cpp
    src/pvp/room_ui.cpp
    src/pvp/aim_math.cpp
    src/pvp/invite_controller.cpp
    src/pvp/remote_avatar.cpp
    src/pvp/travel_coordinator.cpp
    src/pvp/guest_lobby.cpp
    src/pvp/world_link.cpp
    src/pvp/stage_director.cpp
    src/pvp/input_router.cpp
    src/pvp/duel_hud.cpp
    src/pvp/native_stage_ue.cpp
    src/hook.cpp
    src/hook_manifest.cpp
    src/game_context.cpp
    src/sync_cards.cpp
    src/sync_economy.cpp
    src/sync_rules.cpp
    src/sync_status.cpp
    src/sync_souls.cpp
    src/save_path.cpp
    src/save_sandbox.cpp
    src/save_isolation.cpp
)

NET_SOURCES=()
append_existing NET_SOURCES "${NET_SRC_RELS[@]}"
CORE_SOURCES=()
append_existing CORE_SOURCES "${CORE_SRC_RELS[@]}"

TEST_SUITES=()
TEST_DEFINES=()
add_suite() {
    local file="$1"
    local define="$2"
    if [ -f "$ROOT_DIR/tests/$file" ]; then
        TEST_SUITES+=("$ROOT_DIR/tests/$file")
        TEST_DEFINES+=("-D$define")
    fi
}
add_suite test_protocol.cpp PGMP_SUITE_PROTOCOL
add_suite test_sync_state.cpp PGMP_SUITE_SYNC_STATE
add_suite test_hook.cpp PGMP_SUITE_HOOK
add_suite test_game_context.cpp PGMP_SUITE_GAME_CONTEXT
add_suite test_net_tcp.cpp PGMP_SUITE_NET_TCP
add_suite test_sync_cards.cpp PGMP_SUITE_SYNC_CARDS
add_suite test_sync_economy.cpp PGMP_SUITE_SYNC_ECONOMY
add_suite test_sync_rules.cpp PGMP_SUITE_SYNC_RULES
add_suite test_sync_status.cpp PGMP_SUITE_SYNC_STATUS
add_suite test_sync_souls.cpp PGMP_SUITE_SYNC_SOULS
add_suite test_save_path.cpp PGMP_SUITE_SAVE_PATH
add_suite test_save_sandbox.cpp PGMP_SUITE_SAVE_SANDBOX
add_suite test_save_isolation.cpp PGMP_SUITE_SAVE_ISOLATION
add_suite test_config.cpp PGMP_SUITE_CONFIG
add_suite test_stage_contract.cpp PGMP_SUITE_STAGE_CONTRACT
add_suite test_pgmpx_wire.cpp PGMP_SUITE_PGMPX_WIRE
add_suite test_pgmpx_session.cpp PGMP_SUITE_PGMPX_SESSION
add_suite test_duel_core.cpp PGMP_SUITE_DUEL_CORE
add_suite test_duel_effects.cpp PGMP_SUITE_DUEL_EFFECTS
add_suite test_duel_engine.cpp PGMP_SUITE_DUEL_ENGINE
add_suite test_duel_mode_b.cpp PGMP_SUITE_DUEL_MODE_B
add_suite test_match_authority.cpp PGMP_SUITE_MATCH_AUTHORITY
add_suite test_reconnect.cpp PGMP_SUITE_RECONNECT
add_suite test_stage_director.cpp PGMP_SUITE_STAGE_DIRECTOR
add_suite test_fair_profile.cpp PGMP_SUITE_FAIR_PROFILE
add_suite test_avatar_invite.cpp PGMP_SUITE_AVATAR_INVITE
add_suite test_lobby_world.cpp PGMP_SUITE_LOBBY_WORLD
add_suite test_pvp_e2e.cpp PGMP_SUITE_PVP_E2E
add_suite test_pvp_runtime.cpp PGMP_SUITE_PVP_RUNTIME
if [ -f "$ROOT_DIR/tests/pvp_scenarios.cpp" ]; then
    TEST_SUITES+=("$ROOT_DIR/tests/pvp_scenarios.cpp")
fi
if [ -f "$ROOT_DIR/tests/test_scenarios.cpp" ]; then
    add_suite test_scenarios.cpp PGMP_SUITE_SCENARIOS
elif [ -f "$ROOT_DIR/tests/scenarios.cpp" ] &&
     grep -q 'run_scenarios_tests' "$ROOT_DIR/tests/scenarios.cpp"; then
    add_suite scenarios.cpp PGMP_SUITE_SCENARIOS
fi

TEST_SOURCES=("$ROOT_DIR/tests/test_main.cpp")
if [ "${#TEST_SUITES[@]}" -gt 0 ]; then
    TEST_SOURCES+=("${TEST_SUITES[@]}")
fi
if [ "${#CORE_SOURCES[@]}" -gt 0 ]; then
    TEST_SOURCES+=("${CORE_SOURCES[@]}")
fi

build_native_tools() {
    echo "=== Building native CLI tools (pukey-mp-peer, pukey-mp-relay) ==="
    build_native pukey-mp-peer "$ROOT_DIR/tools/mock_peer.cpp" \
        ${NET_SOURCES[@]+"${NET_SOURCES[@]}"}
    build_native pukey-mp-relay "$ROOT_DIR/tools/relay_server.cpp"
}

build_verify_prologues() {
    if [ ! -f "$ROOT_DIR/tools/verify_prologues.cpp" ]; then
        return 0
    fi
    echo "=== Building native prologue verifier (verify_prologues) ==="
    local verify_sources=("$ROOT_DIR/tools/verify_prologues.cpp")
    append_existing verify_sources src/hook_manifest.cpp src/hook.cpp
    build_native verify_prologues "${verify_sources[@]}"
}

build_scenarios() {
    if [ ! -f "$ROOT_DIR/tools/scenario_runner.cpp" ]; then
        return 0
    fi
    echo "=== Building native scenario runner (pgmp_scenarios) ==="
    local scenario_sources=("$ROOT_DIR/tools/scenario_runner.cpp")
    append_existing scenario_sources tests/scenarios.cpp tests/pvp_scenarios.cpp
    if [ "${#CORE_SOURCES[@]}" -gt 0 ]; then
        scenario_sources+=("${CORE_SOURCES[@]}")
    fi
    build_native pgmp_scenarios "${scenario_sources[@]}"
}

build_tests() {
    echo "=== Building unified PGMP v2 test runner (pgmp_tests) ==="
    build_native pgmp_tests \
        ${TEST_DEFINES[@]+"${TEST_DEFINES[@]}"} \
        "${TEST_SOURCES[@]}"
}

print_artifacts() {
    local artifact
    for artifact in "$@"; do
        if [ -f "$BUILD_DIR/$artifact" ]; then
            ls -lh "$BUILD_DIR/$artifact"
        fi
    done
}

if [ -n "$SANITIZER" ]; then
    echo "=== Sanitizer build: SANITIZER=$SANITIZER (skipping Windows cross-build) ==="
    build_native_tools
    build_verify_prologues
    build_scenarios
    build_tests

    echo "=== Running sanitized PGMP v2 test suite ==="
    "$BUILD_DIR/pgmp_tests" --suite all

    echo "=== SANITIZED BUILD & TESTS SUCCEEDED ==="
    print_artifacts pukey-mp-peer pukey-mp-relay verify_prologues pgmp_scenarios pgmp_tests
    exit 0
fi

locate_zig

echo "=== Building vendored Dear ImGui v1.91.8 objects ==="
IMGUI_DIR="$ROOT_DIR/third_party/imgui"
IMGUI_OBJ_DIR="$BUILD_DIR/imgui_objs"
mkdir -p "$IMGUI_OBJ_DIR"
IMGUI_SRC_RELS=(
    imgui.cpp
    imgui_draw.cpp
    imgui_tables.cpp
    imgui_widgets.cpp
    backends/imgui_impl_win32.cpp
    backends/imgui_impl_dx11.cpp
    backends/imgui_impl_dx12.cpp
)
IMGUI_OBJS=()
for imgui_rel in "${IMGUI_SRC_RELS[@]}"; do
    imgui_name="$(basename "$imgui_rel" .cpp)"
    imgui_obj="$IMGUI_OBJ_DIR/${imgui_name}.o"
    "${ZIG_CMD[@]}" c++ \
        -target x86_64-windows-gnu \
        -std=c++17 -O2 \
        -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN \
        -I"$IMGUI_DIR" -I"$IMGUI_DIR/backends" \
        -c "$IMGUI_DIR/$imgui_rel" -o "$imgui_obj"
    IMGUI_OBJS+=("$imgui_obj")
done

echo "=== Building Windows x64 version.dll (PGMP v2 Mod) ==="
WIN_SOURCES=("$ROOT_DIR/src/proxy_version.cpp")
append_existing WIN_SOURCES "${NET_SRC_RELS[@]}"
append_existing WIN_SOURCES \
    src/pgmpx/wire.cpp \
    src/pgmpx/messages.cpp \
    src/pgmpx/session.cpp \
    src/pvp/duel_rng.cpp \
    src/pvp/duel_catalog.cpp \
    src/pvp/duel_state.cpp \
    src/pvp/duel_state_seat_codec.cpp \
    src/pvp/duel_state_serialize.cpp \
    src/pvp/duel_hash.cpp \
    src/pvp/effect_ops.cpp \
    src/pvp/duel_cards.cpp \
    src/pvp/duel_rules.cpp \
    src/pvp/duel_mode_a.cpp \
    src/pvp/duel_mode_b.cpp \
    src/pvp/duel_engine.cpp \
    src/pvp/transition_journal.cpp \
    src/pvp/match_authority.cpp \
    src/pvp/match_mirror.cpp \
    src/pvp/session_recovery.cpp \
    src/pvp/pvp_runtime.cpp \
    src/pvp/fair_profile.cpp \
    src/pvp/room_model.cpp \
    src/pvp/room_presets.cpp \
    src/pvp/room_ui.cpp \
    src/pvp/aim_math.cpp \
    src/pvp/invite_controller.cpp \
    src/pvp/remote_avatar.cpp \
    src/pvp/travel_coordinator.cpp \
    src/pvp/guest_lobby.cpp \
    src/pvp/world_link.cpp \
    src/pvp/stage_director.cpp \
    src/pvp/input_router.cpp \
    src/pvp/duel_hud.cpp \
    src/pvp/native_stage_ue.cpp \
    src/hook.cpp \
    src/hook_manifest.cpp \
    src/game_context.cpp \
    src/game_hooks.cpp \
    src/imgui_overlay.cpp \
    src/liquid_glass.cpp \
    src/ui_window.cpp \
    src/sync_cards.cpp \
    src/sync_economy.cpp \
    src/sync_rules.cpp \
    src/sync_status.cpp \
    src/sync_souls.cpp \
    src/save_path.cpp \
    src/save_sandbox.cpp \
    src/save_isolation.cpp

"${ZIG_CMD[@]}" c++ \
    -target x86_64-windows-gnu \
    -std=c++17 -O2 -Wall -Wextra \
    -shared \
    -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN \
    -I"$IMGUI_DIR" -I"$IMGUI_DIR/backends" \
    "${WIN_SOURCES[@]}" \
    ${IMGUI_OBJS[@]+"${IMGUI_OBJS[@]}"} \
    "$ROOT_DIR/src/version.def" \
    -lws2_32 -luser32 -lgdi32 -ld3d11 -ld3d12 -ldxgi -ldwmapi -ld3dcompiler_47 \
    -o "$BUILD_DIR/version.dll"

echo "=== Building Windows x64 pukey-mp-peer.exe ==="
"${ZIG_CMD[@]}" c++ \
    -target x86_64-windows-gnu \
    -std=c++17 -O2 -Wall -Wextra \
    -DWIN32_LEAN_AND_MEAN \
    "$ROOT_DIR/tools/mock_peer.cpp" \
    ${NET_SOURCES[@]+"${NET_SOURCES[@]}"} \
    -lws2_32 \
    -o "$BUILD_DIR/pukey-mp-peer.exe"

build_native_tools
build_verify_prologues
build_scenarios
build_tests

echo "=== Running PGMP v2 test suite ==="
"$BUILD_DIR/pgmp_tests" --suite all

echo "=== BUILD & TESTS SUCCEEDED ==="
print_artifacts version.dll pukey-mp-peer.exe pukey-mp-peer pukey-mp-relay \
    verify_prologues pgmp_scenarios pgmp_tests
