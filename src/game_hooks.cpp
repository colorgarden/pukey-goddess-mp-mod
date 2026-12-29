// allow: SIZE_OK — cohesive orchestrator owning hook lifecycle, game-thread dispatch, and module wiring.
#include "game_hooks.hpp"

#include "game_offsets.hpp"
#include "pvp/pvp_runtime.hpp"
#include "remote_apply_guard.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <thread>

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #include <windows.h>
#endif

namespace pgmp {

namespace {

using FnProcessEvent      = bool (*)(void*, void*, void*);
using FnExecStart         = void (*)(void*, void*, void*);
using FnStateTransition   = void (*)(void*);
using FnSelectFamSkill    = void* (*)(void*);
using FnAddRuleGauge      = void (*)(void*, void*, void*);
using FnResetRuleGauge    = void (*)(void*);
using FnApplyFamCombo     = void (*)(void*, void*, void*);
using FnSetCoinInternal   = void (*)(void*, void*, void*, void*);
using FnPayRuleCost       = void (*)(void*, void*, void*);
using FnDrink             = bool (*)(void*, void*, void*);
using FnStatusInt         = void (*)(void*, int32_t);
using FnStatusIntBool     = void (*)(void*, int32_t, bool);
using FnStatusVoid        = void (*)(void*);
using FnAcquireSoul       = void (*)(void*, void*);
using FnResetRunState     = void (*)(void*);

constexpr size_t kLogRingMax = 250;
constexpr uint64_t kSnapshotRefreshIntervalMs = 100;
constexpr uintptr_t kRvaInteractObjectInteractedImpl = 0x04DC9450u;

std::string join_mod_path(const std::string& dir, const char* file) {
    if (dir.empty()) return std::string(file);
    const char last = dir.back();
    if (last == '/' || last == '\\') return dir + file;
#ifdef _WIN32
    return dir + "\\" + file;
#else
    return dir + "/" + file;
#endif
}

std::wstring ascii_to_wide(const std::string& text) {
    std::wstring out;
    out.reserve(text.size());
    for (unsigned char c : text) {
        out.push_back(static_cast<wchar_t>(c));
    }
    return out;
}

bool valid_object(const void* ptr) {
    if (!ptr) return false;
    const auto& ctx = GameContext::instance();
    if (ctx.test_mode()) return true;
    const uintptr_t base = ctx.module_base();
    return base != 0 && ue::is_valid_uobject(base, ptr);
}

std::string fstring_to_ascii(const ue::FString& fs) {
    if (!fs.Data.Data || fs.Data.Num <= 1 || fs.Data.Num > 256) return {};
    std::string out;
    out.reserve(static_cast<size_t>(fs.Data.Num));
    for (int32_t i = 0; i < fs.Data.Num - 1; ++i) {
        const wchar_t wc = fs.Data.Data[i];
        out.push_back((wc >= 32 && wc < 127) ? static_cast<char>(wc) : '?');
    }
    return out;
}

uint8_t clamp_u8(int32_t value) {
    if (value < 0) return 0u;
    if (value > 255) return 255u;
    return static_cast<uint8_t>(value);
}

DrinkerFullState to_drinker_full(const DrinkerState& s) {
    DrinkerFullState f{};
    f.busted = s.busted != 0;
    f.alcohol_current = s.alcohol_current;
    f.alcohol_previous = s.alcohol_previous;
    f.alcohol_max = s.alcohol_max;
    f.alcohol_percent = s.alcohol_percent;
    f.level = s.level;
    f.total_tp = s.total_tp;
    f.total_alcohol_consumed = s.total_alcohol_consumed;
    f.alcohol_state = s.alcohol_state;
    f.last_drink_power = s.last_drink_power;
    f.lp = s.lp;
    f.max_lp = s.max_lp;
    return f;
}

SoulFullState to_soul_full(const SoulModifierTotalsState& s) {
    SoulFullState f{};
    f.alcohol_max_bonus = s.alcohol_max_bonus;
    f.free_change_count_bonus = s.free_change_count_bonus;
    f.hand_limit_bonus = s.hand_limit_bonus;
    f.required_alcohol_offset = s.required_alcohol_offset;
    f.coin_gained_multiplier = s.coin_gained_multiplier;
    std::memcpy(f.raw_passive_bytes.data(), s.raw_passive_bytes, SOUL_RAW_STATE_BYTES);
    std::memcpy(f.raw_round_bytes.data(), s.raw_round_bytes, SOUL_RAW_STATE_BYTES);
    f.acquired_soul_ids = s.acquired_soul_ids;
    f.acquired_soul_counts = s.acquired_soul_counts;
    f.is_reset = s.is_reset != 0;
    f.fair_pvp_baseline = s.fair_pvp_baseline != 0;
    return f;
}

void* status_comp_for(void* main_game_sub, uintptr_t drinker_offset) {
    if (!valid_object(main_game_sub)) return nullptr;
    void* drinker = ue::read_mem<void*>(main_game_sub, drinker_offset);
    if (!valid_object(drinker)) return nullptr;
    void* comp = ue::read_mem<void*>(drinker, ue::off::Drinker_StatusComp);
    return valid_object(comp) ? comp : nullptr;
}

DrinkerFullState capture_drinker_full(void* main_game_sub, uintptr_t drinker_offset,
                                      void* progress_sub) {
    DrinkerFullState out{};
    void* sc = status_comp_for(main_game_sub, drinker_offset);
    if (sc) {
        out.busted = ue::read_mem<uint8_t>(sc, ue::off::Status_bBusted) != 0;
        out.alcohol_state = ue::read_mem<uint8_t>(sc, ue::off::Status_AlcoholState);
        out.alcohol_current = ue::read_mem<int32_t>(sc, ue::off::Status_AlcoholCurrent);
        out.alcohol_previous = ue::read_mem<int32_t>(sc, ue::off::Status_AlcoholPrevious);
        out.alcohol_max = ue::read_mem<int32_t>(sc, ue::off::Status_AlcoholMax);
        out.alcohol_percent = ue::read_mem<float>(sc, ue::off::Status_AlcoholPercent);
        out.level = ue::read_mem<int32_t>(sc, ue::off::Status_Level);
        out.total_tp = ue::read_mem<int32_t>(sc, ue::off::Status_TotalTP);
        out.total_alcohol_consumed =
            ue::read_mem<int32_t>(sc, ue::off::Status_TotalAlcoholConsumed);
        out.last_drink_power =
            static_cast<int32_t>(ue::read_mem<uint8_t>(sc, ue::off::Status_LastDrinkAlcoholPower));
    }
    if (valid_object(progress_sub)) {
        out.lp = ue::read_mem<int32_t>(progress_sub, ue::off::Progress_CurrentLP);
        out.max_lp = ue::read_mem<int32_t>(progress_sub, ue::off::Progress_CurrentMaxLP);
    }
    return out;
}

void write_drinker_status(void* status_comp, const DrinkerFullState& state) {
    if (!status_comp) return;
    ue::write_mem<uint8_t>(status_comp, ue::off::Status_bBusted, state.busted ? 1u : 0u);
    ue::write_mem<int32_t>(status_comp, ue::off::Status_AlcoholCurrent, state.alcohol_current);
    ue::write_mem<int32_t>(status_comp, ue::off::Status_AlcoholPrevious, state.alcohol_previous);
    ue::write_mem<int32_t>(status_comp, ue::off::Status_AlcoholMax, state.alcohol_max);
    ue::write_mem<float>(status_comp, ue::off::Status_AlcoholPercent, state.alcohol_percent);
    ue::write_mem<int32_t>(status_comp, ue::off::Status_Level, state.level);
    ue::write_mem<int32_t>(status_comp, ue::off::Status_TotalTP, state.total_tp);
    ue::write_mem<int32_t>(status_comp, ue::off::Status_TotalAlcoholConsumed,
                           state.total_alcohol_consumed);
    ue::write_mem<uint8_t>(status_comp, ue::off::Status_AlcoholState, state.alcohol_state);
    ue::write_mem<uint8_t>(status_comp, ue::off::Status_LastDrinkAlcoholPower,
                           clamp_u8(state.last_drink_power));
}

bool readable_range(uintptr_t addr, size_t len) {
    if (addr == 0 || len == 0) return false;
    if (addr > UINTPTR_MAX - len) return false;
#ifdef _WIN32
    const uint8_t* cur = reinterpret_cast<const uint8_t*>(addr);
    size_t remaining = len;
    while (remaining > 0) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(cur, &mbi, sizeof(mbi)) != sizeof(mbi)) return false;
        if (mbi.State != MEM_COMMIT) return false;
        if ((mbi.Protect & PAGE_GUARD) != 0) return false;
        const DWORD prot = mbi.Protect & 0xFF;
        if (prot == PAGE_NOACCESS) return false;
        const uintptr_t cur_addr = reinterpret_cast<uintptr_t>(cur);
        const uintptr_t region_end =
            reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        if (region_end <= cur_addr) return false;
        const size_t step = static_cast<size_t>(region_end - cur_addr);
        if (step >= remaining) return true;
        cur += step;
        remaining -= step;
    }
    return true;
#else
    const uintptr_t end = addr + len;
    std::ifstream maps("/proc/self/maps");
    std::string line;
    while (std::getline(maps, line)) {
        unsigned long long start = 0;
        unsigned long long stop = 0;
        char perms[8]{};
        if (std::sscanf(line.c_str(), "%llx-%llx %7s", &start, &stop, perms) != 3) continue;
        if (perms[0] != 'r') continue;
        if (addr >= static_cast<uintptr_t>(start) &&
            end <= static_cast<uintptr_t>(stop)) {
            return true;
        }
    }
    return false;
#endif
}

