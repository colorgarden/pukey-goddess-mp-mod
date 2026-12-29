#pragma once

#include "game_offsets.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <unordered_map>

// ============================================================================
// Verified UE 5.8 (CL-58902052) + /Script/Bacchus Binary Offsets & RVAs
// Target: PUKEY_GODDESS_SHOT_TRICK-Win64-Shipping.exe
// ============================================================================

namespace ue {

// Minimal Unreal Engine 5 container & object mirrors
template <typename T>
struct TArray {
    T*      Data;
    int32_t Num;
    int32_t Max;
};

struct FString {
    TArray<wchar_t> Data;
};

struct UObject {
    void**   VTable;        // +0x00
    int32_t  ObjectFlags;   // +0x08
    int32_t  InternalIndex; // +0x0C
    UObject* ClassPrivate;  // +0x10
    uint64_t NamePrivate;   // +0x18 (FName)
    UObject* OuterPrivate;  // +0x20
};

struct FUObjectItem {
    int32_t  ClusterIndex; // +0x00
    uint32_t Flags;        // +0x04 (EInternalObjectFlags)
    UObject* Object;       // +0x08
    int32_t  SerialNumber; // +0x10
    int32_t  Pad;          // +0x14 (stride = 0x18 = 24 bytes)
};
static_assert(sizeof(FUObjectItem) == 0x18, "FUObjectItem must be 24 bytes");
static_assert(offsetof(FUObjectItem, Flags) == 0x04, "FUObjectItem::Flags offset mismatch");
static_assert(offsetof(FUObjectItem, Object) == 0x08, "FUObjectItem::Object offset mismatch");
static_assert(offsetof(FUObjectItem, SerialNumber) == 0x10,
              "FUObjectItem::SerialNumber offset mismatch");

struct FBCS_GlassEffectToDrink {
    float Multiplier; // +0x00
};

struct FBCS_SoulModifierTotals {
    int32_t  AlcoholMaxBonus;                 // +0x00
    int32_t  FreeChangeCountBonus;            // +0x04
    int32_t  HandLimitBonus;                  // +0x08
    int32_t  RequiredAlcoholOffset;           // +0x0C
    float    CoinGainedMultiplier;            // +0x10
    uint32_t Pad;                             // +0x14
    uint8_t  SpecialDrinkRateMultipliersRaw[0x50]; // +0x18
};
static_assert(sizeof(FBCS_SoulModifierTotals) == 0x68, "FBCS_SoulModifierTotals must be 0x68 bytes");
static_assert(offsetof(FBCS_SoulModifierTotals, CoinGainedMultiplier) == 0x10, "CoinGainedMultiplier offset mismatch");
static_assert(offsetof(FBCS_SoulModifierTotals, SpecialDrinkRateMultipliersRaw) == 0x18, "SpecialDrinkRateMultipliersRaw offset mismatch");

template <typename T>
inline T read_mem(const void* base, uintptr_t offset) {
    T val{};
    if (!base) return val;
    std::memcpy(&val, static_cast<const uint8_t*>(base) + offset, sizeof(T));
    return val;
}

template <typename T>
inline void write_mem(void* base, uintptr_t offset, const T& val) {
    if (!base) return;
    std::memcpy(static_cast<uint8_t*>(base) + offset, &val, sizeof(T));
}

// Check if UObject is still valid (not PendingKill/Garbage) in GUObjectArray
inline bool is_valid_uobject(uintptr_t module_base, const void* obj_ptr) {
    if (!obj_ptr) return false;
    const auto* obj = static_cast<const UObject*>(obj_ptr);
    const int32_t idx = obj->InternalIndex;
    if (idx < 0) return false;
    const int32_t num_elems = *reinterpret_cast<const int32_t*>(module_base + rva::GUObjectArray_NumElements);
    if (idx >= num_elems || num_elems <= 0 || num_elems > 4000000) return false;
    auto** chunks = *reinterpret_cast<FUObjectItem***>(module_base + rva::GUObjectArray_Objects);
    if (!chunks) return false;
    FUObjectItem* chunk = chunks[static_cast<uint32_t>(idx) >> 16];
    if (!chunk) return false;
    const FUObjectItem& item = chunk[static_cast<uint32_t>(idx) & 0xFFFFu];
    if (item.Object != obj_ptr) return false;
    // Flag bits 0x10200000 checked by game in SelectGlass/Shuffle (Garbage / Unreachable)
    return (static_cast<uint32_t>(item.Flags) & 0x10200000u) == 0;
}

// Scan GUObjectArray for all objects matching a known ClassPrivate pointer
inline void collect_objects_of_class(
    uintptr_t module_base,
    const UObject* target_class,
    std::unordered_map<int32_t, void*>& id_to_obj,
    uintptr_t id_offset
) {
    if (!module_base || !target_class) return;
    const int32_t num_elems = *reinterpret_cast<const int32_t*>(module_base + rva::GUObjectArray_NumElements);
    auto** chunks = *reinterpret_cast<FUObjectItem***>(module_base + rva::GUObjectArray_Objects);
    if (!chunks || num_elems <= 0 || num_elems > 4000000) return;

    for (int32_t i = 0; i < num_elems; ++i) {
        FUObjectItem* chunk = chunks[static_cast<uint32_t>(i) >> 16];
        if (!chunk) continue;
        const FUObjectItem& item = chunk[static_cast<uint32_t>(i) & 0xFFFFu];
        if (!item.Object) continue;
        if ((static_cast<uint32_t>(item.Flags) & 0x10200000u) != 0) continue;
        if (item.Object->ClassPrivate == target_class) {
            int32_t id = read_mem<int32_t>(item.Object, id_offset);
            if (id != 0) {
                id_to_obj[id] = item.Object;
            }
        }
    }
}

} // namespace ue
