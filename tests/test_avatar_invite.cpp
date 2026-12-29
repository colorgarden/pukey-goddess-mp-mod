#include "avatar_invite_aim_cases.hpp"
#include "avatar_invite_avatar_cases.hpp"
#include "avatar_invite_invite_cases.hpp"

#include <cstdio>
#include <exception>

void run_avatar_invite_tests() {
    using namespace pgmp::pvp::test;
    check_aim_math();
    check_input_routing();
    check_invite_outgoing_and_monotonic_ids();
    check_invite_incoming_accept_reject();
    check_invite_timeout_and_cancel_paths();
    check_invite_drift_and_readiness();
    check_avatar_specs_and_single_proxy();
    check_avatar_interpolation_and_billboard();
    check_avatar_map_unload_teardown();
    std::printf("[PASS] avatar invite tests\n");
}

#ifdef PGMP_AVATAR_INVITE_STANDALONE
int main() {
    try {
        run_avatar_invite_tests();
        return 0;
    } catch (const std::exception& exc) {
        std::fprintf(stderr, "avatar_invite: FAIL: %s\n", exc.what());
        return 1;
    }
}
#endif