bool is_card_packet(MsgType type) {
    switch (type) {
        case MsgType::DeckSync:
        case MsgType::BoardSync:
        case MsgType::CoinFlip:
        case MsgType::GlassSelect:
        case MsgType::DrinkPlayed:
        case MsgType::TrickUsed:
        case MsgType::DeckMutation:
        case MsgType::CardInventorySync:
        case MsgType::TrickCanceled:
        case MsgType::CardStateSync:
            return true;
        default:
            return false;
    }
}

} // namespace

MultiplayerEngine::MultiplayerEngine() : status_(GameContext::instance(), net_) {}

MultiplayerEngine& MultiplayerEngine::instance() {
    static MultiplayerEngine* engine = new MultiplayerEngine();
    return *engine;
}

void MultiplayerEngine::push_log(const std::string& line) {
    {
        std::lock_guard<std::mutex> lock(ui_log_mtx_);
        log_ring_.push_back(line);
        if (log_ring_.size() > kLogRingMax) log_ring_.pop_front();
    }
    if (log_path_.empty()) return;
    std::lock_guard<std::mutex> file_lock(log_file_mtx_);
    std::ofstream file(log_path_, std::ios::app);
    if (file.is_open()) {
        file << line << "\n";
    }
}

std::vector<std::string> MultiplayerEngine::drain_recent_logs() {
    std::lock_guard<std::mutex> lock(ui_log_mtx_);
    std::vector<std::string> out(log_ring_.begin(), log_ring_.end());
    log_ring_.clear();
    return out;
}

ModConfig MultiplayerEngine::config() const {
    std::lock_guard<std::mutex> lock(cfg_mtx_);
    return cfg_;
}

LiveGameSnapshotV2 MultiplayerEngine::snapshot() const {
    return GameContext::instance().snapshot();
}

uint64_t MultiplayerEngine::blocked_save_count() const {
    return SaveIsolation::instance().blocked_save_count();
}

uint64_t MultiplayerEngine::blocked_file_write_count() const {
    return SaveIsolation::instance().blocked_file_write_count();
}

uint64_t MultiplayerEngine::redirected_save_op_count() const {
    return SaveIsolation::instance().redirected_file_op_count();
}

std::string MultiplayerEngine::net_status_text() const {
    if (net_.role() == Role::Offline) return "offline";
    return net_.status_summary();
}

bool MultiplayerEngine::is_in_game() const {
    return valid_object(GameContext::instance().main_game_sub());
}

void MultiplayerEngine::publish_meta_snapshot() {
    GameContext& ctx = GameContext::instance();
    std::string local_name;
    {
        std::lock_guard<std::mutex> lk(cfg_mtx_);
        local_name = cfg_.net.player_name;
    }
    const std::string peer_name = net_.peer_name();
    const bool connected = net_.is_connected();
    const uint32_t rtt_ms = net_.rtt_ms();
    ctx.set_net_identity(local_name, peer_name, connected, rtt_ms);
    LiveGameSnapshotV2 snap = ctx.snapshot();
    snap.net_status = net_status_text();
    snap.peer_connected = connected;
    snap.in_game = is_in_game();
    snap.rtt_ms = rtt_ms;
    snap.local_player_name = local_name;
    snap.peer_name = peer_name;
    snap.save_guard_active = save_guard_active_.load();
    snap.fair_pvp = fair_pvp_active_.load();
    snap.hooks_ok = hooks_ok_.load();
    ctx.publish_snapshot(snap);
}

void MultiplayerEngine::update_meta_in_context(bool refresh_live) {
    GameContext& ctx = GameContext::instance();
    std::string local_name;
    {
        std::lock_guard<std::mutex> lk(cfg_mtx_);
        local_name = cfg_.net.player_name;
    }
    ctx.set_net_status(net_status_text());
    ctx.set_net_identity(local_name, net_.peer_name(), net_.is_connected(), net_.rtt_ms());
    ctx.set_save_guard_active(save_guard_active_.load());
    ctx.set_fair_pvp(fair_pvp_active_.load());
    ctx.set_hooks_ok(hooks_ok_.load());
    if (refresh_live) {
        ctx.refresh_snapshot();
    } else {
        publish_meta_snapshot();
    }
}

bool MultiplayerEngine::verify_pe_and_prologues(std::string& reason) const {
    reason.clear();
    const uintptr_t base = module_base_;
    if (base == 0) {
        reason = "null module base";
        return false;
    }
    if (!readable_range(base, 0x40)) {
        reason = "module DOS header unreadable";
        return false;
    }
    const auto* bytes = reinterpret_cast<const uint8_t*>(base);
    if (bytes[0] != 'M' || bytes[1] != 'Z') {
        reason = "missing MZ header";
        return false;
    }
    uint32_t pe_off = 0;
    std::memcpy(&pe_off, bytes + 0x3C, sizeof(pe_off));
    if (pe_off < 0x40 || pe_off > 0x10000) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "invalid PE e_lfanew=0x%08X", pe_off);
        reason = buf;
        return false;
    }
    const uintptr_t pe_addr = base + pe_off;
    if (!readable_range(pe_addr, 24 + 64)) {
        reason = "PE headers unreadable";
        return false;
    }
    const uint8_t* pe = reinterpret_cast<const uint8_t*>(pe_addr);
    if (pe[0] != 'P' || pe[1] != 'E' || pe[2] != 0 || pe[3] != 0) {
        reason = "missing PE signature";
        return false;
    }
    uint16_t machine = 0;
    std::memcpy(&machine, pe + 4, sizeof(machine));
    if (machine != 0x8664u) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "unexpected PE machine=0x%04X", machine);
        reason = buf;
        return false;
    }
    uint16_t opt_size = 0;
    std::memcpy(&opt_size, pe + 20, sizeof(opt_size));
    if (opt_size < 60) {
        reason = "truncated PE optional header";
        return false;
    }
    const uintptr_t opt_addr = pe_addr + 24;
    uint16_t opt_magic = 0;
    std::memcpy(&opt_magic, reinterpret_cast<const uint8_t*>(opt_addr), sizeof(opt_magic));
    if (opt_magic != 0x20Bu) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "unexpected PE optional magic=0x%04X", opt_magic);
        reason = buf;
        return false;
    }
    uint32_t timestamp = 0;
    std::memcpy(&timestamp, pe + 8, sizeof(timestamp));
    if (timestamp != ue::PE_EXPECTED_TIMESTAMP) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "PE timestamp mismatch: got 0x%08X expected 0x%08X",
                      timestamp, ue::PE_EXPECTED_TIMESTAMP);
        reason = buf;
        return false;
    }
    uint32_t image_size = 0;
    std::memcpy(&image_size, reinterpret_cast<const uint8_t*>(opt_addr) + 56,
                sizeof(image_size));
    if (image_size != ue::PE_EXPECTED_IMAGE_SIZE) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "PE image size mismatch: got 0x%08X expected 0x%08X",
                      image_size, ue::PE_EXPECTED_IMAGE_SIZE);
        reason = buf;
        return false;
    }

#ifndef _WIN32
    for (const auto& spec : kPrologueManifest) {
        if (!readable_range(base + spec.rva, spec.patch_len)) {
            char buf[192];
            std::snprintf(buf, sizeof(buf), "prologue mismatch: %s (rva=0x%08llX unreadable)",
                          spec.name, static_cast<unsigned long long>(spec.rva));
            reason = buf;
            return false;
        }
    }
#endif
    if (!preflight_all_prologues(base, &reason)) {
        if (reason.empty()) reason = "prologue preflight failed";
        return false;
    }
    return true;
}

bool MultiplayerEngine::register_all_hooks() {
    registry_ = std::make_unique<HookRegistry>(module_base_);
    bool ok = true;
    auto add = [&](HookId id, void* detour) {
        if (!registry_->add(id, detour)) ok = false;
    };

    add(HookId::UObject_ProcessEvent, reinterpret_cast<void*>(&detour_process_event));
    add(HookId::MainGame_execStart, reinterpret_cast<void*>(&detour_exec_start));
    add(HookId::MainGameState_Transition, reinterpret_cast<void*>(&detour_state_transition));

    if (!SyncCards::instance().register_hooks(*registry_, module_base_)) ok = false;

    add(HookId::Soul_AcquireSoul, reinterpret_cast<void*>(&detour_acquire_soul));
    add(HookId::Soul_ResetRunState, reinterpret_cast<void*>(&detour_reset_run_state));

    add(HookId::MainGame_SelectFamSkill, reinterpret_cast<void*>(&detour_select_fam_skill));
    add(HookId::MainGame_execAddRuleGauge, reinterpret_cast<void*>(&detour_add_rule_gauge));
    add(HookId::MainGame_ResetRuleGauge, reinterpret_cast<void*>(&detour_reset_rule_gauge));
    add(HookId::MainGame_ApplyFamSkillCombo,
        reinterpret_cast<void*>(&detour_apply_fam_skill_combo));

    add(HookId::Progress_SetCoinInternal, reinterpret_cast<void*>(&detour_set_coin_internal));
    add(HookId::MainGame_execPayRuleCost, reinterpret_cast<void*>(&detour_pay_rule_cost));

    add(HookId::DrinkerStatus_Drink, reinterpret_cast<void*>(&detour_drink));
    add(HookId::DrinkerStatus_AddAlcohol, reinterpret_cast<void*>(&detour_add_alcohol));
    add(HookId::DrinkerStatus_SetAlcohol, reinterpret_cast<void*>(&detour_set_alcohol));
    add(HookId::DrinkerStatus_SetAlcMax, reinterpret_cast<void*>(&detour_set_alc_max));
    add(HookId::DrinkerStatus_SetTotalTP, reinterpret_cast<void*>(&detour_set_total_tp));
    add(HookId::DrinkerStatus_Bust, reinterpret_cast<void*>(&detour_bust));
    add(HookId::Progress_AddAlcoholMax, reinterpret_cast<void*>(&detour_add_alcohol_max));

    if (!ok) return false;
    return registry_->install_all();
}

