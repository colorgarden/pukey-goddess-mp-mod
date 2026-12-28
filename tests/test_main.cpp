#include "test_support.hpp"

#include <cctype>
#include <chrono>
#include <cstdio>
#include <exception>
#include <string>
#include <vector>

#ifdef PGMP_SUITE_PROTOCOL
void run_protocol_tests();
#endif
#ifdef PGMP_SUITE_SYNC_STATE
void run_sync_state_tests();
#endif
#ifdef PGMP_SUITE_HOOK
void run_hook_tests();
#endif
#ifdef PGMP_SUITE_GAME_CONTEXT
void run_game_context_tests();
#endif
#ifdef PGMP_SUITE_NET_TCP
void run_net_tcp_tests();
#endif
#ifdef PGMP_SUITE_SYNC_CARDS
void run_sync_cards_tests();
#endif
#ifdef PGMP_SUITE_SYNC_ECONOMY
void run_sync_economy_tests();
#endif
#ifdef PGMP_SUITE_SYNC_RULES
void run_sync_rules_tests();
#endif
#ifdef PGMP_SUITE_SYNC_STATUS
void run_sync_status_tests();
#endif
#ifdef PGMP_SUITE_SYNC_SOULS
void run_sync_souls_tests();
#endif
#ifdef PGMP_SUITE_SAVE_PATH
void run_save_path_tests();
#endif
#ifdef PGMP_SUITE_SAVE_SANDBOX
void run_save_sandbox_tests();
#endif
#ifdef PGMP_SUITE_SAVE_ISOLATION
void run_save_isolation_tests();
#endif
#ifdef PGMP_SUITE_CONFIG
void run_config_tests();
#endif
#ifdef PGMP_SUITE_SCENARIOS
void run_scenarios_tests();
#endif

