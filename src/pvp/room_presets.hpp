#pragma once

#include "room_model.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace pgmp::pvp {

struct CustomRoomPreset {
    std::string name;
    PvpMode mode = PvpMode::ModeA_Symmetric;
    FairProfile profile;
};

class RoomPresetStore {
public:
    static constexpr size_t kMaxPresets = 32;
    static constexpr size_t kMaxNameBytes = 64;

    RoomPresetStore() = default;
    explicit RoomPresetStore(const std::string& file_path);

    void set_file_path(const std::string& file_path);
    const std::string& file_path() const noexcept { return file_path_; }

    bool load(std::string* err = nullptr);
    bool save(const std::string& name, PvpMode mode, const FairProfile& profile,
              std::string* err = nullptr);
    bool erase(const std::string& name, std::string* err = nullptr);

    const std::vector<CustomRoomPreset>& presets() const noexcept { return presets_; }
    bool loaded() const noexcept { return loaded_; }

    std::string serialize() const;
    bool load_from_string(const std::string& text, std::string* err = nullptr);

    char name_input[kMaxNameBytes + 1] = u8"我的规则";
    std::string ui_status;
    bool ui_status_error = false;

private:
    bool persist(std::string* err);

    std::string file_path_;
    std::vector<CustomRoomPreset> presets_;
    bool loaded_ = false;
};

} // namespace pgmp::pvp