void MultiplayerEngine::configure_modules(const ModConfig& cfg) {
    SyncCards& cards = SyncCards::instance();
    cards.set_transport(&net_);
    cards.set_wait_timeout_ms(cfg.net.wait_timeout_ms);
    cards.set_pump_fn([this]() { return pump_wait_step(); });

    economy_.set_transport(&net_);
    rules_.set_transport(&net_);
    rules_.set_timeout_ms(static_cast<uint32_t>(cfg.net.wait_timeout_ms));
    SyncSouls::instance().set_transport(&net_);

    status_.set_bust_handler([this](void*) { push_log("[SYNC] Peer busted"); });
}

bool MultiplayerEngine::initialize(uintptr_t module_base, const std::string& mod_dir) {
    std::unique_lock<std::mutex> life(lifecycle_mtx_);
    module_base_ = module_base;
    mod_dir_ = mod_dir;
    ini_path_ = join_mod_path(mod_dir_, "pukey_mp.ini");
    log_path_ = join_mod_path(mod_dir_, "pukey_mp.log");

    {
        std::lock_guard<std::mutex> file_lock(log_file_mtx_);
        std::ofstream trunc(log_path_, std::ios::trunc);
        if (trunc.is_open()) {
            trunc << "=== PUKEY GODDESS SHOT TRICK - PGMP v2 Multiplayer Mod ===\n";
        }
    }

    const ModConfig loaded = load_config_ini(ini_path_);
    {
        std::lock_guard<std::mutex> lock(cfg_mtx_);
        cfg_ = loaded;
    }

    net_.set_log_callback([this](const std::string& line) { push_log(line); });
    net_.set_packet_callback([this](const DecodedPacket& pkt) { on_network_packet(pkt); });
    net_.set_on_connected_callback([this]() { on_connected_callback(); });
    configure_modules(loaded);

    GameContext& ctx = GameContext::instance();
    ctx.set_net_status("offline");
    ctx.set_save_guard_active(false);
    ctx.set_fair_pvp(false);
    ctx.set_hooks_ok(false);
    save_guard_active_.store(false);
    fair_pvp_active_.store(false);
    hooks_ok_.store(false);
    mp_session_active_.store(false);

    if (registry_) {
        registry_->remove_all();
        registry_.reset();
    }

    std::string reason;
    if (!verify_pe_and_prologues(reason)) {
        push_log("[MOD] PE/prologue verification failed (fail-closed): " + reason);
        return false;
    }

    ctx.set_module_base(module_base_);
    ctx.clear_asset_caches();

    if (!register_all_hooks()) {
        const std::string err = registry_ ? registry_->last_error() : std::string("unknown");
        if (registry_) {
            registry_->remove_all();
            registry_.reset();
        }
        push_log("[MOD] Hook installation failed (fail-closed): " + err);
        return false;
    }

    PrologueSpec end_spec{};
    end_spec.id = HookId::Count;
    end_spec.name = "MainGame_End";
    end_spec.rva = ue::rva::MainGame_End;
    end_spec.patch_len = 15;
    const uint8_t end_expected[15] = {
        0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x80, 0x79,
        0x58, 0x00, 0x48, 0x8B, 0xD9, 0x74, 0x46
    };
    std::memcpy(end_spec.expected, end_expected, sizeof(end_expected));
    if (!hk_main_game_end_.install_verified(
            reinterpret_cast<void*>(module_base_ + ue::rva::MainGame_End),
            reinterpret_cast<void*>(&detour_main_game_end), end_spec)) {
        push_log("[MOD] Warning: MainGame_End hook not installed");
    }

    PrologueSpec interact_spec{};
    interact_spec.id = HookId::Count;
    interact_spec.name = "ABCS_InteractObject_Interacted";
    interact_spec.rva = kRvaInteractObjectInteractedImpl;
    interact_spec.patch_len = 16;
    const uint8_t interact_expected[16] = {
        0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B,
        0xD9, 0xC6, 0x81, 0xEA, 0x02, 0x00, 0x00, 0x01
    };
    std::memcpy(interact_spec.expected, interact_expected, sizeof(interact_expected));
    if (!hk_interact_object_.install_verified(
            reinterpret_cast<void*>(module_base_ + kRvaInteractObjectInteractedImpl),
            reinterpret_cast<void*>(&detour_interact_object), interact_spec)) {
        push_log("[MOD] Warning: ABCS_InteractObject::Interacted hook not installed");
    }

    pvp::PvpRuntime::instance().set_role(loaded.net.role != Role::Client);
    pvp::PvpRuntime::instance().configure_defaults(
        loaded.net.player_name, loaded.net.host, loaded.net.port);
    pvp::PvpRuntime::instance().set_preset_file_path(
        join_mod_path(mod_dir_, "pukey_pvp_presets.ini"));
    pvp::PvpRuntime::instance().initialize(module_base_);
    pvp::PvpRuntime::instance().set_log_callback(
        [this](const std::string& line) { push_log(line); });

    if (loaded.save_guard) {
        SaveIsolation::instance().set_mode(loaded.save_mode);
        SaveIsolation::instance().set_mp_save_folder(ascii_to_wide(loaded.mp_save_folder));
        if (SaveIsolation::instance().enable_protection(module_base_)) {
            save_guard_active_.store(true);
            ctx.set_save_guard_active(true);
            push_log("[SAVE] Always-on isolated MP save active: " + loaded.mp_save_folder);
        } else {
            push_log("[SAVE] Warning: failed to enable startup save isolation");
        }
    }

    hooks_ok_.store(true);
    ctx.set_hooks_ok(true);
    initialized_.store(true);
    push_log("[MOD] PGMP v2 engine initialized (PE verified, hooks installed)");

    life.unlock();
    update_meta_in_context(false);
    if (loaded.net.role != Role::Offline) {
        push_log("[MOD] Loaded MP config; enter the game then press F8 -> Start/Connect");
    }
    return true;
}

void MultiplayerEngine::shutdown() {
    disconnect_network();
    std::lock_guard<std::mutex> life(lifecycle_mtx_);
    hk_main_game_end_.remove();
    hk_interact_object_.remove();
    if (registry_) {
        registry_->remove_all();
        registry_.reset();
    }
    SyncCards::instance().set_transport(nullptr);
    SyncCards::instance().reset();
    SyncSouls::instance().set_transport(nullptr);
    SyncSouls::instance().reset();
    economy_.set_transport(nullptr);
    rules_.set_transport(nullptr);
    status_.clear_pending();
    pvp::PvpRuntime::instance().set_log_callback(nullptr);
    pvp::PvpRuntime::instance().shutdown();
    SaveIsolation::instance().disable_protection(module_base_);
    save_guard_active_.store(false);

    hooks_ok_.store(false);
    initialized_.store(false);
    GameContext& ctx = GameContext::instance();
    ctx.set_hooks_ok(false);
    ctx.set_net_status("offline");
    ctx.set_save_guard_active(false);
    ctx.set_fair_pvp(false);
    ctx.set_waiting_peer(false, "");
    ctx.clear_asset_caches();
    publish_meta_snapshot();
    push_log("[MOD] Engine shutdown");
}

bool MultiplayerEngine::enter_mp_session(const ModConfig& cfg) {
    GameContext& ctx = GameContext::instance();
    if (!cfg.save_guard) {
        save_guard_active_.store(false);
        ctx.set_save_guard_active(false);
        return true;
    }

    SaveIsolation::instance().set_mode(cfg.save_mode);
    SaveIsolation::instance().set_mp_save_folder(ascii_to_wide(cfg.mp_save_folder));
    if (!SaveIsolation::instance().enable_protection(module_base_)) {
        push_log("[SAVE] Save isolation enable failed");
        return false;
    }

    save_guard_active_.store(true);
    ctx.set_save_guard_active(true);
    update_meta_in_context(false);

    const uint64_t gen = session_generation_.load();
    ctx.enqueue_game_thread([this, gen]() {
        if (gen != session_generation_.load()) return;
        GameContext& live = GameContext::instance();
        SaveIsolation::instance().sandbox().capture_once(live.progress_sub(), live.soul_sub());
        update_meta_in_context(true);
        push_log("[SAVE] Pre-MP sandbox snapshot captured");
    });
    return true;
}

