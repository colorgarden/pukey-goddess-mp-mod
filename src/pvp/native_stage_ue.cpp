// allow: SIZE_OK — single native UE/world/avatar bridge with guarded Windows calls
#include "native_stage_ue.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#include "../game_context.hpp"
#include "../game_offsets.hpp"
#include "../ue_types.hpp"
#endif

namespace pgmp::pvp {

#ifdef _WIN32

namespace {

constexpr uintptr_t kRvaGWorld = 0x0899E630;
constexpr uintptr_t kRvaUWorldGetMapName = 0x02FAF260;
constexpr uintptr_t kRvaOpenLevel = 0x02892CF0;
constexpr uintptr_t kRvaFNameFromView = 0x01304220;
constexpr uintptr_t kRvaFStringAssign = 0x01304720;
constexpr uintptr_t kRvaBeginDeferredSpawn = 0x02876750;
constexpr uintptr_t kRvaFinishSpawning = 0x023FB620;
constexpr uintptr_t kRvaGetPlayerController = 0x028848A0;
constexpr uintptr_t kRvaGetPawn = 0x02C7C620;
constexpr uintptr_t kRvaGetPlayerViewPoint = 0x02C7C920;
constexpr uintptr_t kRvaSetActorLocationAndRotation = 0x0240A530;
constexpr uintptr_t kRvaStaticFindObject = 0x015001A0;
constexpr uintptr_t kRvaStaticLoadClass = 0x01500B40;
constexpr uintptr_t kRvaSearchModeStart = 0x04E200F0;
constexpr uintptr_t kRvaMainGameStart = 0x04DF81F0;
constexpr uintptr_t kRvaMainGameEnd = 0x04DEFC00;

constexpr uintptr_t kSmsSearchModePlayerOffset = 0x60;
constexpr uintptr_t kActorRootComponentOffset = 0x1B8;
constexpr uintptr_t kPaperFlipbookSetFlipbookSlot = 0x0AF8;
constexpr uintptr_t kActorK2DestroyActorSlot = 0x0350;

struct NativeVector {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

struct NativeRotator {
    double pitch = 0.0;
    double yaw = 0.0;
    double roll = 0.0;
};

struct NativeStringView {
    const wchar_t* data = nullptr;
    int32_t size = 0;
    int32_t capacity_hint = 0;
};

struct alignas(16) NativeTransform {
    double rot_x = 0.0;
    double rot_y = 0.0;
    double rot_z = 0.0;
    double rot_w = 1.0;
    double loc_x = 0.0;
    double loc_y = 0.0;
    double loc_z = 0.0;
    double loc_pad = 0.0;
    double scale_x = 1.0;
    double scale_y = 1.0;
    double scale_z = 1.0;
    double scale_pad = 0.0;
};

static_assert(sizeof(NativeStringView) == 0x10);
static_assert(sizeof(NativeTransform) == 0x60);

struct SubsystemSnapshot {
    void* mgs_bartender = nullptr;
    void* sms_player = nullptr;
    void* sms = nullptr;
    bool valid = false;
};

template <typename Fn>
Fn resolve_fn(uintptr_t base, uintptr_t rva) {
    if (base == 0) {
        return nullptr;
    }
    return reinterpret_cast<Fn>(base + rva);
}

void* read_global_ptr(uintptr_t base, uintptr_t rva) {
    if (base == 0) {
        return nullptr;
    }
    return *reinterpret_cast<void* const*>(base + rva);
}

std::wstring widen_ascii(const std::string& text) {
    std::wstring out;
    out.reserve(text.size());
    for (unsigned char c : text) {
        out.push_back(static_cast<wchar_t>(c));
    }
    return out;
}

NativeStringView make_string_view(const wchar_t* text) {
    NativeStringView view{};
    if (text != nullptr) {
        view.data = text;
        view.size = static_cast<int32_t>(std::wcslen(text));
    }
    return view;
}

void* static_find_object_view(uintptr_t base, const wchar_t* data, int32_t size) {
    if (base == 0 || data == nullptr || size < 0) {
        return nullptr;
    }
    using FnStaticFindObject = void* (*)(void*, void*, const NativeStringView*, bool);
    auto find_object = resolve_fn<FnStaticFindObject>(base, kRvaStaticFindObject);
    if (find_object == nullptr) {
        return nullptr;
    }
    const NativeStringView view{data, size, 0};
    return find_object(nullptr, nullptr, &view, true);
}

void* static_find_object(uintptr_t base, const wchar_t* text) {
    if (text == nullptr) {
        return nullptr;
    }
    return static_find_object_view(
        base, text, static_cast<int32_t>(std::wcslen(text)));
}

void* find_subsystem(uintptr_t base, const wchar_t* class_path) {
    if (base == 0 || class_path == nullptr) {
        return nullptr;
    }
    void* cls = static_find_object(base, class_path);
    if (!ue::is_valid_uobject(base, cls)) {
        return nullptr;
    }
    const int32_t num_elems =
        *reinterpret_cast<const int32_t*>(base + ue::rva::GUObjectArray_NumElements);
    auto** chunks =
        *reinterpret_cast<ue::FUObjectItem***>(base + ue::rva::GUObjectArray_Objects);
    if (chunks == nullptr || num_elems <= 0 || num_elems > 4000000) {
        return nullptr;
    }
    for (int32_t i = 0; i < num_elems; ++i) {
        ue::FUObjectItem* chunk = chunks[static_cast<uint32_t>(i) >> 16];
        if (chunk == nullptr) {
            continue;
        }
        const ue::FUObjectItem& item = chunk[static_cast<uint32_t>(i) & 0xFFFFu];
        if (item.Object == nullptr) {
            continue;
        }
        if ((static_cast<uint32_t>(item.Flags) & 0x10200000u) != 0) {
            continue;
        }
        const ue::UObject* obj = reinterpret_cast<const ue::UObject*>(item.Object);
        if ((obj->ObjectFlags & 0x00000010) != 0) {
            continue;
        }
        if (obj->ClassPrivate == cls) {
            return item.Object;
        }
    }
    return nullptr;
}

bool world_object_looks_live(uintptr_t base, const void* ptr) {
    if (base == 0 || ptr == nullptr) {
        return false;
    }
    if (ue::is_valid_uobject(base, ptr)) {
        return true;
    }
    const auto* obj = static_cast<const ue::UObject*>(ptr);
    const int32_t idx = obj->InternalIndex;
    if (idx < 0) {
        return false;
    }
    const int32_t num_elems =
        *reinterpret_cast<const int32_t*>(base + ue::rva::GUObjectArray_NumElements);
    if (num_elems <= 0 || num_elems > 4000000 || idx >= num_elems) {
        return false;
    }
    auto** chunks =
        *reinterpret_cast<ue::FUObjectItem***>(base + ue::rva::GUObjectArray_Objects);
    if (chunks == nullptr) {
        return false;
    }
    ue::FUObjectItem* chunk = chunks[static_cast<uint32_t>(idx) >> 16];
    if (chunk == nullptr) {
        return false;
    }
    const ue::FUObjectItem& item = chunk[static_cast<uint32_t>(idx) & 0xFFFFu];
    return item.Object == ptr;
}

void* get_engine_world(uintptr_t base) {
    if (base == 0) {
        return nullptr;
    }
    void* world = read_global_ptr(base, kRvaGWorld);
    return world_object_looks_live(base, world) ? world : nullptr;
}

std::string read_world_map_name(uintptr_t base, void* world) {
    if (base == 0 || !ue::is_valid_uobject(base, world)) {
        return std::string();
    }
    using FnGetMapName = ue::FString* (*)(const void*, ue::FString*);
    auto get_map_name = resolve_fn<FnGetMapName>(base, kRvaUWorldGetMapName);
    if (get_map_name == nullptr) {
        return std::string();
    }
    ue::FString name{};
    const ue::FString* returned = get_map_name(world, &name);
    const ue::FString& map_name = returned != nullptr ? *returned : name;
    if (map_name.Data.Data == nullptr || map_name.Data.Num <= 1 || map_name.Data.Num > 512) {
        return std::string();
    }
    std::string out;
    out.reserve(static_cast<size_t>(map_name.Data.Num));
    for (int32_t i = 0; i < map_name.Data.Num - 1; ++i) {
        const wchar_t wc = map_name.Data.Data[i];
        out.push_back(wc >= 32 && wc < 127 ? static_cast<char>(wc) : '?');
    }
    return out;
}

SubsystemSnapshot take_subsystem_snapshot(uintptr_t base) {
    SubsystemSnapshot snap;
    if (base == 0) {
        return snap;
    }
    void* mgs = pgmp::GameContext::instance().main_game_sub();
    if (mgs != nullptr && ue::is_valid_uobject(base, mgs)) {
        snap.mgs_bartender = ue::read_mem<void*>(mgs, ue::off::MGS_Bartender);
    }
    snap.sms = find_subsystem(base, L"/Script/Bacchus.BCS_SearchModeSubsystem");
    if (snap.sms != nullptr) {
        snap.sms_player = ue::read_mem<void*>(snap.sms, kSmsSearchModePlayerOffset);
    }
    snap.valid = true;
    return snap;
}

void check_subsystem_invariants_readonly(uintptr_t base,
                                         const SubsystemSnapshot& snap,
                                         StagePresentationFence& fence) {
    if (base == 0 || !snap.valid) {
        return;
    }
    void* mgs = pgmp::GameContext::instance().main_game_sub();
    if (mgs != nullptr && ue::is_valid_uobject(base, mgs)) {
        void* now = ue::read_mem<void*>(mgs, ue::off::MGS_Bartender);
        if (now != snap.mgs_bartender) {
            fence.guard_native_mutation(
                NativeMutationAttempt{NativeMutationKind::SubsystemRegistration,
                                      "MainGameSubsystem+0xB8 mutated"});
        }
    }
    if (snap.sms != nullptr && ue::is_valid_uobject(base, snap.sms)) {
        void* now = ue::read_mem<void*>(snap.sms, kSmsSearchModePlayerOffset);
        if (now != snap.sms_player) {
            fence.guard_native_mutation(
                NativeMutationAttempt{NativeMutationKind::SubsystemRegistration,
                                      "SearchModeSubsystem+0x60 mutated"});
        }
    }
}

enum class OpenLevelCallResult { Ok, NoWorld, Failed };

bool same_map_name(const std::string& lhs, const std::string& rhs) {
    auto normalize = [](const std::string& path) {
        std::string name = path;
        const size_t slash = name.find_last_of('/');
        if (slash != std::string::npos) name = name.substr(slash + 1);
        const size_t dot = name.find('.');
        if (dot != std::string::npos) name = name.substr(0, dot);
        for (char& c : name) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        return name;
    };
    const std::string a = normalize(lhs);
    const std::string b = normalize(rhs);
    return !a.empty() && a == b;
}

OpenLevelCallResult native_open_level(uintptr_t base, const std::string& map_path) {
    if (base == 0) {
        return OpenLevelCallResult::Ok;
    }
    void* world = get_engine_world(base);
    if (world == nullptr) {
        return OpenLevelCallResult::NoWorld;
    }
    using FnFNameFromView = uint64_t* (*)(uint64_t*, int32_t, const wchar_t*, int32_t);
    using FnFStringAssign = ue::FString* (*)(ue::FString*, const wchar_t*);
    using FnOpenLevel = void (*)(void*, uint64_t, bool, ue::FString*);
    auto fname_from_view = resolve_fn<FnFNameFromView>(base, kRvaFNameFromView);
    auto fstring_assign = resolve_fn<FnFStringAssign>(base, kRvaFStringAssign);
    auto open_level = resolve_fn<FnOpenLevel>(base, kRvaOpenLevel);
    if (fname_from_view == nullptr || fstring_assign == nullptr || open_level == nullptr) {
        return OpenLevelCallResult::Failed;
    }
    const std::wstring wide_map = widen_ascii(map_path);
    uint64_t level_fname = 0;
    fname_from_view(&level_fname, static_cast<int32_t>(wide_map.size()), wide_map.c_str(), 1);
    ue::FString options{};
    fstring_assign(&options, L"");
    open_level(world, level_fname, true, &options);
    return OpenLevelCallResult::Ok;
}

bool native_start_search(uintptr_t base) {
    if (base == 0) {
        return true;
    }
    void* sms = find_subsystem(base, L"/Script/Bacchus.BCS_SearchModeSubsystem");
    if (!ue::is_valid_uobject(base, sms)) {
        return false;
    }
    const void* active_player = ue::read_mem<void*>(sms, kSmsSearchModePlayerOffset);
    if (ue::is_valid_uobject(base, active_player)) {
        return true;
    }
    using FnStart = void (*)(void*, bool, bool);
    auto start = resolve_fn<FnStart>(base, kRvaSearchModeStart);
    if (start == nullptr) {
        return false;
    }
    start(sms, false, false);
    return true;
}

bool native_start_duel(uintptr_t base) {
    if (base == 0) {
        return true;
    }
    void* mgs = pgmp::GameContext::instance().main_game_sub();
    if (!ue::is_valid_uobject(base, mgs)) {
        return false;
    }
    using FnStart = bool (*)(void*, bool);
    auto start = resolve_fn<FnStart>(base, kRvaMainGameStart);
    if (start == nullptr) {
        return false;
    }
    (void)start(mgs, true);
    return true;
}

bool native_end_duel(uintptr_t base) {
    if (base == 0) {
        return false;
    }
    void* mgs = pgmp::GameContext::instance().main_game_sub();
    if (!ue::is_valid_uobject(base, mgs)) {
        return false;
    }
    using FnEnd = void (*)(void*);
    auto end = resolve_fn<FnEnd>(base, kRvaMainGameEnd);
    if (end == nullptr) {
        return false;
    }
    end(mgs);
    return true;
}

std::string flipbook_object_path(const std::string& asset_path) {
    std::string path =
        asset_path.empty() ? std::string(kFamStandbyFrontFlipbook) : asset_path;
    const size_t slash = path.find_last_of('/');
    const size_t dot = path.find_last_of('.');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) {
        const std::string name =
            slash == std::string::npos ? path : path.substr(slash + 1);
        if (!name.empty()) {
            path += "." + name;
        }
    }
    return path;
}

std::string flipbook_path_for_id(uint32_t flipbook_id, const std::string& fallback_path) {
    struct Entry {
        uint32_t id;
        const char* path;
    };
    static constexpr Entry kEntries[] = {
        {0u, "/Game/Bacchus/Art/Character/Fam/Animation/PF_FAM_STANDBY_A_TYPEA_FRONT"},
        {1u, "/Game/Bacchus/Art/Character/Fam/Animation/PF_FAM_STANDBY_A_TYPEA_BACK"},
        {2u, "/Game/Bacchus/Art/Character/Fam/Animation/PF_FAM_WALK_A_TYPEA_FRONT"},
        {3u, "/Game/Bacchus/Art/Character/Fam/Animation/PF_FAM_WALK_A_TYPEA_BACK"},
        {4u, "/Game/Bacchus/Art/Character/Fam/Animation/PF_FAM_CHEER_A_TYPEA_FRONT"},
        {5u, "/Game/Bacchus/Art/Character/Fam/Animation/PF_FAM_BUST_A_TYPEA_FRONT"},
    };
    for (const Entry& entry : kEntries) {
        if (entry.id == flipbook_id) {
            return std::string(entry.path);
        }
    }
    return fallback_path.empty() ? std::string(kFamStandbyFrontFlipbook) : fallback_path;
}

void* resolve_flipbook_asset(uintptr_t base, const std::string& asset_path) {
    if (base == 0) {
        return nullptr;
    }
    const std::wstring object_path = widen_ascii(flipbook_object_path(asset_path));
    void* asset = static_find_object_view(
        base, object_path.c_str(), static_cast<int32_t>(object_path.size()));
    if (ue::is_valid_uobject(base, asset)) {
        return asset;
    }
    const std::wstring fallback =
        widen_ascii(flipbook_object_path(kFamStandbyFrontFlipbook));
    asset = static_find_object_view(
        base, fallback.c_str(), static_cast<int32_t>(fallback.size()));
    return ue::is_valid_uobject(base, asset) ? asset : nullptr;
}

bool call_set_flipbook(uintptr_t base, void* component, void* flipbook) {
    if (!ue::is_valid_uobject(base, component) || !ue::is_valid_uobject(base, flipbook)) {
        return false;
    }
    void** vtable = *reinterpret_cast<void***>(component);
    if (vtable == nullptr) {
        return false;
    }
    using FnSetFlipbook = bool (*)(void*, void*);
    auto set_flipbook = reinterpret_cast<FnSetFlipbook>(
        *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(vtable) +
                                  kPaperFlipbookSetFlipbookSlot));
    if (set_flipbook == nullptr) {
        return false;
    }
    return set_flipbook(component, flipbook);
}

bool native_apply_proxy_flipbook(uintptr_t base,
                                 void* actor,
                                 const std::string& asset_path) {
    if (base == 0) {
        return true;
    }
    if (!ue::is_valid_uobject(base, actor)) {
        return false;
    }
    void* component = ue::read_mem<void*>(actor, kActorRootComponentOffset);
    if (!ue::is_valid_uobject(base, component)) {
        return false;
    }
    void* flipbook = resolve_flipbook_asset(base, asset_path);
    if (!ue::is_valid_uobject(base, flipbook)) {
        return false;
    }
    return call_set_flipbook(base, component, flipbook);
}

std::string hex_ptr(const void* ptr) {
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "0x%llx",
                  static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(ptr)));
    return std::string(buf);
}

