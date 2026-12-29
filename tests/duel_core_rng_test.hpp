#pragma once

#include "duel_core_fixtures.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace duel_test {

using namespace pgmp::pvp;

inline void check_generator() {
    const std::filesystem::path root = repo_root();
    const std::string script =
        shell_quote((root / "tools" / "gen_pvp_catalog.py").string());
    PGMP_ASSERT_EQ(run_cmd("python3 " + script + " --check"), 0);
    pgmp_test::TempDir temp("duel_gen");
    const std::filesystem::path out = temp.file("catalog_data.inc");
    PGMP_ASSERT_EQ(run_cmd("python3 " + script + " --out " + shell_quote(out.string())), 0);
    const std::string committed = read_text(root / "src" / "pvp" / "catalog_data.inc");
    PGMP_ASSERT(!committed.empty());
    PGMP_ASSERT_EQ(read_text(out), committed);

    const std::string drinks_csv = read_text(root / "content" / "pvp" / "drinks.csv");
    PGMP_ASSERT(!drinks_csv.empty());
    const size_t first_nl = drinks_csv.find('\n');
    PGMP_ASSERT(first_nl != std::string::npos);
    const size_t second_nl = drinks_csv.find('\n', first_nl + 1);
    PGMP_ASSERT(second_nl != std::string::npos);
    const std::string row = drinks_csv.substr(first_nl + 1, second_nl - first_nl - 1);
    PGMP_ASSERT(!row.empty());

    auto setup_bad = [&](const std::string& name, const std::string& bad_drinks) {
        const std::filesystem::path dir = temp.file(name);
        write_text(dir / "drinks.csv", bad_drinks);
        for (const char* file : {"cards.csv", "rules.csv"}) {
            write_text(dir / file, read_text(root / "content" / "pvp" / file));
        }
        return dir;
    };
    const std::string out_arg = shell_quote(out.string());
    const std::string quiet = " >/dev/null 2>&1";
    const auto dup_id = setup_bad("dup_id", drinks_csv + row + "\n");
    PGMP_ASSERT(run_cmd("python3 " + script + " --content-dir " +
                        shell_quote(dup_id.string()) + " --out " + out_arg + quiet) != 0);
    std::string slug_row = row;
    const size_t comma = slug_row.find(',');
    PGMP_ASSERT(comma != std::string::npos);
    slug_row.replace(0, comma, "999");
    const auto dup_slug = setup_bad("dup_slug", drinks_csv + slug_row + "\n");
    PGMP_ASSERT(run_cmd("python3 " + script + " --content-dir " +
                        shell_quote(dup_slug.string()) + " --out " + out_arg + quiet) != 0);
    const auto no_header = setup_bad("no_header", drinks_csv.substr(first_nl + 1));
    PGMP_ASSERT(run_cmd("python3 " + script + " --content-dir " +
                        shell_quote(no_header.string()) + " --out " + out_arg + quiet) != 0);
}

inline void check_rng() {
    DuelRng a(0x123456789abcdef0ull);
    DuelRng b(0x123456789abcdef0ull);
    for (size_t s = 0; s < kRngStreamCount; ++s) {
        const RngStreamId stream = static_cast<RngStreamId>(s);
        for (int i = 0; i < 32; ++i) {
            PGMP_ASSERT_EQ(a.next_u64(stream), b.next_u64(stream));
        }
    }
    for (size_t s = 0; s < kRngStreamCount; ++s) {
        PGMP_ASSERT_EQ(a.cursor(static_cast<RngStreamId>(s)), static_cast<uint64_t>(32));
    }

    DuelRng c(987654321ull);
    DuelRng d(987654321ull);
    for (int i = 0; i < 100; ++i) {
        c.next_u64(RngStreamId::Dish);
    }
    PGMP_ASSERT_EQ(c.cursor(RngStreamId::Dish), static_cast<uint64_t>(100));
    PGMP_ASSERT_EQ(c.cursor(RngStreamId::Coin), static_cast<uint64_t>(0));
    for (RngStreamId stream :
         {RngStreamId::Shuffle, RngStreamId::Coin, RngStreamId::CardDraw,
          RngStreamId::RuleCandidate, RngStreamId::RandomTarget, RngStreamId::DecisionRoll}) {
        PGMP_ASSERT_EQ(c.next_u64(stream), d.next_u64(stream));
    }

    DuelRng u1(555u);
    DuelRng u2(555u);
    for (int i = 0; i < 50; ++i) {
        const int64_t v1 = u1.uniform_int(RngStreamId::Coin, 1, 6);
        const int64_t v2 = u2.uniform_int(RngStreamId::Coin, 1, 6);
        PGMP_ASSERT(v1 >= 1 && v1 <= 6);
        PGMP_ASSERT_EQ(v1, v2);
    }
    const std::vector<uint32_t> weights = {0u, 70u, 20u, 10u};
    DuelRng w1(777u);
    DuelRng w2(777u);
    for (int i = 0; i < 100; ++i) {
        const size_t i1 = w1.weighted_index(RngStreamId::CardDraw, weights);
        const size_t i2 = w2.weighted_index(RngStreamId::CardDraw, weights);
        PGMP_ASSERT(i1 >= 1u && i1 < weights.size());
        PGMP_ASSERT_EQ(i1, i2);
    }
    const std::vector<uint32_t> empty_weights;
    const std::vector<uint32_t> zero_weights = {0u, 0u};
    PGMP_ASSERT_EQ(w1.weighted_index(RngStreamId::CardDraw, empty_weights),
                   static_cast<size_t>(0));
    PGMP_ASSERT_EQ(w1.weighted_index(RngStreamId::CardDraw, zero_weights),
                   static_cast<size_t>(2));

    DuelRng r(2024u);
    for (size_t s = 0; s < kRngStreamCount; ++s) {
        const RngStreamId stream = static_cast<RngStreamId>(s);
        const int draws = static_cast<int>(s * 11u + 3u);
        for (int i = 0; i < draws; ++i) {
            r.next_u64(stream);
        }
    }
    std::vector<uint8_t> bytes;
    r.serialize(bytes);
    PGMP_ASSERT_EQ(bytes.size(), DuelRng::kSerializedBytes);
    DuelRng restored;
    restored.reseed(1u);
    size_t consumed = 0;
    PGMP_ASSERT(restored.deserialize(bytes.data(), bytes.size(), &consumed));
    PGMP_ASSERT_EQ(consumed, bytes.size());
    std::vector<uint8_t> bytes2;
    restored.serialize(bytes2);
    PGMP_ASSERT(bytes == bytes2);
    for (size_t s = 0; s < kRngStreamCount; ++s) {
        const RngStreamId stream = static_cast<RngStreamId>(s);
        for (int i = 0; i < 64; ++i) {
            PGMP_ASSERT_EQ(r.next_u64(stream), restored.next_u64(stream));
        }
    }
    PGMP_ASSERT(!restored.deserialize(bytes.data(), bytes.size() - 1, nullptr));
}

} // namespace duel_test
