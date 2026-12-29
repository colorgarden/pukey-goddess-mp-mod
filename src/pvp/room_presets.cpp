#include "room_presets.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <utility>

namespace pgmp::pvp {

namespace {

std::string trim_copy(const std::string& s) {
    size_t b = 0;
    while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) {
        ++b;
    }
    size_t e = s.size();
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) {
        --e;
    }
    return s.substr(b, e - b);
}

std::string lower_copy(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string sanitize_preset_name(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (unsigned char c : raw) {
        if (c >= 0x20 && c != 0x7f) {
            out.push_back(static_cast<char>(c));
        }
    }
    out = trim_copy(out);
    if (out.size() > RoomPresetStore::kMaxNameBytes) {
        size_t cut = RoomPresetStore::kMaxNameBytes;
        while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0u) == 0x80u) {
            --cut;
        }
        out.resize(cut);
    }
    return out;
}

bool parse_i64(const std::string& text, int64_t& out) {
    const std::string t = trim_copy(text);
    if (t.empty()) {
        return false;
    }
    errno = 0;
    char* end = nullptr;
    const long long value = std::strtoll(t.c_str(), &end, 10);
    if (errno != 0 || end == t.c_str() || *end != '\0') {
        return false;
    }
    out = static_cast<int64_t>(value);
    return true;
}

bool parse_bool_field(const std::string& text, bool& out) {
    int64_t value = 0;
    if (!parse_i64(text, value)) {
        return false;
    }
    if (value != 0 && value != 1) {
        return false;
    }
    out = value != 0;
    return true;
}

bool parse_i32_field(const std::string& text, int32_t& out) {
    int64_t value = 0;
    if (!parse_i64(text, value) || value < INT32_MIN || value > INT32_MAX) {
        return false;
    }
    out = static_cast<int32_t>(value);
    return true;
}

bool parse_u32_field(const std::string& text, uint32_t& out) {
    int64_t value = 0;
    if (!parse_i64(text, value) || value < 0 || value > 4294967295LL) {
        return false;
    }
    out = static_cast<uint32_t>(value);
    return true;
}

bool parse_u32_list(const std::string& text, std::vector<uint32_t>& out) {
    out.clear();
    const std::string t = trim_copy(text);
    if (t.empty()) {
        return true;
    }
    size_t pos = 0;
    for (;;) {
        const size_t comma = t.find(',', pos);
        const std::string token = trim_copy(
            comma == std::string::npos ? t.substr(pos) : t.substr(pos, comma - pos));
        uint32_t value = 0;
        if (!parse_u32_field(token, value)) {
            return false;
        }
        out.push_back(value);
        if (comma == std::string::npos) {
            break;
        }
        pos = comma + 1;
    }
    return true;
}

bool parse_card_ranks_field(const std::string& text, std::vector<CardRank>& out) {
    out.clear();
    const std::string t = trim_copy(text);
    if (t.empty()) {
        return true;
    }
    size_t pos = 0;
    for (;;) {
        const size_t comma = t.find(',', pos);
        const std::string token = trim_copy(
            comma == std::string::npos ? t.substr(pos) : t.substr(pos, comma - pos));
        const size_t colon = token.find(':');
        if (colon == std::string::npos) {
            return false;
        }
        int64_t id = 0;
        int64_t rank = 0;
        if (!parse_i64(token.substr(0, colon), id) ||
            !parse_i64(token.substr(colon + 1), rank)) {
            return false;
        }
        if (id <= 0 || id > 4294967295LL || rank < 0 || rank > 255) {
            return false;
        }
        out.push_back(CardRank{static_cast<uint32_t>(id), static_cast<uint8_t>(rank)});
        if (comma == std::string::npos) {
            break;
        }
        pos = comma + 1;
    }
    return true;
}

bool parse_mode_field(const std::string& text, PvpMode& out) {
    const std::string v = lower_copy(trim_copy(text));
    if (v == "a" || v == "modea" || v == "modea_symmetric" || v == "mode_a") {
        out = PvpMode::ModeA_Symmetric;
        return true;
    }
    if (v == "b" || v == "modeb" || v == "modeb_clientfam" || v == "mode_b") {
        out = PvpMode::ModeB_ClientFam;
        return true;
    }
    return false;
}

const char* mode_file_token(PvpMode mode) {
    return mode == PvpMode::ModeB_ClientFam ? "B" : "A";
}

std::string join_u32_list(const std::vector<uint32_t>& ids) {
    std::string out;
    for (size_t i = 0; i < ids.size(); ++i) {
        if (i != 0) {
            out.push_back(',');
        }
        out += std::to_string(ids[i]);
    }
    return out;
}