std::string hex_u32(uint32_t value) {
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "0x%08x", value);
    return std::string(buf);
}

void* native_spawn_proxy(uintptr_t base,
                         const AvatarSpec& spec,
                         const AvatarTransform& transform,
                         std::string* out_error) {
    if (base == 0) {
        if (out_error) *out_error = "module base is zero";
        return nullptr;
    }
    void* world = get_engine_world(base);
    if (world == nullptr) {
        if (out_error) *out_error = "GWorld is null";
        return nullptr;
    }
    const NativeStringView class_view =
        make_string_view(L"/Script/Paper2D.PaperFlipbookActor");
    const NativeStringView empty_view = make_string_view(L"");
    using FnStaticLoadClass =
        void* (*)(void*, void*, const NativeStringView*, const NativeStringView*, uint32_t,
                  void*);
    auto load_class = resolve_fn<FnStaticLoadClass>(base, kRvaStaticLoadClass);
    void* actor_class = nullptr;
    if (load_class != nullptr) {
        actor_class = load_class(nullptr, nullptr, &class_view, &empty_view, 0, nullptr);
    }
    if (!ue::is_valid_uobject(base, actor_class)) {
        const void* loaded = actor_class;
        actor_class = static_find_object(base, L"/Script/Paper2D.PaperFlipbookActor");
        if (!ue::is_valid_uobject(base, actor_class)) {
            if (out_error) {
                *out_error = "class lookup failed (StaticLoadClass=" + hex_ptr(loaded) +
                             ", StaticFindObject=" + hex_ptr(actor_class) + ")";
            }
            return nullptr;
        }
    }

    NativeTransform native_transform{};
    const double half_yaw = static_cast<double>(transform.yaw) * (3.14159265358979323846 / 360.0);
    native_transform.rot_z = std::sin(half_yaw);
    native_transform.rot_w = std::cos(half_yaw);
    native_transform.loc_x = static_cast<double>(transform.x);
    native_transform.loc_y = static_cast<double>(transform.y);
    native_transform.loc_z = static_cast<double>(transform.z);

    using FnBeginDeferredSpawn =
        void* (*)(void*, const void*, const NativeTransform*, uint8_t, void*, uint8_t);
    auto begin_spawn = resolve_fn<FnBeginDeferredSpawn>(base, kRvaBeginDeferredSpawn);
    if (begin_spawn == nullptr) {
        if (out_error) *out_error = "BeginDeferredActorSpawnFromClass unresolved";
        return nullptr;
    }
    void* actor_class_ref = actor_class;
    const uint32_t class_flags = ue::read_mem<uint32_t>(actor_class, 0xd8);
    void* actor = begin_spawn(world, &actor_class_ref, &native_transform, 1, nullptr, 1);
    if (!ue::is_valid_uobject(base, actor)) {
        if (out_error) {
            *out_error = "BeginDeferredActorSpawnFromClass returned " + hex_ptr(actor) +
                         " (world=" + hex_ptr(world) + ", class=" + hex_ptr(actor_class) +
                         ", class_flags=" + hex_u32(class_flags) + ")";
        }
        return nullptr;
    }
    using FnFinishSpawning =
        void* (*)(void*, const NativeTransform*, bool, void*, uint8_t);
    auto finish_spawn = resolve_fn<FnFinishSpawning>(base, kRvaFinishSpawning);
    if (finish_spawn != nullptr) {
        (void)finish_spawn(actor, &native_transform, false, nullptr, 0);
    }
    const std::string asset_path = spec.flipbook_asset_path.empty()
                                       ? std::string(kFamStandbyFrontFlipbook)
                                       : spec.flipbook_asset_path;
    (void)native_apply_proxy_flipbook(base, actor, asset_path);
    return actor;
}

