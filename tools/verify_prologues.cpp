#include "../src/game_offsets.hpp"
#include "../src/hook_manifest.hpp"
#include "../src/save_isolation.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace {

struct PeSection {
    uint16_t number = 0;
    uint32_t virtual_size = 0;
    uint32_t virtual_address = 0;
    uint32_t raw_size = 0;
    uint32_t raw_ptr = 0;
};

uint16_t rd16(const std::vector<uint8_t>& b, size_t o) {
    if (o + 2 > b.size()) return 0;
    return static_cast<uint16_t>(static_cast<uint16_t>(b[o]) |
                                 (static_cast<uint16_t>(b[o + 1]) << 8));
}

uint32_t rd32(const std::vector<uint8_t>& b, size_t o) {
    if (o + 4 > b.size()) return 0;
    return static_cast<uint32_t>(b[o]) |
           (static_cast<uint32_t>(b[o + 1]) << 8) |
           (static_cast<uint32_t>(b[o + 2]) << 16) |
           (static_cast<uint32_t>(b[o + 3]) << 24);
}

bool read_binary_file(const char* path, std::vector<uint8_t>& out) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in.is_open()) return false;
    const std::streamoff size = in.tellg();
    if (size <= 0) return false;
    out.resize(static_cast<size_t>(size));
    in.seekg(0, std::ios::beg);
    in.read(reinterpret_cast<char*>(out.data()), size);
    return in.good() || in.eof();
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::printf("Usage: %s <path-to-shipping-exe>\n", argv[0]);
        return 2;
    }

    std::vector<uint8_t> data;
    if (!read_binary_file(argv[1], data)) {
        std::printf("[FAIL] cannot read file: %s\n", argv[1]);
        return 1;
    }

    if (data.size() < 0x40 || data[0] != 'M' || data[1] != 'Z') {
        std::printf("[FAIL] not a PE file (missing MZ header)\n");
        return 1;
    }

    const uint32_t pe_off = rd32(data, 0x3C);
    if (static_cast<uint64_t>(pe_off) + 24 > data.size() ||
        data[pe_off] != 'P' || data[pe_off + 1] != 'E' ||
        data[pe_off + 2] != 0 || data[pe_off + 3] != 0) {
        std::printf("[FAIL] invalid PE header\n");
        return 1;
    }

    const uint16_t machine = rd16(data, pe_off + 4);
    const uint16_t num_sections = rd16(data, pe_off + 6);
    const uint32_t timestamp = rd32(data, pe_off + 8);
    const uint16_t opt_size = rd16(data, pe_off + 20);
    const size_t opt_off = static_cast<size_t>(pe_off) + 24;

    if (opt_size < 60 || opt_off + opt_size > data.size()) {
        std::printf("[FAIL] truncated PE optional header\n");
        return 1;
    }

    const uint16_t opt_magic = rd16(data, opt_off);
    const uint32_t image_size = rd32(data, opt_off + 56);

    bool headers_ok = true;
    if (machine != 0x8664) {
        std::printf("[FAIL] PE machine=0x%04X (expected 0x8664 x64)\n", machine);
        headers_ok = false;
    }
    if (opt_magic != 0x20B) {
        std::printf("[FAIL] PE optional magic=0x%04X (expected 0x20B PE32+)\n", opt_magic);
        headers_ok = false;
    }
    if (timestamp != ue::PE_EXPECTED_TIMESTAMP) {
        std::printf("[FAIL] PE timestamp=0x%08X (expected 0x%08X)\n",
                    timestamp, ue::PE_EXPECTED_TIMESTAMP);
        headers_ok = false;
    } else {
        std::printf("[PASS] PE timestamp=0x%08X\n", timestamp);
    }
    if (image_size != ue::PE_EXPECTED_IMAGE_SIZE) {
        std::printf("[FAIL] PE image size=0x%08X (expected 0x%08X)\n",
                    image_size, ue::PE_EXPECTED_IMAGE_SIZE);
        headers_ok = false;
    } else {
        std::printf("[PASS] PE image size=0x%08X\n", image_size);
    }

    std::vector<PeSection> sections;
    const size_t sec_off = opt_off + opt_size;
    for (uint16_t i = 0; i < num_sections; ++i) {
        const size_t o = sec_off + static_cast<size_t>(i) * 40;
        if (o + 40 > data.size()) {
            std::printf("[FAIL] truncated section table at index %u\n", i);
            return 1;
        }
        PeSection sec{};
        sec.number = i;
        sec.virtual_size = rd32(data, o + 8);
        sec.virtual_address = rd32(data, o + 12);
        sec.raw_size = rd32(data, o + 16);
        sec.raw_ptr = rd32(data, o + 20);
        sections.push_back(sec);
    }

    size_t passed = 0;
    for (const auto& spec : pgmp::kPrologueManifest) {
        const PeSection* match = nullptr;
        for (const auto& sec : sections) {
            const uint64_t rva = spec.rva;
            const uint64_t va = sec.virtual_address;
            const uint64_t raw_end = va + sec.raw_size;
            if (rva >= va && rva + spec.patch_len <= raw_end) {
                match = &sec;
                break;
            }
        }

        if (!match) {
            std::printf("[FAIL] %-32s rva=0x%08llX (not file-backed in any section)\n",
                        spec.name, static_cast<unsigned long long>(spec.rva));
            continue;
        }

        const uint64_t file_off = static_cast<uint64_t>(match->raw_ptr) + (spec.rva - match->virtual_address);
        if (file_off + spec.patch_len > data.size()) {
            std::printf("[FAIL] %-32s rva=0x%08llX (file offset out of range)\n",
                        spec.name, static_cast<unsigned long long>(spec.rva));
            continue;
        }

        const uint8_t* actual = data.data() + file_off;
        if (pgmp::verify_prologue_bytes(spec, actual, spec.patch_len)) {
            ++passed;
            std::printf("[PASS] %-32s rva=0x%08llX len=%u\n",
                        spec.name, static_cast<unsigned long long>(spec.rva),
                        static_cast<unsigned>(spec.patch_len));
        } else {
            std::printf("[FAIL] %-32s rva=0x%08llX len=%u bytes mismatch\n",
                        spec.name, static_cast<unsigned long long>(spec.rva),
                        static_cast<unsigned>(spec.patch_len));
        }
    }

    size_t ach_passed = 0;
    for (const auto& site : pgmp::kAchievementCallsitePatches) {
        const PeSection* match = nullptr;
        for (const auto& sec : sections) {
            const uint64_t rva = site.rva;
            const uint64_t va = sec.virtual_address;
            const uint64_t raw_end = va + sec.raw_size;
            if (rva >= va && rva + 5 <= raw_end) {
                match = &sec;
                break;
            }
        }
        if (!match) {
            std::printf("[FAIL] %-32s rva=0x%08llX (not file-backed)\n",
                        site.name, static_cast<unsigned long long>(site.rva));
            continue;
        }
        const uint64_t file_off = static_cast<uint64_t>(match->raw_ptr) + (site.rva - match->virtual_address);
        if (file_off + 5 <= data.size() &&
            std::memcmp(data.data() + file_off, site.original, 5) == 0) {
            ++ach_passed;
            std::printf("[PASS] %-32s rva=0x%08llX len=5\n",
                        site.name, static_cast<unsigned long long>(site.rva));
        } else {
            std::printf("[FAIL] %-32s rva=0x%08llX len=5 bytes mismatch\n",
                        site.name, static_cast<unsigned long long>(site.rva));
        }
    }

    const size_t total = pgmp::kPrologueSpecCount;
    const size_t ach_total = pgmp::kAchievementCallsitePatches.size();
    std::printf("Summary: %zu/%zu prologues passed, %zu/%zu achievement callsites passed, PE headers %s\n",
                passed, total, ach_passed, ach_total, headers_ok ? "OK" : "MISMATCH");
    return (headers_ok && passed == total && ach_passed == ach_total) ? 0 : 1;
}