bool MultiplayerEngine::apply_and_start_network(const ModConfig& new_cfg) {
    std::unique_lock<std::mutex> life(lifecycle_mtx_);
    {
        std::lock_guard<std::mutex> lock(cfg_mtx_);
        cfg_ = new_cfg;
    }
    pvp::PvpRuntime::instance().set_role(new_cfg.net.role != Role::Client);
    pvp::PvpRuntime::instance().configure_defaults(
        new_cfg.net.player_name, new_cfg.net.host, new_cfg.net.port);
    save_config_ini(ini_path_, new_cfg);

    if (new_cfg.save_guard) {
        SaveIsolation::instance().set_mode(new_cfg.save_mode);
        SaveIsolation::instance().set_mp_save_folder(ascii_to_wide(new_cfg.mp_save_folder));
        if (SaveIsolation::instance().enable_protection(module_base_)) {
            save_guard_active_.store(true);
            GameContext::instance().set_save_guard_active(true);
        }
    } else if (save_guard_active_.load()) {
        SaveIsolation::instance().disable_protection(module_base_);
        save_guard_active_.store(false);
        GameContext::instance().set_save_guard_active(false);
    }

    if (new_cfg.net.role == Role::Offline) {
        life.unlock();
        disconnect_network();
        return true;
    }
    if (!is_in_game()) {
        push_log("[MOD] Enter the game (3D scene) before starting multiplayer");
        update_meta_in_context(true);
        return false;
    }

    configure_modules(new_cfg);
    const bool was_mp = mp_session_active_.load();

    session_generation_.fetch_add(1);
    SyncCards::instance().reset();
    status_.clear_pending();
    {
        std::lock_guard<std::mutex> lock(dedup_mtx_);
        dedup_.reset();
    }
    {
        std::lock_guard<std::mutex> lock(state_mtx_);
        const uint32_t rev = canonical_.revision;
        canonical_ = CanonicalMatchState{};
        canonical_.revision = rev;
    }
    match_id_.store(0);

    if (!was_mp) {
        if (!enter_mp_session(new_cfg)) {
            return false;
        }
    } else if (new_cfg.save_guard && !save_guard_active_.load()) {
        if (!enter_mp_session(new_cfg)) return false;
    } else if (!new_cfg.save_guard && save_guard_active_.load()) {
        enqueue_restore_and_clear();
        SaveIsolation::instance().disable_protection(module_base_);
        save_guard_active_.store(false);
        GameContext::instance().set_save_guard_active(false);
    }

    const bool started = net_.start(new_cfg.net);
    if (!started) {
        push_log("[NET] Failed to start network (role requested)");
        session_generation_.fetch_add(1);
        mp_session_active_.store(was_mp);
        update_meta_in_context(false);
        return false;
    }

    mp_session_active_.store(true);
    update_meta_in_context(false);
    push_log(std::string("[NET] Start requested as ") +
             (new_cfg.net.role == Role::Host ? "Host" : "Client"));
    return true;
}

bool MultiplayerEngine::apply_and_start_pvp_v3(ModConfig new_cfg) {
    if (new_cfg.net.role == Role::Client) {
        new_cfg.net.host = trim_str(new_cfg.net.host);
        (void)parse_host_port(new_cfg.net.host, new_cfg.net.port);
    }
    std::unique_lock<std::mutex> life(lifecycle_mtx_);
    {
        std::lock_guard<std::mutex> lock(cfg_mtx_);
        cfg_ = new_cfg;
    }
    pvp::PvpRuntime::instance().set_role(new_cfg.net.role != Role::Client);
    pvp::PvpRuntime::instance().configure_defaults(
        new_cfg.net.player_name, new_cfg.net.host, new_cfg.net.port);
    save_config_ini(ini_path_, new_cfg);

    if (new_cfg.save_guard) {
        SaveIsolation::instance().set_mode(new_cfg.save_mode);
        SaveIsolation::instance().set_mp_save_folder(ascii_to_wide(new_cfg.mp_save_folder));
        if (SaveIsolation::instance().enable_protection(module_base_)) {
            save_guard_active_.store(true);
            GameContext::instance().set_save_guard_active(true);
        }
    } else if (save_guard_active_.load()) {
        SaveIsolation::instance().disable_protection(module_base_);
        save_guard_active_.store(false);
        GameContext::instance().set_save_guard_active(false);
    }

    if (new_cfg.net.role == Role::Offline) {
        life.unlock();
        disconnect_network();
        update_meta_in_context(false);
        return true;
    }

    const uint16_t port = new_cfg.net.port;
    if (new_cfg.net.role == Role::Host) {
        pvp::PvpRuntime::instance().request_start_host(port, new_cfg.net.player_name);
        push_log("[PVP] Requested v3 host listen on 0.0.0.0:" + std::to_string(port));
    } else {
        pvp::PvpRuntime::instance().request_start_client(
            new_cfg.net.host, port, new_cfg.net.player_name);
        push_log("[PVP] Requested v3 client connect to " + new_cfg.net.host + ":" +
                 std::to_string(port));
    }
    life.unlock();
    update_meta_in_context(false);
    return true;
}

void MultiplayerEngine::enqueue_restore_and_clear() {
    GameContext::instance().enqueue_game_thread([this]() {
        GameContext& ctx = GameContext::instance();
        void* progress = ctx.progress_sub();
        void* soul = ctx.soul_sub();
        SaveIsolation::instance().sandbox().restore_and_clear(progress, soul);
        SyncSouls::instance().restore_local_originals(soul);
        SyncCards::instance().reset();
        SyncSouls::instance().reset();
        SyncSouls::instance().set_transport(&net_);
        status_.clear_pending();
        ctx.set_net_status("offline");
        const bool keep_guard =
            SaveIsolation::instance().is_protection_active() || save_guard_active_.load();
        ctx.set_save_guard_active(keep_guard);
        ctx.set_fair_pvp(false);
        ctx.set_waiting_peer(false, "");
        update_meta_in_context(true);
        push_log("[SAVE] Restored pre-MP sandbox and local soul originals");
    });
}

void MultiplayerEngine::disconnect_network() {
    std::unique_lock<std::mutex> life(lifecycle_mtx_);
    const bool was_mp = mp_session_active_.exchange(false);
    bool keep_save_guard = true;
    {
        std::lock_guard<std::mutex> lock(cfg_mtx_);
        keep_save_guard = cfg_.save_guard;
    }
    const bool guard_active =
        SaveIsolation::instance().is_protection_active() || save_guard_active_.load();

    net_.stop();
    pvp::PvpRuntime::instance().request_stop();
    SyncCards::instance().reset();
    status_.clear_pending();
    {
        std::lock_guard<std::mutex> lock(dedup_mtx_);
        dedup_.reset();
    }
    {
        std::lock_guard<std::mutex> lock(state_mtx_);
        const uint32_t rev = canonical_.revision;
        canonical_ = CanonicalMatchState{};
        canonical_.revision = rev;
    }
    match_id_.store(0);
    session_generation_.fetch_add(1);

    fair_pvp_active_.store(false);
    GameContext& ctx = GameContext::instance();
    ctx.set_net_status("offline");
    ctx.set_fair_pvp(false);
    ctx.set_waiting_peer(false, "");

    if (was_mp) {
        enqueue_restore_and_clear();
    }
    if (!keep_save_guard && guard_active) {
        SaveIsolation::instance().disable_protection(module_base_);
        save_guard_active_.store(false);
        ctx.set_save_guard_active(false);
    } else if (keep_save_guard && guard_active) {
        save_guard_active_.store(true);
        ctx.set_save_guard_active(true);
    }
    update_meta_in_context(false);
    push_log("[MOD] Disconnected (Offline mode; isolated save kept active)");
}

void MultiplayerEngine::force_resync() {
    if (pvp::PvpRuntime::instance().is_v3_connected()) {
        GameContext::instance().enqueue_game_thread([this]() {
            if (pvp::PvpRuntime::instance().request_resync()) {
                push_log("[PVP] PvP v3 full state resync requested");
            } else {
                push_log("[PVP] PvP v3 resync is unavailable in current phase");
            }
        });
        return;
    }
    if (!net_.is_connected()) {
        push_log("[SYNC] Not connected to a peer");
        return;
    }
    const uint64_t gen = session_generation_.load();
    GameContext::instance().enqueue_game_thread([this, gen]() {
        if (gen != session_generation_.load()) return;
        if (!net_.is_connected()) return;
        if (net_.role() == Role::Host) {
            send_full_snapshot_on_game_thread();
        } else {
            MsgResyncRequest req{};
            req.match_id = match_id_.load();
            req.reason = 2;
            {
                std::lock_guard<std::mutex> lock(state_mtx_);
                req.current_revision = canonical_.revision;
            }
            net_.send_message(MsgType::ResyncRequest, req);
            push_log("[SYNC] ResyncRequest sent to Host");
        }
    });
}

void MultiplayerEngine::send_chat(const std::string& text) {
    if (!net_.is_connected() || text.empty()) return;
    MsgChat msg{};
    copy_fixed_str(msg.text, sizeof(msg.text), text);
    net_.send_struct(MsgType::Chat, msg);
    push_log("[CHAT][You] " + text);
}