bool native_update_proxy(uintptr_t base, void* actor, const AvatarTransform& transform) {
    if (base == 0) {
        return true;
    }
    if (!ue::is_valid_uobject(base, actor)) {
        return false;
    }
    NativeVector location{transform.x, transform.y, transform.z};
    NativeRotator rotation{0.0, transform.yaw, 0.0};
    using FnSetTransform =
        bool (*)(void*, const NativeVector*, const NativeRotator*, bool, void*, int32_t);
    auto set_transform =
        resolve_fn<FnSetTransform>(base, kRvaSetActorLocationAndRotation);
    if (set_transform == nullptr) {
        return false;
    }
    return set_transform(actor, &location, &rotation, false, nullptr, 0);
}

void native_destroy_proxy(uintptr_t base, void* actor) {
    if (base == 0 || !ue::is_valid_uobject(base, actor)) {
        return;
    }
    void** vtable = *reinterpret_cast<void***>(actor);
    if (vtable == nullptr) {
        return;
    }
    using FnDestroyActor = void (*)(void*);
    auto destroy_actor = reinterpret_cast<FnDestroyActor>(
        *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(vtable) +
                                  kActorK2DestroyActorSlot));
    if (destroy_actor != nullptr) {
        destroy_actor(actor);
    }
}

bool native_sample_view(uintptr_t base, Vec3& out_location, Rotator& out_rotation) {
    if (base == 0) {
        return false;
    }
    void* world = get_engine_world(base);
    if (world == nullptr) {
        return false;
    }
    using FnGetPlayerController = void* (*)(const void*, int32_t);
    auto get_pc = resolve_fn<FnGetPlayerController>(base, kRvaGetPlayerController);
    void* pc = get_pc != nullptr ? get_pc(world, 0) : nullptr;
    if (!ue::is_valid_uobject(base, pc)) {
        return false;
    }
    using FnGetPawn = void* (*)(const void*, int32_t);
    auto get_pawn = resolve_fn<FnGetPawn>(base, kRvaGetPawn);
    if (get_pawn != nullptr) {
        void* pawn = get_pawn(pc, 0);
        if (!ue::is_valid_uobject(base, pawn)) {
            return false;
        }
    }
    using FnGetViewPoint = void (*)(const void*, NativeVector*, NativeRotator*);
    auto get_view = resolve_fn<FnGetViewPoint>(base, kRvaGetPlayerViewPoint);
    if (get_view == nullptr) {
        return false;
    }
    NativeVector location{};
    NativeRotator rotation{};
    get_view(pc, &location, &rotation);
    out_location = Vec3{location.x, location.y, location.z};
    out_rotation = Rotator{rotation.pitch, rotation.yaw, rotation.roll};
    return true;
}

} // namespace