namespace {

struct SuiteEntry {
    const char* name;
    void (*run)();
};

struct SuiteResult {
    std::string name;
    bool passed = false;
    double elapsed_ms = 0.0;
    std::string error;
};

std::vector<SuiteEntry> compiled_suites() {
    std::vector<SuiteEntry> suites;
#ifdef PGMP_SUITE_PROTOCOL
    suites.push_back({"protocol", &run_protocol_tests});
#endif
#ifdef PGMP_SUITE_SYNC_STATE
    suites.push_back({"sync_state", &run_sync_state_tests});
#endif
#ifdef PGMP_SUITE_HOOK
    suites.push_back({"hook", &run_hook_tests});
#endif
#ifdef PGMP_SUITE_GAME_CONTEXT
    suites.push_back({"game_context", &run_game_context_tests});
#endif
#ifdef PGMP_SUITE_NET_TCP
    suites.push_back({"net_tcp", &run_net_tcp_tests});
#endif
#ifdef PGMP_SUITE_SYNC_CARDS
    suites.push_back({"sync_cards", &run_sync_cards_tests});
#endif
#ifdef PGMP_SUITE_SYNC_ECONOMY
    suites.push_back({"sync_economy", &run_sync_economy_tests});
#endif
#ifdef PGMP_SUITE_SYNC_RULES
    suites.push_back({"sync_rules", &run_sync_rules_tests});
#endif
#ifdef PGMP_SUITE_SYNC_STATUS
    suites.push_back({"sync_status", &run_sync_status_tests});
#endif
#ifdef PGMP_SUITE_SYNC_SOULS
    suites.push_back({"sync_souls", &run_sync_souls_tests});
#endif
#ifdef PGMP_SUITE_SAVE_PATH
    suites.push_back({"save_path", &run_save_path_tests});
#endif
#ifdef PGMP_SUITE_SAVE_SANDBOX
    suites.push_back({"save_sandbox", &run_save_sandbox_tests});
#endif
#ifdef PGMP_SUITE_SAVE_ISOLATION
    suites.push_back({"save_isolation", &run_save_isolation_tests});
#endif
#ifdef PGMP_SUITE_CONFIG
    suites.push_back({"config", &run_config_tests});
#endif
#ifdef PGMP_SUITE_SCENARIOS
    suites.push_back({"scenarios", &run_scenarios_tests});
#endif
    return suites;
}

std::string normalize_suite_name(std::string name) {
    for (char& c : name) {
        if (c == '-') {
            c = '_';
        } else {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
    }
    return name;
}

void print_usage(const char* exe) {
    std::printf("Usage: %s [--suite all|<name>]\n", exe);
    std::printf("Available suites:");
    const std::vector<SuiteEntry> suites = compiled_suites();
    if (suites.empty()) {
        std::printf(" (none compiled in)");
    } else {
        for (const SuiteEntry& suite : suites) {
            std::printf(" %s", suite.name);
        }
    }
    std::printf("\n");
}

SuiteResult run_one(const SuiteEntry& suite) {
    SuiteResult result;
    result.name = suite.name;

    std::printf("[RUN ] %s\n", suite.name);
    std::fflush(stdout);

    const auto start = std::chrono::steady_clock::now();
    try {
        suite.run();
        result.passed = true;
    } catch (const pgmp_test::AssertionFailure& e) {
        result.error = e.what();
    } catch (const std::exception& e) {
        result.error = std::string("uncaught std::exception: ") + e.what();
    } catch (...) {
        result.error = "uncaught unknown exception";
    }
    const auto end = std::chrono::steady_clock::now();
    result.elapsed_ms = std::chrono::duration<double, std::milli>(end - start).count();

    if (result.passed) {
        std::printf("[PASS] %s (%.1f ms)\n", suite.name, result.elapsed_ms);
    } else {
        std::printf("[FAIL] %s (%.1f ms): %s\n", suite.name, result.elapsed_ms, result.error.c_str());
    }
    std::fflush(stdout);
    return result;
}

} // namespace

int main(int argc, char** argv) {
    std::string requested = "all";
    bool suite_specified = false;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            print_usage(argv[0]);
            return 0;
        }
        if (arg == "--suite") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "ERROR: --suite requires a value\n");
                print_usage(argv[0]);
                return 2;
            }
            if (suite_specified) {
                std::fprintf(stderr, "ERROR: --suite may only be specified once\n");
                return 2;
            }
            requested = normalize_suite_name(argv[++i]);
            suite_specified = true;
            continue;
        }
        if (arg.rfind("--suite=", 0) == 0) {
            if (suite_specified) {
                std::fprintf(stderr, "ERROR: --suite may only be specified once\n");
                return 2;
            }
            requested = normalize_suite_name(arg.substr(8));
            suite_specified = true;
            continue;
        }
        std::fprintf(stderr, "ERROR: unknown argument: %s\n", arg.c_str());
        print_usage(argv[0]);
        return 2;
    }

    const std::vector<SuiteEntry> suites = compiled_suites();
    if (suites.empty()) {
        std::printf("[FAIL] no test suites were compiled into this binary\n");
        std::printf("=== SUMMARY: 0 passed, 0 failed, 0 total ===\n");
        return 1;
    }

    std::vector<SuiteEntry> selected;
    if (requested == "all") {
        selected = suites;
    } else {
        for (const SuiteEntry& suite : suites) {
            if (normalize_suite_name(suite.name) == requested) {
                selected.push_back(suite);
                break;
            }
        }
        if (selected.empty()) {
            std::fprintf(stderr, "ERROR: unknown suite: %s\n", requested.c_str());
            print_usage(argv[0]);
            std::printf("[FAIL] suite %s not found\n", requested.c_str());
            return 2;
        }
    }

    std::printf("=== PGMP v2 Test Runner (%zu suite%s) ===\n", selected.size(),
                selected.size() == 1 ? "" : "s");

    std::vector<SuiteResult> results;
    results.reserve(selected.size());
    size_t passed = 0;
    size_t failed = 0;

    for (const SuiteEntry& suite : selected) {
        SuiteResult result = run_one(suite);
        if (result.passed) {
            ++passed;
        } else {
            ++failed;
        }
        results.push_back(std::move(result));
    }

    std::printf("=== SUMMARY: %zu passed, %zu failed, %zu total ===\n", passed, failed,
                results.size());
    if (failed != 0) {
        std::printf("=== RESULT: FAIL ===\n");
        return 1;
    }
    std::printf("=== RESULT: PASS ===\n");
    return 0;
}