PlayerSlot MultiplayerEngine::local_slot() const {
    return net_.role() == Role::Client ? PlayerSlot::Client : PlayerSlot::Host;
}

PlayerSlot MultiplayerEngine::peer_slot() const {
    return local_slot() == PlayerSlot::Host ? PlayerSlot::Client : PlayerSlot::Host;
}

bool MultiplayerEngine::packet_enabled(const DecodedPacket& pkt) const {
    ModConfig cfg;
    {
        std::lock_guard<std::mutex> lock(cfg_mtx_);
        cfg = cfg_;
    }
    switch (pkt.type) {
        case MsgType::BoardSync:
            return cfg.sync_board;
        case MsgType::CoinFlip:
            return cfg.sync_coin_flip;
        case MsgType::DeckSync:
        case MsgType::GlassSelect:
        case MsgType::DrinkPlayed:
        case MsgType::TrickUsed:
        case MsgType::DeckMutation:
        case MsgType::CardInventorySync:
        case MsgType::TrickCanceled:
        case MsgType::CardStateSync:
            return cfg.sync_cards;
        case MsgType::FamSkillSync:
        case MsgType::RuleStateSync:
            return cfg.sync_fam_rules;
        case MsgType::CoinSync:
            return cfg.sync_coins;
        case MsgType::StatusSync:
        case MsgType::AlcoholFullSync:
            return cfg.sync_alcohol;
        case MsgType::SoulSync:
            return cfg.sync_souls;
        default:
            return true;
    }
}

bool MultiplayerEngine::accept_event_packet(const DecodedPacket& pkt, uint32_t match_id) {
    std::lock_guard<std::mutex> lock(dedup_mtx_);
    return dedup_.accept(match_id, peer_slot(), pkt.seq);
}

void MultiplayerEngine::on_connected_callback() {
    update_meta_in_context(false);
    const Role role = net_.role();
    if (role == Role::Host) {
        const uint64_t gen = session_generation_.load();
        push_log("[SYNC] Peer connected; queueing authoritative FullStateSnapshot");
        GameContext::instance().enqueue_game_thread([this, gen]() {
            if (gen != session_generation_.load()) return;
            if (!net_.is_connected() || net_.role() != Role::Host) return;
            send_full_snapshot_on_game_thread();
        });
    } else if (role == Role::Client) {
        push_log("[SYNC] Connected to Host; awaiting FullStateSnapshot");
    }
}

void MultiplayerEngine::on_network_packet(const DecodedPacket& pkt) {
    switch (pkt.type) {
        case MsgType::Chat: {
            MsgChat msg{};
            if (decode_payload(pkt.payload.data(), pkt.payload.size(), msg)) {
                size_t len = 0;
                while (len < sizeof(msg.text) && msg.text[len] != '\0') ++len;
                const std::string text(msg.text, len);
                push_log("[CHAT][" + net_.peer_name() + "] " + text);
            }
            return;
        }
        case MsgType::FullStateSnapshot: {
            CanonicalMatchState snap{};
            if (!decode_full_snapshot(pkt, snap)) {
                push_log("[SYNC] Rejected malformed FullStateSnapshot");
                return;
            }
            bool fresh = false;
            {
                std::lock_guard<std::mutex> lock(dedup_mtx_);
                fresh = dedup_.accept_revision(snap.match_id, snap.revision);
            }
            if (!fresh) {
                push_log("[SYNC] Dropped stale FullStateSnapshot rev=" +
                         std::to_string(snap.revision));
                return;
            }
            if (snap.match_id != 0) match_id_.store(snap.match_id);
            const uint64_t gen = session_generation_.load();
            GameContext::instance().enqueue_game_thread([this, pkt, gen]() {
                if (gen != session_generation_.load()) return;
                handle_full_snapshot_on_game_thread(pkt);
            });
            return;
        }
        case MsgType::ResyncRequest: {
            MsgResyncRequest req{};
            if (!decode_message(pkt, MsgType::ResyncRequest, req)) return;
            const uint32_t mid = req.match_id != 0 ? req.match_id : match_id_.load();
            if (!accept_event_packet(pkt, mid)) {
                push_log("[SYNC] Dropped duplicate ResyncRequest");
                return;
            }
            const uint64_t gen = session_generation_.load();
            GameContext::instance().enqueue_game_thread([this, pkt, gen]() {
                if (gen != session_generation_.load()) return;
                handle_resync_request_on_game_thread(pkt);
            });
            return;
        }
        case MsgType::MatchStart: {
            MsgMatchStart msg{};
            if (!decode_message(pkt, MsgType::MatchStart, msg)) return;
            if (msg.match_id != 0) match_id_.store(msg.match_id);
            if (!accept_event_packet(pkt, msg.match_id)) {
                push_log("[SYNC] Dropped duplicate MatchStart");
                return;
            }
            const uint64_t gen = session_generation_.load();
            GameContext::instance().enqueue_game_thread([this, msg, gen]() {
                if (gen != session_generation_.load()) return;
                handle_match_start_on_game_thread(msg);
            });
            return;
        }
        case MsgType::FamSkillSync: {
            if (!packet_enabled(pkt)) return;
            if (!accept_event_packet(pkt, match_id_.load())) {
                push_log("[SYNC] Dropped stale FamSkillSync");
                return;
            }
            {
                std::lock_guard<std::mutex> lock(state_mtx_);
                rules_.handle_packet(pkt, canonical_);
            }
            push_log("[SYNC] FamSkillSync RX");
            return;
        }
        default:
            break;
    }

    if (!packet_enabled(pkt)) {
        push_log("[SYNC] Ignored disabled packet type=" +
                 std::to_string(static_cast<uint16_t>(pkt.type)));
        return;
    }
    if (!accept_event_packet(pkt, match_id_.load())) {
        push_log("[SYNC] Dropped stale event seq=" + std::to_string(pkt.seq));
        return;
    }
    const uint64_t gen = session_generation_.load();
    GameContext::instance().enqueue_game_thread([this, pkt, gen]() {
        if (gen != session_generation_.load()) return;
        handle_domain_packet_on_game_thread(pkt);
    });
}

void MultiplayerEngine::handle_domain_packet_on_game_thread(const DecodedPacket& pkt) {
    bool handled = false;
    bool status_changed = false;

    if (is_card_packet(pkt.type)) {
        std::lock_guard<std::mutex> lock(state_mtx_);
        handled = SyncCards::instance().handle_packet(pkt, canonical_);
    } else if (pkt.type == MsgType::CoinSync) {
        std::lock_guard<std::mutex> lock(state_mtx_);
        handled = economy_.handle_packet(pkt, canonical_);
    } else if (pkt.type == MsgType::RuleStateSync) {
        std::lock_guard<std::mutex> lock(state_mtx_);
        handled = rules_.handle_packet(pkt, canonical_);
    } else if (pkt.type == MsgType::AlcoholFullSync) {
        MsgAlcoholFullSync msg{};
        if (decode_message(pkt, MsgType::AlcoholFullSync, msg)) {
            status_.on_alcohol_full_sync(msg);
            const DrinkerFullState full = to_drinker_full(msg.drinker);
            std::lock_guard<std::mutex> lock(state_mtx_);
            if (msg.slot == static_cast<uint8_t>(PlayerSlot::Host)) {
                canonical_.host_drinker = full;
            } else if (msg.slot == static_cast<uint8_t>(PlayerSlot::Client)) {
                canonical_.client_drinker = full;
            }
            canonical_.cool_off_override = msg.cool_off_override;
            canonical_.is_recover_coin_flip = msg.is_recover_coin_flip;
            canonical_.is_reverse_glass_select = msg.is_reverse_glass_select;
            canonical_.is_finished_1st_cheer = msg.is_finished_1st_cheer;
            handled = true;
            status_changed = true;
        }
    } else if (pkt.type == MsgType::StatusSync) {
        MsgStatusSync msg{};
        if (decode_message(pkt, MsgType::StatusSync, msg)) {
            status_.on_status_sync(msg);
            std::lock_guard<std::mutex> lock(state_mtx_);
            DrinkerFullState& peer = peer_slot() == PlayerSlot::Host
                                         ? canonical_.host_drinker
                                         : canonical_.client_drinker;
            peer.busted = msg.sender_busted != 0;
            peer.alcohol_current = msg.sender_alcohol;
            peer.alcohol_max = msg.sender_alcohol_max;
            peer.total_tp = msg.sender_tp;
            handled = true;
            status_changed = true;
        }
    } else if (pkt.type == MsgType::SoulSync) {
        std::lock_guard<std::mutex> lock(state_mtx_);
        handled = SyncSouls::instance().handle_packet(pkt, canonical_);
    }

    if (status_changed) {
        GameContext& ctx = GameContext::instance();
        status_.apply_pending_reconciliation(ctx.main_game_sub(), ctx.progress_sub());
    }
    if (!handled) {
        push_log("[SYNC] Unhandled packet type=" +
                 std::to_string(static_cast<uint16_t>(pkt.type)));
    }
}