#endif // _WIN32

NativeStageUe::NativeStageUe(uintptr_t module_base) : module_base_(module_base) {}

NativeStageUe::~NativeStageUe() {
    if (state_ != StageLifecycleState::Uninitialized) {
        teardown();
    }
}

bool NativeStageUe::reject(const std::string& message) {
    error_ = message;
    return false;
}

void NativeStageUe::clear_bindings() {
    bound_ = false;
    cue_sink_attached_ = false;
    input_sink_attached_ = false;
}

bool NativeStageUe::prepare(StageMode mode, StageSeatView viewer) {
    if (state_ != StageLifecycleState::Uninitialized &&
        state_ != StageLifecycleState::Failed) {
        return reject("prepare: stage is not uninitialized");
    }
    presented_frames_.clear();
    enqueued_cues_.clear();
    pending_inputs_.clear();
    last_frame_ = StageFrame{};
    has_frame_ = false;
    clear_bindings();
    fence_.reset();
    fence_.set_fencing_active(true);
    mode_ = mode;
    viewer_ = viewer;
    state_ = StageLifecycleState::Prepared;
    error_.clear();
    return true;
}

bool NativeStageUe::bind() {
    if (state_ != StageLifecycleState::Prepared) {
        return reject("bind: stage is not prepared");
    }
    bound_ = true;
    cue_sink_attached_ = true;
    input_sink_attached_ = true;
    state_ = StageLifecycleState::Bound;
    error_.clear();
#ifdef _WIN32
    if (module_base_ == 0) {
        module_base_ = pgmp::GameContext::instance().module_base();
    }
    if (module_base_ != 0 && !has_subsystem_snapshot_) {
        const SubsystemSnapshot snap = take_subsystem_snapshot(module_base_);
        saved_mgs_bartender_ = snap.mgs_bartender;
        saved_search_mode_player_ = snap.sms_player;
        search_mode_subsystem_ = snap.sms;
        has_subsystem_snapshot_ = snap.valid;
    }
#endif
    return true;
}