std::string join_ranks(const std::vector<CardRank>& ranks) {
    std::string out;
    for (size_t i = 0; i < ranks.size(); ++i) {
        if (i != 0) {
            out.push_back(',');
        }
        out += std::to_string(ranks[i].card_id);
        out.push_back(':');
        out += std::to_string(static_cast<unsigned int>(ranks[i].rank));
    }
    return out;
}

} // namespace

RoomPresetStore::RoomPresetStore(const std::string& file_path) : file_path_(file_path) {}

void RoomPresetStore::set_file_path(const std::string& file_path) {
    if (file_path_ == file_path) {
        return;
    }
    file_path_ = file_path;
    presets_.clear();
    loaded_ = false;
}

std::string RoomPresetStore::serialize() const {
    std::ostringstream out;
    out << "; Pukey Goddess Shot Trick - PGMP v3 custom room presets\n"
        << "; Edit while the game is closed; invalid entries are ignored on load.\n"
        << "Version=1\n";
    for (size_t i = 0; i < presets_.size(); ++i) {
        const CustomRoomPreset& preset = presets_[i];
        const FairProfile& p = preset.profile;
        out << "\n[Preset." << (i + 1) << "]\n"
            << "Name=" << preset.name << "\n"
            << "Mode=" << mode_file_token(preset.mode) << "\n"
            << "Enabled=" << (p.enabled ? 1 : 0) << "\n"
            << "StartingCoins=" << p.starting_coins << "\n"
            << "FamStartingCoins=" << p.fam_starting_coins << "\n"
            << "PlayerLevel=" << p.player_level << "\n"
            << "PlayerXp=" << p.player_xp << "\n"
            << "AlcoholMax=" << p.alcohol_max << "\n"
            << "BaseHandLimit=" << p.base_hand_limit << "\n"
            << "InitialHandCount=" << p.initial_hand_count << "\n"
            << "Drinks=" << join_u32_list(p.unlocked_drink_ids) << "\n"
            << "Cards=" << join_u32_list(p.unlocked_card_ids) << "\n"
            << "Ranks=" << join_ranks(p.card_ranks) << "\n";
    }
    return out.str();
}

bool RoomPresetStore::load_from_string(const std::string& text, std::string* err) {
    presets_.clear();
    loaded_ = true;

    bool in_preset = false;
    bool entry_ok = true;
    CustomRoomPreset current;

    auto finalize_entry = [&]() {
        if (!in_preset) {
            return;
        }
        in_preset = false;
        if (!entry_ok) {
            return;
        }
        const std::string name = sanitize_preset_name(current.name);
        if (name.empty()) {
            return;
        }
        if (current.mode != PvpMode::ModeA_Symmetric &&
            current.mode != PvpMode::ModeB_ClientFam) {
            return;
        }
        if (!validate_fair_profile(current.profile, nullptr)) {
            return;
        }
        current.name = name;
        auto it = std::find_if(presets_.begin(), presets_.end(),
                               [&](const CustomRoomPreset& preset) {
                                   return preset.name == name;
                               });
        if (it != presets_.end()) {
            *it = current;
        } else if (presets_.size() < kMaxPresets) {
            presets_.push_back(current);
        }
    };

    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        const std::string trimmed = trim_copy(line);
        if (trimmed.empty() || trimmed[0] == ';' || trimmed[0] == '#') {
            continue;
        }
        if (trimmed.front() == '[') {
            finalize_entry();
            if (trimmed.back() != ']' || trimmed.size() < 2) {
                continue;
            }
            const std::string section =
                lower_copy(trim_copy(trimmed.substr(1, trimmed.size() - 2)));
            if (section.rfind("preset.", 0) == 0 && section.size() > 7) {
                in_preset = true;
                entry_ok = true;
                current = CustomRoomPreset{};
            }
            continue;
        }
        if (!in_preset) {
            continue;
        }
        const size_t eq = trimmed.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        const std::string key = lower_copy(trim_copy(trimmed.substr(0, eq)));
        const std::string val = trim_copy(trimmed.substr(eq + 1));
        if (key == "name") {
            current.name = val;
        } else if (key == "mode") {
            if (!parse_mode_field(val, current.mode)) {
                entry_ok = false;
            }
        } else if (key == "enabled") {
            if (!parse_bool_field(val, current.profile.enabled)) {
                entry_ok = false;
            }
        } else if (key == "startingcoins") {
            if (!parse_i32_field(val, current.profile.starting_coins)) {
                entry_ok = false;
            }
        } else if (key == "famstartingcoins") {
            if (!parse_i32_field(val, current.profile.fam_starting_coins)) {
                entry_ok = false;
            }
        } else if (key == "playerlevel") {
            if (!parse_u32_field(val, current.profile.player_level)) {
                entry_ok = false;
            }
        } else if (key == "playerxp") {
            if (!parse_u32_field(val, current.profile.player_xp)) {
                entry_ok = false;
            }
        } else if (key == "alcoholmax") {
            if (!parse_i32_field(val, current.profile.alcohol_max)) {
                entry_ok = false;
            }
        } else if (key == "basehandlimit") {
            if (!parse_i32_field(val, current.profile.base_hand_limit)) {
                entry_ok = false;
            }
        } else if (key == "initialhandcount") {
            if (!parse_i32_field(val, current.profile.initial_hand_count)) {
                entry_ok = false;
            }
        } else if (key == "drinks") {
            if (!parse_u32_list(val, current.profile.unlocked_drink_ids)) {
                entry_ok = false;
            }
        } else if (key == "cards") {
            if (!parse_u32_list(val, current.profile.unlocked_card_ids)) {
                entry_ok = false;
            }
        } else if (key == "ranks") {
            if (!parse_card_ranks_field(val, current.profile.card_ranks)) {
                entry_ok = false;
            }
        }
    }
    finalize_entry();
    if (err != nullptr) {
        err->clear();
    }
    return true;
}

