#include "duel_core_catalog_expect.hpp"
#include "duel_core_invariants_test.hpp"
#include "duel_core_rng_test.hpp"
#include "duel_core_state_test.hpp"

#include <cstdio>
#include <exception>

void run_duel_core_tests() {
    duel_test::check_catalog_exact();
    duel_test::check_generator();
    duel_test::check_rng();
    duel_test::check_state_codec_hash();
    duel_test::check_capabilities();
    duel_test::check_invariants();
}

#ifdef PGMP_DUEL_CORE_STANDALONE
int main() {
    try {
        run_duel_core_tests();
        std::printf("duel_core: PASS\n");
        return 0;
    } catch (const std::exception& exc) {
        std::fprintf(stderr, "duel_core: FAIL: %s\n", exc.what());
        return 1;
    }
}
#endif