bool NativeStageUe::present(const StageFrame& frame) {
    if (state_ != StageLifecycleState::Bound &&
        state_ != StageLifecycleState::Active &&
        state_ != StageLifecycleState::Paused) {
        return reject("present: stage is not bound");
    }
    if (frame.mode != mode_ || frame.viewer_seat != viewer_) {
        return reject("present: frame mode or viewer mismatch");
    }
    last_frame_ = frame;
    has_frame_ = true;
    presented_frames_.push_back(frame);
    state_ = frame.paused ? StageLifecycleState::Paused : StageLifecycleState::Active;
#ifdef _WIN32
    if (module_base_ != 0 && has_subsystem_snapshot_) {
        const SubsystemSnapshot snap{saved_mgs_bartender_, saved_search_mode_player_,
                                     search_mode_subsystem_, true};
        check_subsystem_invariants_readonly(module_base_, snap, fence_);
    }
#endif
    error_.clear();
    return true;
}

bool NativeStageUe::enqueue_cue(const StageCue& cue) {
    if (state_ != StageLifecycleState::Active) {
        return reject("enqueue_cue: stage is not active");
    }
    StageCue normalized;
    if (!fence_.allow_cue(cue, normalized)) {
        error_.clear();
        return false;
    }
    enqueued_cues_.push_back(std::move(normalized));
    error_.clear();
    return true;
}

