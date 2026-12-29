#include "lobby_world_invite_cases.hpp"
#include "lobby_world_presence_cases.hpp"
#include "lobby_world_travel_cases.hpp"

#include <cstdio>
#include <exception>

void run_lobby_world_tests() {
    using namespace pgmp::pvp::test;
    check_host_lobby_gate();
    check_world_lobby_gate_rejects_active_client();
    check_client_auto_travel_and_stale_presence();
    check_travel_failures_report_cleanly();
    check_world_unload_coordination();
    check_guest_lobby_fence_blocks_native_actions();
    check_presence_20hz_throttling();
    check_world_invite_and_reinvite_lifecycle();
    std::printf("[PASS] lobby world tests\n");
}

#ifdef PGMP_LOBBY_WORLD_STANDALONE
int main() {
    try {
        run_lobby_world_tests();
        return 0;
    } catch (const std::exception& exc) {
        std::fprintf(stderr, "lobby_world: FAIL: %s\n", exc.what());
        return 1;
    }
}
#endif