void MultiplayerEngine::handle_full_snapshot_on_game_thread(const DecodedPacket& pkt) {
    CanonicalMatchState snap{};
    if (!decode_full_snapshot(pkt, snap)) return;
    apply_canonical_on_game_thread(snap);
}

void MultiplayerEngine::handle_resync_request_on_game_thread(const DecodedPacket& /*pkt*/) {
    if (!net_.is_connected() || net_.role() != Role::Host) {
        push_log("[SYNC] ResyncRequest ignored (not Host)");
        return;
    }
    push_log("[SYNC] ResyncRequest RX from peer");
    send_full_snapshot_on_game_thread();
}

void MultiplayerEngine::handle_match_start_on_game_thread(const MsgMatchStart& msg) {
    if (net_.role() == Role::Host) return;
    if (msg.match_id != 0) match_id_.store(msg.match_id);
    activate_new_match_on_game_thread(msg.match_id);
    {
        std::lock_guard<std::mutex> lock(state_mtx_);
        canonical_.match_id = msg.match_id;
        canonical_.session_seed = msg.session_seed;
        canonical_.round_num = msg.round_num;
        canonical_.host_alc_max = msg.host_alc_max;
        canonical_.client_alc_max = msg.client_alc_max;
        canonical_.host_goes_first = msg.host_goes_first;
        canonical_.coin_flip_host_won = msg.host_goes_first;
    }
    push_log("[SYNC] MatchStart RX match=" + std::to_string(msg.match_id) +
             " seed=" + std::to_string(msg.session_seed));
}

void MultiplayerEngine::activate_new_match_on_game_thread(uint32_t match_id) {
    if (match_id == 0) return;
    const bool genuine = SyncSouls::instance().begin_new_match(match_id);
    economy_.begin_new_match(match_id);

    bool match_changed = false;
    {
        std::lock_guard<std::mutex> lock(state_mtx_);
        match_changed = canonical_.match_id != match_id;
        const uint32_t rev = canonical_.revision;
        canonical_ = CanonicalMatchState{};
        canonical_.revision = rev;
        canonical_.match_id = match_id;
        canonical_.session_seed = net_.session_seed();
    }
    if (match_changed) {
        std::lock_guard<std::mutex> lock(dedup_mtx_);
        dedup_.reset();
    }

    ModConfig cfg = config();
    GameContext& ctx = GameContext::instance();
    const bool apply_fair = cfg.fair_pvp && mp_session_active_.load() && genuine;
    if (apply_fair) {
        economy_.apply_fair_pvp_baseline(ctx.progress_sub(), ctx.main_game_sub(),
                                         0, 1.0f, 1.0f, 1.0f);
        SyncSouls::instance().apply_fair_pvp_baseline(ctx.soul_sub(), match_id);
        fair_pvp_active_.store(true);
        ctx.set_fair_pvp(true);
    } else if (!cfg.fair_pvp) {
        fair_pvp_active_.store(false);
        ctx.set_fair_pvp(false);
    }
    publish_meta_snapshot();
    push_log("[MOD] New match activated id=" + std::to_string(match_id) +
             (apply_fair ? " (FairPvP baseline applied)" : ""));
}

void MultiplayerEngine::handle_exec_start(void* subsystem) {
    GameContext& ctx = GameContext::instance();
    if (subsystem) ctx.set_main_game_sub(subsystem);
    update_meta_in_context(true);
    if (!mp_session_active_.load()) {
        push_log("[MOD] MainGame execStart (offline)");
        return;
    }

    const Role role = net_.role();
    if (role == Role::Host) {
        const uint32_t id = match_seq_.fetch_add(1) + 1;
        if (id == 0) return;
        match_id_.store(id);

        if (net_.is_connected()) {
            MsgMatchStart msg{};
            msg.match_id = id;
            msg.session_seed = net_.session_seed();
            void* progress = ctx.progress_sub();
            if (valid_object(progress)) {
                msg.round_num = ue::read_mem<int32_t>(progress, ue::off::Progress_CurrentRound);
            }
            const DrinkerFullState local_d =
                capture_drinker_full(subsystem, ue::off::MGS_Player, progress);
            const DrinkerFullState peer_d =
                capture_drinker_full(subsystem, ue::off::MGS_Bartender, nullptr);
            msg.host_alc_max = local_d.alcohol_max;
            msg.client_alc_max = peer_d.alcohol_max;
            msg.host_goes_first = (net_.session_seed() & 1u) ? 1u : 0u;
            net_.send_struct(MsgType::MatchStart, msg);
            push_log("[MOD] MatchStart TX match=" + std::to_string(id) +
                     " host_first=" + std::to_string(msg.host_goes_first));
        }
        activate_new_match_on_game_thread(id);
    } else if (role == Role::Client) {
        const uint32_t id = match_id_.load();
        if (id != 0) {
            activate_new_match_on_game_thread(id);
        } else {
            push_log("[MOD] Client execStart awaiting MatchStart from Host");
        }
    }
}

void MultiplayerEngine::before_state_transition(void* state_ability) {
    pump_game_thread();
    GameContext& ctx = GameContext::instance();
    void* main_game = ctx.main_game_sub();
    if (valid_object(main_game)) {
        status_.apply_pending_reconciliation(main_game, ctx.progress_sub());
    }
    if (valid_object(state_ability)) {
        const auto fs = ue::read_mem<ue::FString>(state_ability, ue::off::StateAbility_StateName);
        const std::string name = fstring_to_ascii(fs);
        if (!name.empty()) {
            ctx.set_state_name(name);
            push_log("[STATE] " + name);
            update_meta_in_context(true);
        }
    }
}

void MultiplayerEngine::build_canonical_on_game_thread() {
    GameContext& ctx = GameContext::instance();
    void* main_game = ctx.main_game_sub();
    void* progress = ctx.progress_sub();
    void* soul = ctx.soul_sub();
    void* glass = ctx.glass_handler();
    if (!valid_object(glass) && valid_object(main_game)) {
        void* pg = ue::read_mem<void*>(main_game, ue::off::MGS_GlassHandler);
        if (valid_object(pg)) {
            glass = pg;
            ctx.set_glass_handler(pg);
        }
    }

    CanonicalMatchState next;
    {
        std::lock_guard<std::mutex> lock(state_mtx_);
        next = canonical_;
    }
    next.match_id = match_id_.load();
    next.session_seed = net_.session_seed();
    if (valid_object(main_game)) {
        const uint8_t host_won = ue::read_mem<uint8_t>(main_game, ue::off::MGS_bWonCoinFlip);
        next.coin_flip_host_won = host_won != 0 ? 1u : 0u;
        next.host_goes_first = next.coin_flip_host_won;
        next.cool_off_override =
            clamp_u8(ue::read_mem<int32_t>(main_game, ue::off::MGS_CoolOffAlcoholOverride));
        next.is_recover_coin_flip =
            ue::read_mem<uint8_t>(main_game, ue::off::MGS_bIsRecoverCoinFlip) != 0 ? 1u : 0u;
        next.is_reverse_glass_select =
            ue::read_mem<uint8_t>(main_game, ue::off::MGS_bIsReverseGlassSelect) != 0 ? 1u : 0u;
        next.is_finished_1st_cheer =
            ue::read_mem<uint8_t>(main_game, ue::off::MGS_bIsFinished1stCheer) != 0 ? 1u : 0u;
    }
    if (valid_object(progress)) {
        next.round_num = ue::read_mem<int32_t>(progress, ue::off::Progress_CurrentRound);
    }

    SyncCards& cards = SyncCards::instance();
    const MsgDeckSync deck = cards.capture_deck_state(main_game);
    next.deck.turn = deck.turn;
    next.deck.deck_drink_ids = deck.deck_drink_ids;
    next.deck.discard_drink_ids = deck.discard_drink_ids;

    const MsgBoardSync board = cards.capture_board_state(glass, 2);
    next.board.turn = board.turn;
    next.board.phase = board.phase;
    next.board.glass_count = board.glass_count;
    next.board.reason = board.reason;
    for (size_t i = 0; i < next.board.glasses.size(); ++i) {
        next.board.glasses[i] = board.glasses[i];
    }

    const MsgCardInventorySync inv = cards.capture_inventory_state(main_game, progress);
    next.inventory.turn = inv.turn;
    next.inventory.equipped_skill_ids = inv.equipped_skill_ids;
    next.inventory.equipped_ranks = inv.equipped_ranks;
    next.inventory.drink_hand_ids = inv.drink_hand_ids;

    next.economy = economy_.capture_economy_state(progress, main_game);
    next.rule = rules_.capture_rule_state(main_game);

    const MsgSoulSync soul_msg = SyncSouls::instance().capture_soul_sync(soul);
    const SoulFullState soul_full = to_soul_full(soul_msg.state);
    if (local_slot() == PlayerSlot::Host) {
        next.host_soul = soul_full;
    } else {
        next.client_soul = soul_full;
    }

    const DrinkerFullState local_d =
        capture_drinker_full(main_game, ue::off::MGS_Player, progress);
    DrinkerFullState peer_d =
        capture_drinker_full(main_game, ue::off::MGS_Bartender, nullptr);
    const DrinkerFullState previous_peer =
        local_slot() == PlayerSlot::Host ? next.client_drinker : next.host_drinker;
    peer_d.lp = previous_peer.lp;
    peer_d.max_lp = previous_peer.max_lp;
    if (local_slot() == PlayerSlot::Host) {
        next.host_drinker = local_d;
        next.client_drinker = peer_d;
        next.host_alc_max = local_d.alcohol_max;
        next.client_alc_max = peer_d.alcohol_max;
    } else {
        next.client_drinker = local_d;
        next.host_drinker = peer_d;
        next.host_alc_max = peer_d.alcohol_max;
        next.client_alc_max = local_d.alcohol_max;
    }

    {
        std::lock_guard<std::mutex> lock(state_mtx_);
        next.revision = canonical_.revision + 1;
        canonical_ = next;
    }
}