bool NativeStageUe::poll_input(StageInputEvent& out) {
    while (!pending_inputs_.empty()) {
        const StageInputEvent event = pending_inputs_.front();
        pending_inputs_.pop_front();
        if (!has_frame_ || !fence_.input_allowed_now(event, last_frame_, state_)) {
            continue;
        }
        out = event;
        error_.clear();
        return true;
    }
    return false;
}

void NativeStageUe::teardown() {
    state_ = StageLifecycleState::TearingDown;
    clear_bindings();
    std::vector<uint64_t> handles;
    handles.reserve(proxies_.size());
    for (const auto& entry : proxies_) {
        handles.push_back(entry.first);
    }
    for (uint64_t handle : handles) {
        destroy_proxy(handle);
    }
    proxies_.clear();
    active_proxy_handle_ = 0;
#ifdef _WIN32
    if (started_native_duel_ && module_base_ != 0) {
        (void)native_end_duel(module_base_);
    }
    started_native_duel_ = false;
    saved_mgs_bartender_ = nullptr;
    saved_search_mode_player_ = nullptr;
    search_mode_subsystem_ = nullptr;
    has_subsystem_snapshot_ = false;
#endif
    presented_frames_.clear();
    enqueued_cues_.clear();
    pending_inputs_.clear();
    last_frame_ = StageFrame{};
    has_frame_ = false;
    fence_.reset();
    fence_.set_fencing_active(false);
    mode_ = StageMode::ModeA_Symmetric;
    viewer_ = StageSeatView::Host;
    state_ = StageLifecycleState::Uninitialized;
    error_.clear();
}

StageLifecycleState NativeStageUe::state() const {
    return state_;
}

const std::string& NativeStageUe::last_error() const {
    return error_;
}

std::string NativeStageUe::current_map_path() const {
#ifdef _WIN32
    if (module_base_ != 0) {
        void* world = get_engine_world(module_base_);
        const std::string name = read_world_map_name(module_base_, world);
        if (!name.empty()) {
            return name;
        }
    }
#endif
    return current_map_;
}

bool NativeStageUe::is_in_search_mode() const {
    if (in_search_mode_) {
        return true;
    }
    return current_map_path().find("SearchMode") != std::string::npos;
}