bool RoomPresetStore::load(std::string* err) {
    presets_.clear();
    loaded_ = true;
    if (file_path_.empty()) {
        if (err != nullptr) {
            err->clear();
        }
        return true;
    }
    std::ifstream in(file_path_, std::ios::binary);
    if (!in.is_open()) {
        if (err != nullptr) {
            err->clear();
        }
        return true;
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    const bool ok = load_from_string(buffer.str(), err);
    if (!ok && err != nullptr && err->empty()) {
        *err = "failed to parse preset file";
    }
    return ok;
}

bool RoomPresetStore::persist(std::string* err) {
    if (file_path_.empty()) {
        if (err != nullptr) {
            err->clear();
        }
        return true;
    }
    std::ofstream out(file_path_, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        if (err != nullptr) {
            *err = "cannot write preset file: " + file_path_;
        }
        return false;
    }
    out << serialize();
    if (!out.good()) {
        if (err != nullptr) {
            *err = "failed while writing preset file: " + file_path_;
        }
        return false;
    }
    if (err != nullptr) {
        err->clear();
    }
    return true;
}

bool RoomPresetStore::save(const std::string& name, PvpMode mode, const FairProfile& profile,
                           std::string* err) {
    const std::string clean_name = sanitize_preset_name(name);
    if (clean_name.empty()) {
        if (err != nullptr) {
            *err = u8"预设名称不能为空";
        }
        return false;
    }
    if (mode != PvpMode::ModeA_Symmetric && mode != PvpMode::ModeB_ClientFam) {
        if (err != nullptr) {
            *err = "invalid pvp mode";
        }
        return false;
    }
    if (!validate_fair_profile(profile, err)) {
        return false;
    }
    if (!loaded_) {
        load(nullptr);
    }
    auto it = std::find_if(presets_.begin(), presets_.end(),
                           [&](const CustomRoomPreset& preset) {
                               return preset.name == clean_name;
                           });
    bool existed = false;
    CustomRoomPreset previous;
    if (it != presets_.end()) {
        existed = true;
        previous = *it;
        it->mode = mode;
        it->profile = profile;
    } else {
        if (presets_.size() >= kMaxPresets) {
            if (err != nullptr) {
                *err = u8"自定义预设已达上限 (32 个)";
            }
            return false;
        }
        presets_.push_back(CustomRoomPreset{clean_name, mode, profile});
    }
    if (!persist(err)) {
        if (existed) {
            auto restored = std::find_if(presets_.begin(), presets_.end(),
                                         [&](const CustomRoomPreset& preset) {
                                             return preset.name == clean_name;
                                         });
            if (restored != presets_.end()) {
                *restored = previous;
            }
        } else {
            presets_.erase(std::remove_if(presets_.begin(), presets_.end(),
                                          [&](const CustomRoomPreset& preset) {
                                              return preset.name == clean_name;
                                          }),
                           presets_.end());
        }
        return false;
    }
    return true;
}

bool RoomPresetStore::erase(const std::string& name, std::string* err) {
    if (!loaded_) {
        load(nullptr);
    }
    const std::string clean_name = sanitize_preset_name(name);
    auto it = std::find_if(presets_.begin(), presets_.end(),
                           [&](const CustomRoomPreset& preset) {
                               return preset.name == clean_name;
                           });
    if (it == presets_.end()) {
        if (err != nullptr) {
            *err = u8"找不到预设: " + clean_name;
        }
        return false;
    }
    CustomRoomPreset backup = *it;
    presets_.erase(it);
    if (!persist(err)) {
        presets_.push_back(std::move(backup));
        return false;
    }
    return true;
}

} // namespace pgmp::pvp