void MultiplayerEngine::send_full_snapshot_on_game_thread() {
    if (!net_.is_connected() || net_.role() != Role::Host) return;
    build_canonical_on_game_thread();
    std::vector<uint8_t> payload;
    uint32_t rev = 0;
    uint32_t mid = 0;
    {
        std::lock_guard<std::mutex> lock(state_mtx_);
        payload = encode_full_snapshot(canonical_);
        rev = canonical_.revision;
        mid = canonical_.match_id;
    }
    if (payload.empty() || payload.size() > MAX_PAYLOAD_LEN) {
        push_log("[SYNC] FullStateSnapshot encode failed");
        return;
    }
    if (net_.send_raw(MsgType::FullStateSnapshot, payload.data(),
                      static_cast<uint32_t>(payload.size()))) {
        push_log("[SYNC] FullStateSnapshot TX match=" + std::to_string(mid) +
                 " rev=" + std::to_string(rev));
    } else {
        push_log("[SYNC] FullStateSnapshot TX failed");
    }
}

void MultiplayerEngine::apply_canonical_on_game_thread(const CanonicalMatchState& snap) {
    GameContext& ctx = GameContext::instance();
    if (snap.match_id != 0) match_id_.store(snap.match_id);

    SyncSouls::instance().begin_new_match(snap.match_id);
    economy_.begin_new_match(snap.match_id);
    {
        std::lock_guard<std::mutex> lock(state_mtx_);
        const uint32_t rev = std::max(canonical_.revision, snap.revision);
        canonical_ = snap;
        canonical_.revision = rev;
    }

    void* main_game = ctx.main_game_sub();
    void* progress = ctx.progress_sub();
    void* soul = ctx.soul_sub();
    void* glass = ctx.glass_handler();
    if (!valid_object(glass) && valid_object(main_game)) {
        void* pg = ue::read_mem<void*>(main_game, ue::off::MGS_GlassHandler);
        if (valid_object(pg)) {
            glass = pg;
            ctx.set_glass_handler(pg);
        }
    }

    SyncCards& cards = SyncCards::instance();
    MsgDeckSync deck{};
    deck.turn = snap.deck.turn;
    deck.deck_drink_ids = snap.deck.deck_drink_ids;
    deck.discard_drink_ids = snap.deck.discard_drink_ids;
    if (valid_object(main_game)) cards.apply_deck_sync(main_game, deck);

    MsgBoardSync board{};
    board.turn = snap.board.turn;
    board.phase = snap.board.phase;
    board.glass_count = snap.board.glass_count;
    board.reason = snap.board.reason;
    for (size_t i = 0; i < MAX_SYNC_GLASSES; ++i) {
        board.glasses[i] = snap.board.glasses[i];
    }
    if (valid_object(glass)) cards.apply_board_sync(glass, board);

    MsgCardInventorySync inv{};
    inv.turn = snap.inventory.turn;
    inv.equipped_skill_ids = snap.inventory.equipped_skill_ids;
    inv.equipped_ranks = snap.inventory.equipped_ranks;
    inv.drink_hand_ids = snap.inventory.drink_hand_ids;
    if (valid_object(main_game)) {
        cards.apply_card_inventory_sync(main_game, progress, inv);
    }

    MsgCardStateSync card_state{};
    card_state.turn = snap.inventory.turn;
    card_state.sealed_skill_ids = snap.inventory.sealed_skill_ids;
    card_state.face_down_skill_ids = snap.inventory.face_down_skill_ids;
    if (valid_object(main_game)) {
        cards.apply_card_state_sync(main_game, progress, card_state);
    }

    economy_.reconcile_from_snapshot(snap.economy);
    rules_.apply_rule_state(valid_object(main_game) ? main_game : nullptr, snap.rule);

    const bool local_is_host = local_slot() == PlayerSlot::Host;
    const DrinkerFullState& local_d = local_is_host ? snap.host_drinker : snap.client_drinker;
    const DrinkerFullState& peer_d = local_is_host ? snap.client_drinker : snap.host_drinker;
    {
        RemoteApplyGuard guard;
        if (valid_object(main_game)) {
            ue::write_mem<int32_t>(main_game, ue::off::MGS_CoolOffAlcoholOverride,
                                   static_cast<int32_t>(snap.cool_off_override));
            ue::write_mem<uint8_t>(main_game, ue::off::MGS_bIsRecoverCoinFlip,
                                   snap.is_recover_coin_flip != 0 ? 1u : 0u);
            ue::write_mem<uint8_t>(main_game, ue::off::MGS_bIsReverseGlassSelect,
                                   snap.is_reverse_glass_select != 0 ? 1u : 0u);
            ue::write_mem<uint8_t>(main_game, ue::off::MGS_bIsFinished1stCheer,
                                   snap.is_finished_1st_cheer != 0 ? 1u : 0u);
            const uint8_t local_won = local_is_host
                                          ? (snap.host_goes_first != 0 ? 1u : 0u)
                                          : (snap.host_goes_first != 0 ? 0u : 1u);
            ue::write_mem<uint8_t>(main_game, ue::off::MGS_bWonCoinFlip, local_won);
        }
        void* player_status = status_comp_for(main_game, ue::off::MGS_Player);
        void* bart_status = status_comp_for(main_game, ue::off::MGS_Bartender);
        write_drinker_status(player_status, local_d);
        write_drinker_status(bart_status, peer_d);
        if (valid_object(progress)) {
            ue::write_mem<int32_t>(progress, ue::off::Progress_CurrentLP, local_d.lp);
            ue::write_mem<int32_t>(progress, ue::off::Progress_CurrentMaxLP, local_d.max_lp);
        }
    }
    status_.clear_pending();
    ctx.set_peer_lp(peer_d.lp);

    SyncSouls::instance().reconcile_from_snapshot(soul, snap);

    const bool fair = snap.economy.fair_pvp_baseline != 0 ||
                      snap.host_soul.fair_pvp_baseline ||
                      snap.client_soul.fair_pvp_baseline;
    fair_pvp_active_.store(fair);
    ctx.set_fair_pvp(fair);
    update_meta_in_context(true);
    push_log("[SYNC] Applied FullStateSnapshot match=" + std::to_string(snap.match_id) +
             " rev=" + std::to_string(snap.revision));
}

void MultiplayerEngine::pump_game_thread() {
    thread_local bool in_pump = false;
    if (in_pump) return;
    in_pump = true;
    struct PumpGuard {
        bool& flag;
        ~PumpGuard() { flag = false; }
    } guard{in_pump};

    GameContext& ctx = GameContext::instance();
    ctx.drain_game_thread_commands();

    const uint64_t now = TcpPeer::now_ms();
    pvp::PvpRuntime::instance().tick_game_thread(now);
    const uint64_t last = last_refresh_ms_.load(std::memory_order_relaxed);
    if (last == 0 || now - last >= kSnapshotRefreshIntervalMs) {
        last_refresh_ms_.store(now, std::memory_order_relaxed);
        update_meta_in_context(true);
    }
}

bool MultiplayerEngine::pump_wait_step() {
    pump_game_thread();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return net_.is_connected();
}

bool MultiplayerEngine::detour_process_event(void* self, void* function, void* params) {
    MultiplayerEngine& eng = MultiplayerEngine::instance();
    eng.pump_game_thread();
    auto orig = eng.registry_
                    ? eng.registry_->original<FnProcessEvent>(HookId::UObject_ProcessEvent)
                    : nullptr;
    return orig ? orig(self, function, params) : false;
}

void MultiplayerEngine::detour_exec_start(void* subsystem, void* stack, void* result) {
    MultiplayerEngine& eng = MultiplayerEngine::instance();
    auto orig = eng.registry_
                    ? eng.registry_->original<FnExecStart>(HookId::MainGame_execStart)
                    : nullptr;
    if (orig) orig(subsystem, stack, result);
    if (eng.initialized_.load()) eng.handle_exec_start(subsystem);
}

void MultiplayerEngine::handle_main_game_end(void* subsystem) {
    (void)subsystem;
    GameContext::instance().set_main_game_sub(nullptr);
    if (mp_session_active_.load()) {
        push_log("[MOD] MainGame ended; disconnecting MP and disabling save isolation");
        disconnect_network();
    } else {
        update_meta_in_context(true);
    }
}

void MultiplayerEngine::detour_main_game_end(void* subsystem) {
    MultiplayerEngine& eng = MultiplayerEngine::instance();
    auto orig = eng.hk_main_game_end_.original<void (*)(void*)>();
    if (orig) orig(subsystem);
    if (eng.initialized_.load()) eng.handle_main_game_end(subsystem);
}