bool NativeStageUe::is_in_main_game() const {
    if (in_main_game_) {
        return true;
    }
#ifdef _WIN32
    if (module_base_ != 0) {
        void* mgs = pgmp::GameContext::instance().main_game_sub();
        return ue::is_valid_uobject(module_base_, mgs);
    }
#endif
    return false;
}

bool NativeStageUe::request_open_level(const std::string& map_path) {
    last_requested_map_ = map_path;
    pending_open_level_map_.clear();
    in_search_mode_ = false;
    in_main_game_ = false;
#ifdef _WIN32
    if (module_base_ != 0) {
        const OpenLevelCallResult result = native_open_level(module_base_, map_path);
        if (result == OpenLevelCallResult::NoWorld) {
            current_map_.clear();
            pending_open_level_map_ = map_path;
            error_ = "no active UWorld (" + debug_world_info() + ")";
            return true;
        }
        if (result == OpenLevelCallResult::Failed) {
            return reject("request_open_level: native OpenLevel failed");
        }
        current_map_.clear();
        error_.clear();
        return true;
    }
#endif
    current_map_ = map_path;
    error_.clear();
    return true;
}

void NativeStageUe::retry_pending_open_level() {
#ifdef _WIN32
    if (module_base_ == 0 || pending_open_level_map_.empty()) {
        return;
    }
    void* world = get_engine_world(module_base_);
    if (world == nullptr) {
        return;
    }
    const std::string live_map = read_world_map_name(module_base_, world);
    if (!live_map.empty() && same_map_name(live_map, pending_open_level_map_)) {
        pending_open_level_map_.clear();
        return;
    }
    if (native_open_level(module_base_, pending_open_level_map_) == OpenLevelCallResult::Ok) {
        current_map_.clear();
        pending_open_level_map_.clear();
        error_.clear();
    }
#endif
}

std::string NativeStageUe::debug_world_info() const {
#ifdef _WIN32
    if (module_base_ == 0) {
        return "module_base=0";
    }
    void* world = read_global_ptr(module_base_, kRvaGWorld);
    char buf[256]{};
    if (world == nullptr) {
        std::snprintf(buf, sizeof(buf), "GWorld=null module=0x%llx",
                      static_cast<unsigned long long>(module_base_));
        return std::string(buf);
    }
    const auto* obj = static_cast<const ue::UObject*>(world);
    const int32_t idx = obj->InternalIndex;
    const int32_t num_elems =
        *reinterpret_cast<const int32_t*>(module_base_ + ue::rva::GUObjectArray_NumElements);
    auto** chunks =
        *reinterpret_cast<ue::FUObjectItem***>(module_base_ + ue::rva::GUObjectArray_Objects);
    uint32_t item_flags = 0;
    bool item_match = false;
    if (chunks != nullptr && idx >= 0 && idx < num_elems && num_elems > 0 &&
        num_elems <= 4000000) {
        ue::FUObjectItem* chunk = chunks[static_cast<uint32_t>(idx) >> 16];
        if (chunk != nullptr) {
            const ue::FUObjectItem& item =
                chunk[static_cast<uint32_t>(idx) & 0xFFFFu];
            item_match = (item.Object == world);
            item_flags = static_cast<uint32_t>(item.Flags);
        }
    }
    const bool strict_valid = ue::is_valid_uobject(module_base_, world);
    const bool live = world_object_looks_live(module_base_, world);
    const std::string live_map =
        item_match ? read_world_map_name(module_base_, world) : std::string();
    std::snprintf(buf, sizeof(buf),
                  "GWorld=0x%llx idx=%d num=%d item=%d flags=0x%08x strict=%d live=%d map=%s",
                  static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(world)),
                  idx, num_elems, item_match ? 1 : 0, item_flags,
                  strict_valid ? 1 : 0, live ? 1 : 0,
                  live_map.empty() ? "?" : live_map.c_str());
    return std::string(buf);
#else
    return "not-windows";
#endif
}

bool NativeStageUe::start_guest_search_mode() {
#ifdef _WIN32
    if (module_base_ != 0) {
        if (!native_start_search(module_base_)) {
            return reject("start_guest_search_mode: SearchModeSubsystem::Start failed");
        }
    }
#endif
    in_search_mode_ = true;
    in_main_game_ = false;
    error_.clear();
    return true;
}

bool NativeStageUe::start_duel_phase() {
#ifdef _WIN32
    if (module_base_ != 0) {
        if (!fence_.guard_native_mutation(
                NativeMutationAttempt{NativeMutationKind::NativeMatchAdvance,
                                      "MainGameSubsystem::Start"})) {
            return reject("start_duel_phase: native match advance blocked by PvP fence");
        }
        if (!native_start_duel(module_base_)) {
            return reject("start_duel_phase: MainGameSubsystem::Start failed");
        }
        started_native_duel_ = true;
    }
#endif
    in_main_game_ = true;
    in_search_mode_ = false;
    error_.clear();
    return true;
}

