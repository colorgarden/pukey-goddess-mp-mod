#pragma once

#include "net_tcp.hpp"
#include "save_path.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>

namespace pgmp {

struct ModConfig {
    int config_version = 2;
    NetConfig net{};
    bool sync_board             = true;
    bool sync_cards             = true;
    bool sync_coins             = true;
    bool sync_coin_flip         = true;
    bool sync_fam_rules         = true;
    bool sync_alcohol           = true;
    bool sync_souls             = true;
    bool fair_pvp               = true;
    bool save_guard             = true;
    SaveIsolationMode save_mode = SaveIsolationMode::Redirect;
    std::string mp_save_folder  = "SaveGames_MP";
    bool fallback_ai_on_timeout = true;
    bool show_overlay_on_start  = true;
};

inline std::string trim_str(const std::string& s) {
    size_t b = 0;
    while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    size_t e = s.size();
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

inline std::string lower_str(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Accepts "host", "host:port", "[ipv6]:port". When an explicit port is present
// it overrides `port` and is stripped from `host`; otherwise host is unchanged.
inline bool parse_host_port(std::string& host, uint16_t& port) {
    std::string h = trim_str(host);
    if (h.empty()) {
        host.clear();
        return false;
    }
    std::string port_text;
    if (h.front() == '[') {
        const size_t close = h.find(']');
        if (close == std::string::npos) return false;
        if (close + 1 >= h.size() || h[close + 1] != ':') {
            host = h.substr(1, close - 1);
            return false;
        }
        port_text = h.substr(close + 2);
        h = h.substr(1, close - 1);
    } else {
        const size_t first = h.find(':');
        if (first == std::string::npos || h.find(':', first + 1) != std::string::npos) {
            host = h;
            return false;
        }
        port_text = h.substr(first + 1);
        h = h.substr(0, first);
    }
    if (h.empty() || port_text.empty()) {
        host = h;
        return false;
    }
    for (char c : port_text) {
        if (!std::isdigit(static_cast<unsigned char>(c))) return false;
    }
    const long value = std::strtol(port_text.c_str(), nullptr, 10);
    if (value < 1 || value > 65535) return false;
    host = h;
    port = static_cast<uint16_t>(value);
    return true;
}

inline bool save_config_ini(const std::string& path, const ModConfig& cfg) {
    std::ofstream f(path, std::ios::trunc);
    if (!f.is_open()) return false;

    const char* mode_str = "offline";
    if (cfg.net.role == Role::Host) mode_str = "host";
    else if (cfg.net.role == Role::Client) mode_str = "client";

    f << "; Pukey Goddess Shot Trick - Custom TCP Multiplayer Mod Config\n"
      << "; Press F8 in-game to toggle the Multiplayer Control Panel\n"
      << "; Press F9 in-game to force Board/Status resync\n\n"
      << "[Meta]\n"
      << "ConfigVersion=" << cfg.config_version << "\n\n"
      << "[Network]\n"
      << "Mode=" << mode_str << "\n"
      << "Host=" << cfg.net.host << "\n"
      << "Port=" << cfg.net.port << "\n"
      << "PlayerName=" << cfg.net.player_name << "\n"
      << "AutoReconnect=" << (cfg.net.auto_reconnect ? 1 : 0) << "\n"
      << "WaitTimeoutMs=" << cfg.net.wait_timeout_ms << "\n\n"
      << "[Gameplay]\n"
      << "SyncBoard=" << (cfg.sync_board ? 1 : 0) << "\n"
      << "SyncCards=" << (cfg.sync_cards ? 1 : 0) << "\n"
      << "SyncCoins=" << (cfg.sync_coins ? 1 : 0) << "\n"
      << "SyncCoinFlip=" << (cfg.sync_coin_flip ? 1 : 0) << "\n"
      << "SyncFamRules=" << (cfg.sync_fam_rules ? 1 : 0) << "\n"
      << "SyncAlcohol=" << (cfg.sync_alcohol ? 1 : 0) << "\n"
      << "SyncSouls=" << (cfg.sync_souls ? 1 : 0) << "\n"
      << "FairPvP=" << (cfg.fair_pvp ? 1 : 0) << "\n"
      << "FallbackToAIOnTimeout=" << (cfg.fallback_ai_on_timeout ? 1 : 0) << "\n"
      << "ShowOverlayOnStart=" << (cfg.show_overlay_on_start ? 1 : 0) << "\n\n"
      << "[Isolation]\n"
      << "SaveGuard=" << (cfg.save_guard ? 1 : 0) << "\n"
      << "SaveMode=" << (cfg.save_mode == SaveIsolationMode::Block ? "block" : "redirect") << "\n"
      << "MPSaveFolder=" << cfg.mp_save_folder << "\n";
    return true;
}

inline ModConfig load_config_ini(const std::string& path) {
    ModConfig cfg{};
    cfg.net.role = Role::Host;
    cfg.net.host = "127.0.0.1";
    cfg.net.port = DEFAULT_PORT;
    cfg.net.player_name = "Player";

    std::ifstream f(path);
    if (!f.is_open()) {
        save_config_ini(path, cfg);
        return cfg;
    }

    std::string line;
    while (std::getline(f, line)) {
        auto semi = line.find(';');
        if (semi != std::string::npos) line = line.substr(0, semi);
        auto hash = line.find('#');
        if (hash != std::string::npos) line = line.substr(0, hash);
        line = trim_str(line);
        if (line.empty() || line[0] == '[') continue;

        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = lower_str(trim_str(line.substr(0, eq)));
        std::string val = trim_str(line.substr(eq + 1));

        if (key == "configversion") {
            int v = std::atoi(val.c_str());
            if (v >= 2) cfg.config_version = v;
        } else if (key == "mode") {
            std::string lv = lower_str(val);
            if (lv == "host") cfg.net.role = Role::Host;
            else if (lv == "client") cfg.net.role = Role::Client;
            else cfg.net.role = Role::Offline;
        } else if (key == "host") {
            if (!val.empty()) cfg.net.host = val;
        } else if (key == "port") {
            int p = std::atoi(val.c_str());
            if (p > 0 && p <= 65535) cfg.net.port = static_cast<uint16_t>(p);
        } else if (key == "playername") {
            if (!val.empty()) cfg.net.player_name = val.substr(0, 31);
        } else if (key == "autoreconnect") {
            cfg.net.auto_reconnect = (std::atoi(val.c_str()) != 0);
        } else if (key == "waittimeoutms") {
            int t = std::atoi(val.c_str());
            if (t >= 3000 && t <= 300000) cfg.net.wait_timeout_ms = t;
        } else if (key == "syncboard") {
            cfg.sync_board = (std::atoi(val.c_str()) != 0);
        } else if (key == "synccards") {
            cfg.sync_cards = (std::atoi(val.c_str()) != 0);
        } else if (key == "synccoins") {
            cfg.sync_coins = (std::atoi(val.c_str()) != 0);
        } else if (key == "synccoinflip") {
            cfg.sync_coin_flip = (std::atoi(val.c_str()) != 0);
        } else if (key == "syncfamrules") {
            cfg.sync_fam_rules = (std::atoi(val.c_str()) != 0);
        } else if (key == "syncalcohol") {
            cfg.sync_alcohol = (std::atoi(val.c_str()) != 0);
        } else if (key == "syncsouls") {
            cfg.sync_souls = (std::atoi(val.c_str()) != 0);
        } else if (key == "fairpvp") {
            cfg.fair_pvp = (std::atoi(val.c_str()) != 0);
        } else if (key == "saveguard") {
            cfg.save_guard = (std::atoi(val.c_str()) != 0);
        } else if (key == "savemode") {
            cfg.save_mode = (lower_str(val) == "block") ? SaveIsolationMode::Block
                                                        : SaveIsolationMode::Redirect;
        } else if (key == "mpsavefolder") {
            if (!val.empty()) cfg.mp_save_folder = val;
        } else if (key == "fallbacktoaiontimeout") {
            cfg.fallback_ai_on_timeout = (std::atoi(val.c_str()) != 0);
        } else if (key == "showoverlayonstart") {
            cfg.show_overlay_on_start = (std::atoi(val.c_str()) != 0);
        }
    }
    return cfg;
}

} // namespace pgmp