void MultiplayerEngine::detour_interact_object(void* interact_obj) {
    MultiplayerEngine& eng = MultiplayerEngine::instance();
    if (pvp::PvpRuntime::instance().should_block_native_interact()) {
        return;
    }
    auto orig = eng.hk_interact_object_.original<void (*)(void*)>();
    if (orig) orig(interact_obj);
}

void MultiplayerEngine::detour_state_transition(void* state_ability) {
    MultiplayerEngine& eng = MultiplayerEngine::instance();
    if (eng.initialized_.load()) eng.before_state_transition(state_ability);
    auto orig = eng.registry_
                    ? eng.registry_->original<FnStateTransition>(HookId::MainGameState_Transition)
                    : nullptr;
    if (orig) orig(state_ability);
}

void* MultiplayerEngine::detour_select_fam_skill(void* subsystem) {
    MultiplayerEngine& eng = MultiplayerEngine::instance();
    auto orig = eng.registry_
                    ? eng.registry_->original<FnSelectFamSkill>(HookId::MainGame_SelectFamSkill)
                    : nullptr;
    if (subsystem && valid_object(subsystem)) {
        GameContext::instance().set_main_game_sub(subsystem);
    }
    if (!eng.config().sync_fam_rules) {
        return orig ? orig(subsystem) : nullptr;
    }
    return eng.rules_.on_select_fam_skill(subsystem, orig);
}

void MultiplayerEngine::detour_add_rule_gauge(void* subsystem, void* stack, void* result) {
    MultiplayerEngine& eng = MultiplayerEngine::instance();
    auto orig = eng.registry_
                    ? eng.registry_->original<FnAddRuleGauge>(HookId::MainGame_execAddRuleGauge)
                    : nullptr;
    if (subsystem && valid_object(subsystem)) {
        GameContext::instance().set_main_game_sub(subsystem);
    }
    if (!eng.config().sync_fam_rules) {
        if (orig) orig(subsystem, stack, result);
        return;
    }
    eng.rules_.on_add_rule_gauge(subsystem, stack, result, orig);
}

void MultiplayerEngine::detour_reset_rule_gauge(void* subsystem) {
    MultiplayerEngine& eng = MultiplayerEngine::instance();
    auto orig = eng.registry_
                    ? eng.registry_->original<FnResetRuleGauge>(HookId::MainGame_ResetRuleGauge)
                    : nullptr;
    if (subsystem && valid_object(subsystem)) {
        GameContext::instance().set_main_game_sub(subsystem);
    }
    if (!eng.config().sync_fam_rules) {
        if (orig) orig(subsystem);
        return;
    }
    eng.rules_.on_reset_rule_gauge(subsystem, orig);
}

void MultiplayerEngine::detour_apply_fam_skill_combo(void* subsystem, void* primary,
                                                     void* partner) {
    MultiplayerEngine& eng = MultiplayerEngine::instance();
    auto orig = eng.registry_
                    ? eng.registry_->original<FnApplyFamCombo>(
                          HookId::MainGame_ApplyFamSkillCombo)
                    : nullptr;
    if (subsystem && valid_object(subsystem)) {
        GameContext::instance().set_main_game_sub(subsystem);
    }
    if (!eng.config().sync_fam_rules) {
        if (orig) orig(subsystem, primary, partner);
        return;
    }
    eng.rules_.on_apply_fam_skill_combo(subsystem, primary, partner, orig);
}

void MultiplayerEngine::detour_set_coin_internal(void* self, void* a2, void* a3, void* a4) {
    MultiplayerEngine& eng = MultiplayerEngine::instance();
    auto orig = eng.registry_
                    ? eng.registry_->original<FnSetCoinInternal>(
                          HookId::Progress_SetCoinInternal)
                    : nullptr;
    if (self) GameContext::instance().set_progress_sub(self);
    if (!eng.config().sync_coins) {
        if (orig) orig(self, a2, a3, a4);
        return;
    }
    if (orig) orig(self, a2, a3, a4);
    if (self) {
        eng.economy_.on_local_coin_changed(self, GameContext::instance().main_game_sub(), 0);
    }
}

void MultiplayerEngine::detour_pay_rule_cost(void* self, void* stack, void* result) {
    MultiplayerEngine& eng = MultiplayerEngine::instance();
    auto orig = eng.registry_
                    ? eng.registry_->original<FnPayRuleCost>(HookId::MainGame_execPayRuleCost)
                    : nullptr;
    if (self && valid_object(self)) {
        GameContext::instance().set_main_game_sub(self);
    }
    if (!eng.config().sync_coins) {
        if (orig) orig(self, stack, result);
        return;
    }
    CoinTransactionScope scope(eng.economy_, 0);
    if (orig) orig(self, stack, result);
}

bool MultiplayerEngine::detour_drink(void* status_comp, void* drink_arr, void* effect_arr) {
    MultiplayerEngine& eng = MultiplayerEngine::instance();
    auto orig = eng.registry_
                    ? eng.registry_->original<FnDrink>(HookId::DrinkerStatus_Drink)
                    : nullptr;
    const bool ret = orig ? orig(status_comp, drink_arr, effect_arr) : false;
    if (eng.config().sync_alcohol) {
        eng.status_.on_drink(status_comp, drink_arr, effect_arr);
    }
    return ret;
}

void MultiplayerEngine::detour_add_alcohol(void* status_comp, int32_t amount) {
    MultiplayerEngine& eng = MultiplayerEngine::instance();
    auto orig = eng.registry_
                    ? eng.registry_->original<FnStatusInt>(HookId::DrinkerStatus_AddAlcohol)
                    : nullptr;
    if (orig) orig(status_comp, amount);
    if (eng.config().sync_alcohol) eng.status_.on_add_alcohol(status_comp, amount);
}

void MultiplayerEngine::detour_set_alcohol(void* status_comp, int32_t value, bool show_change) {
    MultiplayerEngine& eng = MultiplayerEngine::instance();
    auto orig = eng.registry_
                    ? eng.registry_->original<FnStatusIntBool>(HookId::DrinkerStatus_SetAlcohol)
                    : nullptr;
    if (orig) orig(status_comp, value, show_change);
    if (eng.config().sync_alcohol) eng.status_.on_set_alcohol(status_comp, value, show_change);
}

void MultiplayerEngine::detour_set_alc_max(void* status_comp, int32_t value) {
    MultiplayerEngine& eng = MultiplayerEngine::instance();
    auto orig = eng.registry_
                    ? eng.registry_->original<FnStatusInt>(HookId::DrinkerStatus_SetAlcMax)
                    : nullptr;
    if (orig) orig(status_comp, value);
    if (eng.config().sync_alcohol) eng.status_.on_set_alc_max(status_comp, value);
}

void MultiplayerEngine::detour_set_total_tp(void* status_comp, int32_t value) {
    MultiplayerEngine& eng = MultiplayerEngine::instance();
    auto orig = eng.registry_
                    ? eng.registry_->original<FnStatusInt>(HookId::DrinkerStatus_SetTotalTP)
                    : nullptr;
    if (orig) orig(status_comp, value);
    if (eng.config().sync_alcohol) eng.status_.on_set_total_tp(status_comp, value);
}

void MultiplayerEngine::detour_bust(void* status_comp) {
    MultiplayerEngine& eng = MultiplayerEngine::instance();
    auto orig = eng.registry_
                    ? eng.registry_->original<FnStatusVoid>(HookId::DrinkerStatus_Bust)
                    : nullptr;
    if (orig) orig(status_comp);
    if (eng.config().sync_alcohol) eng.status_.on_bust(status_comp);
}

void MultiplayerEngine::detour_add_alcohol_max(void* progress_sub, int32_t amount) {
    MultiplayerEngine& eng = MultiplayerEngine::instance();
    auto orig = eng.registry_
                    ? eng.registry_->original<FnStatusInt>(HookId::Progress_AddAlcoholMax)
                    : nullptr;
    if (progress_sub) GameContext::instance().set_progress_sub(progress_sub);
    if (orig) orig(progress_sub, amount);
    if (eng.config().sync_alcohol) eng.status_.on_add_alcohol_max(progress_sub, amount);
}

void MultiplayerEngine::detour_acquire_soul(void* soul_sub, void* soul) {
    MultiplayerEngine& eng = MultiplayerEngine::instance();
    auto orig = eng.registry_
                    ? eng.registry_->original<FnAcquireSoul>(HookId::Soul_AcquireSoul)
                    : nullptr;
    if (soul_sub) GameContext::instance().set_soul_sub(soul_sub);
    if (orig) orig(soul_sub, soul);
    if (eng.config().sync_souls) {
        SyncSouls::instance().on_local_acquire_soul(soul_sub, 0);
    }
}

void MultiplayerEngine::detour_reset_run_state(void* soul_sub) {
    MultiplayerEngine& eng = MultiplayerEngine::instance();
    auto orig = eng.registry_
                    ? eng.registry_->original<FnResetRunState>(HookId::Soul_ResetRunState)
                    : nullptr;
    if (soul_sub) GameContext::instance().set_soul_sub(soul_sub);
    if (orig) orig(soul_sub);
    if (eng.config().sync_souls) {
        SyncSouls::instance().on_local_reset_run_state(soul_sub);
    }
}

} // namespace pgmp