bool NativeStageUe::spawn_unregistered_proxy(const AvatarSpec& spec,
                                             const AvatarTransform& transform,
                                             uint64_t& out_handle) {
    void* actor = nullptr;
#ifdef _WIN32
    if (module_base_ != 0) {
        const SubsystemSnapshot snap = take_subsystem_snapshot(module_base_);
        std::string spawn_error;
        actor = native_spawn_proxy(module_base_, spec, transform, &spawn_error);
        check_subsystem_invariants_readonly(module_base_, snap, fence_);
        if (actor == nullptr) {
            const SubsystemSnapshot baseline = SubsystemSnapshot{
                saved_mgs_bartender_, saved_search_mode_player_, search_mode_subsystem_,
                has_subsystem_snapshot_};
            check_subsystem_invariants_readonly(module_base_, baseline, fence_);
            return reject("spawn_unregistered_proxy: " +
                          (spawn_error.empty() ? std::string("native spawn failed")
                                               : spawn_error));
        }
    }
#endif
    const uint64_t handle = next_proxy_handle_++;
    ProxyRecord record;
    record.spec = spec;
    record.transform = transform;
    record.flipbook_id = spec.flipbook_id;
    record.actor = actor;
    proxies_[handle] = std::move(record);
    active_proxy_handle_ = handle;
    ++spawn_count_;
    out_handle = handle;
    error_.clear();
    return true;
}

bool NativeStageUe::update_proxy(uint64_t handle,
                                 const AvatarTransform& transform,
                                 uint32_t flipbook_id) {
    auto it = proxies_.find(handle);
    if (it == proxies_.end()) {
        return reject("update_proxy: unknown handle");
    }
    const uint32_t previous_flipbook_id = it->second.flipbook_id;
    (void)previous_flipbook_id;
    it->second.transform = transform;
    it->second.flipbook_id = flipbook_id;
#ifdef _WIN32
    if (module_base_ != 0 && it->second.actor != nullptr) {
        if (!native_update_proxy(module_base_, it->second.actor, transform)) {
            return reject("update_proxy: SetActorLocationAndRotation failed");
        }
        if (flipbook_id != previous_flipbook_id) {
            const std::string path =
                flipbook_path_for_id(flipbook_id, it->second.spec.flipbook_asset_path);
            (void)native_apply_proxy_flipbook(module_base_, it->second.actor, path);
        }
    }
#endif
    error_.clear();
    return true;
}

void NativeStageUe::destroy_proxy(uint64_t handle) {
    auto it = proxies_.find(handle);
    if (it == proxies_.end()) {
        return;
    }
#ifdef _WIN32
    if (module_base_ != 0 && it->second.actor != nullptr) {
        native_destroy_proxy(module_base_, it->second.actor);
    }
#endif
    proxies_.erase(it);
    if (active_proxy_handle_ == handle) {
        active_proxy_handle_ = proxies_.empty() ? 0 : proxies_.begin()->first;
    }
    ++destroy_count_;
}

bool NativeStageUe::sample_player_view(Vec3& out_location, Rotator& out_rotation) const {
#ifdef _WIN32
    if (module_base_ != 0) {
        return native_sample_view(module_base_, out_location, out_rotation);
    }
#endif
    (void)out_location;
    (void)out_rotation;
    return false;
}

bool NativeStageUe::inject_input(const StageInputEvent& event) {
    if (!has_frame_ || !fence_.accept_input(event, last_frame_, state_)) {
        error_.clear();
        return false;
    }
    pending_inputs_.push_back(event);
    error_.clear();
    return true;
}

bool NativeStageUe::simulate_native_mutation(NativeMutationKind kind,
                                             const std::string& detail) {
    return fence_.guard_native_mutation(NativeMutationAttempt{kind, detail});
}

void NativeStageUe::set_world_state_for_recording(const std::string& map_path,
                                                  bool search_mode,
                                                  bool main_game) {
    current_map_ = map_path;
    pending_open_level_map_.clear();
    in_search_mode_ = search_mode;
    in_main_game_ = main_game;
}

uint64_t NativeStageUe::proxy_count() const {
    return static_cast<uint64_t>(proxies_.size());
}

bool NativeStageUe::has_proxy(uint64_t handle) const {
    return proxies_.find(handle) != proxies_.end();
}

ActiveProxyVisuals NativeStageUe::active_proxy_visuals() const {
    ActiveProxyVisuals visuals;
    if (proxies_.empty()) {
        return visuals;
    }
    auto it = active_proxy_handle_ != 0 ? proxies_.find(active_proxy_handle_)
                                        : proxies_.end();
    if (it == proxies_.end()) {
        it = proxies_.begin();
    }
    visuals.active = true;
    visuals.handle = it->first;
    visuals.spec = it->second.spec;
    visuals.spec.flipbook_id = it->second.flipbook_id;
    visuals.flipbook_id = it->second.flipbook_id;
    visuals.transform = it->second.transform;
    return visuals;
}

} // namespace pgmp::pvp
