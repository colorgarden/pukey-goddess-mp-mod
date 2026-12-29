#include "../tests/pvp_scenarios.hpp"
#include "../tests/scenarios.hpp"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

struct ScenarioEntry {
    const char* name;
    int default_iterations;
    bool (*run)(int);
};

std::string upper_ascii(std::string value) {
    for (char& c : value) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return value;
}

bool parse_positive_int(const char* text, int& out) {
    if (text == nullptr || *text == '\0') return false;
    char* end = nullptr;
    const long value = std::strtol(text, &end, 10);
    if (end == text || (end != nullptr && *end != '\0')) return false;
    if (value < 1 || value > 100000) return false;
    out = static_cast<int>(value);
    return true;
}

void print_usage(const char* exe) {
    std::printf("Usage: %s [--scenario all|S1|S2|S3|S4|P1|P2|P3|P4|P5|P6|P7] [--iterations N]\n", exe);
    std::printf("Default iterations: S1=1, S2=20, S3=1, S4=1, P1-P7=1\n");
}

} // namespace

int main(int argc, char** argv) {
    std::string requested = "ALL";
    bool scenario_set = false;
    bool iterations_set = false;
    int iterations_override = 0;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            print_usage(argv[0]);
            return 0;
        }
        if (arg == "--scenario") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "ERROR: --scenario requires a value\n");
                return 2;
            }
            requested = upper_ascii(argv[++i]);
            scenario_set = true;
            continue;
        }
        if (arg.rfind("--scenario=", 0) == 0) {
            requested = upper_ascii(arg.substr(11));
            scenario_set = true;
            continue;
        }
        if (arg == "--iterations") {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "ERROR: --iterations requires a value\n");
                return 2;
            }
            if (!parse_positive_int(argv[++i], iterations_override)) {
                std::fprintf(stderr, "ERROR: invalid --iterations value\n");
                return 2;
            }
            iterations_set = true;
            continue;
        }
        if (arg.rfind("--iterations=", 0) == 0) {
            if (!parse_positive_int(arg.c_str() + 13, iterations_override)) {
                std::fprintf(stderr, "ERROR: invalid --iterations value\n");
                return 2;
            }
            iterations_set = true;
            continue;
        }
        std::fprintf(stderr, "ERROR: unknown argument: %s\n", arg.c_str());
        print_usage(argv[0]);
        return 2;
    }

    const ScenarioEntry scenarios[] = {
        {"S1", 1, &run_scenario_s1},
        {"S2", 20, &run_scenario_s2},
        {"S3", 1, &run_scenario_s3},
        {"S4", 1, &run_scenario_s4},
        {"P1", 1, &run_pvp_scenario_p1},
        {"P2", 1, &run_pvp_scenario_p2},
        {"P3", 1, &run_pvp_scenario_p3},
        {"P4", 1, &run_pvp_scenario_p4},
        {"P5", 1, &run_pvp_scenario_p5},
        {"P6", 1, &run_pvp_scenario_p6},
        {"P7", 1, &run_pvp_scenario_p7},
    };

    std::vector<const ScenarioEntry*> selected;
    if (!scenario_set || requested == "ALL") {
        for (const ScenarioEntry& entry : scenarios) selected.push_back(&entry);
    } else {
        for (const ScenarioEntry& entry : scenarios) {
            if (requested == entry.name) {
                selected.push_back(&entry);
                break;
            }
        }
        if (selected.empty()) {
            std::fprintf(stderr, "ERROR: unknown scenario: %s\n", requested.c_str());
            print_usage(argv[0]);
            return 2;
        }
    }

    std::printf("=== PGMP Scenario Runner (%zu selected) ===\n", selected.size());
    size_t passed = 0;
    size_t failed = 0;
    for (const ScenarioEntry* entry : selected) {
        const int iterations = iterations_set ? iterations_override
                                              : entry->default_iterations;
        std::printf("[RUN ] %s (iterations=%d)\n", entry->name, iterations);
        std::fflush(stdout);
        const bool ok = entry->run(iterations);
        if (ok) {
            ++passed;
            std::printf("[PASS] %s (iterations=%d)\n", entry->name, iterations);
        } else {
            ++failed;
            std::printf("[FAIL] %s (iterations=%d)\n", entry->name, iterations);
        }
        std::fflush(stdout);
    }

    std::printf("=== SUMMARY: %zu passed, %zu failed, %zu total ===\n", passed, failed,
                selected.size());
    return failed == 0 ? 0 : 1;
}
