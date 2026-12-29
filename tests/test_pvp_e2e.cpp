#include "pvp_scenarios.hpp"
#include "test_support.hpp"

#include <cstdio>
#include <exception>

void run_pvp_e2e_tests() {
    PGMP_ASSERT(run_pvp_scenario_p1(1));
    PGMP_ASSERT(run_pvp_scenario_p2(1));
    PGMP_ASSERT(run_pvp_scenario_p3(1));
    PGMP_ASSERT(run_pvp_scenario_p4(1));
    PGMP_ASSERT(run_pvp_scenario_p5(1));
    PGMP_ASSERT(run_pvp_scenario_p6(1));
    PGMP_ASSERT(run_pvp_scenario_p7(1));
    std::printf("[PASS] pvp e2e tests\n");
}

#ifdef PGMP_PVP_E2E_STANDALONE
int main() {
    try {
        run_pvp_scenario_p1(1);
        run_pvp_scenario_p2(1);
        run_pvp_scenario_p3(1);
        run_pvp_scenario_p4(1);
        run_pvp_scenario_p5(1);
        run_pvp_scenario_p6(1);
        run_pvp_scenario_p7(1);
        std::printf("[PASS] pvp e2e tests\n");
        return 0;
    } catch (const std::exception& exc) {
        std::fprintf(stderr, "pvp_e2e: FAIL: %s\n", exc.what());
        return 1;
    }
}
#endif
