#include "../src/save_path.hpp"
#include "test_support.hpp"

#include <cstdio>
#include <string>
#include <string_view>

using namespace pgmp;

namespace {

constexpr uint32_t kGenericRead = 0x80000000u;
constexpr uint32_t kGenericWrite = 0x40000000u;
constexpr uint32_t kGenericAll = 0x10000000u;
constexpr uint32_t kFileWriteData = 0x00000002u;
constexpr uint32_t kFileAppendData = 0x00000004u;
constexpr uint32_t kDeleteAccess = 0x00010000u;
constexpr uint32_t kOpenExisting = 3u;
constexpr uint32_t kCreateNew = 1u;
constexpr uint32_t kCreateAlways = 2u;
constexpr uint32_t kTruncateExisting = 5u;
constexpr uint32_t kFileFlagDeleteOnClose = 0x04000000u;
constexpr uint32_t kFileAttributeNormal = 0x00000080u;

CreateFileRequest read_req() {
    return CreateFileRequest{kGenericRead, kOpenExisting, kFileAttributeNormal};
}

CreateFileRequest write_req() {
    return CreateFileRequest{kGenericWrite, kOpenExisting, kFileAttributeNormal};
}

bool blocks(std::wstring_view path, const CreateFileRequest& req) {
    return should_block_save_path(path, req, true);
}

bool allows_offline(std::wstring_view path, const CreateFileRequest& req) {
    return !should_block_save_path(path, req, false);
}

void expect_redirect(std::wstring_view input, std::wstring_view expected,
                     std::wstring_view folder = L"SaveGames_MP") {
    std::wstring out;
    PGMP_ASSERT(redirect_save_path(input, out, folder));
    PGMP_ASSERT(out == std::wstring(expected));
}

void expect_no_redirect(std::wstring_view input) {
    std::wstring out = L"<untouched>";
    PGMP_ASSERT(!redirect_save_path(input, out));
    PGMP_ASSERT(out == L"<untouched>");
}

void test_offline_always_allows() {
    const std::wstring_view path = L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames\\slot.sav";
    PGMP_ASSERT(allows_offline(path, write_req()));
    PGMP_ASSERT(allows_offline(path, CreateFileRequest{kDeleteAccess, kOpenExisting, kFileAttributeNormal}));
    PGMP_ASSERT(allows_offline(path, CreateFileRequest{kGenericRead, kCreateAlways, kFileAttributeNormal}));
    PGMP_ASSERT(allows_offline(path, CreateFileRequest{kGenericRead, kOpenExisting, kFileFlagDeleteOnClose}));
    PGMP_ASSERT(allows_offline(path, CreateFileRequest{kGenericAll, kCreateNew, kFileAttributeNormal}));
}

void test_blocks_save_targets_with_mutation() {
    const std::wstring_view path = L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames\\slot.sav";
    PGMP_ASSERT(blocks(path, write_req()));
    PGMP_ASSERT(blocks(path, CreateFileRequest{kGenericAll, kOpenExisting, kFileAttributeNormal}));
    PGMP_ASSERT(blocks(path, CreateFileRequest{kFileWriteData, kOpenExisting, kFileAttributeNormal}));
    PGMP_ASSERT(blocks(path, CreateFileRequest{kFileAppendData, kOpenExisting, kFileAttributeNormal}));
    PGMP_ASSERT(blocks(path, CreateFileRequest{kDeleteAccess, kOpenExisting, kFileAttributeNormal}));
    PGMP_ASSERT(blocks(path, CreateFileRequest{kGenericRead, kCreateNew, kFileAttributeNormal}));
    PGMP_ASSERT(blocks(path, CreateFileRequest{kGenericRead, kCreateAlways, kFileAttributeNormal}));
    PGMP_ASSERT(blocks(path, CreateFileRequest{kGenericRead, kTruncateExisting, kFileAttributeNormal}));
    PGMP_ASSERT(blocks(path, CreateFileRequest{kGenericRead, kOpenExisting, kFileFlagDeleteOnClose}));
}

void test_allows_pure_read_and_unrelated_files() {
    const std::wstring_view save = L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames\\slot.sav";
    PGMP_ASSERT(!blocks(save, read_req()));
    PGMP_ASSERT(!blocks(save, CreateFileRequest{kGenericRead, kOpenExisting, 0}));

    PGMP_ASSERT(!blocks(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames\\slot.sav.bak", write_req()));
    PGMP_ASSERT(!blocks(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames\\settings.txt", write_req()));
    PGMP_ASSERT(!blocks(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\Logs\\pukey_mp.log", write_req()));
    PGMP_ASSERT(!blocks(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\pukey_mp.ini", write_req()));
    PGMP_ASSERT(!blocks(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\ShaderCache\\shader.cache", write_req()));
    PGMP_ASSERT(!blocks(L"C:\\OtherGame\\slot.sav", write_req()));
}

void test_case_slashes_and_prefixes() {
    const std::wstring_view mixed =
        L"C:/GAME/pukey_GOddess_SHOT_trick/SAVED/SaveGames/SubDir/Slot.SAV";
    PGMP_ASSERT(blocks(mixed, write_req()));

    const std::wstring_view extended =
        L"\\\\?\\C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames\\slot.sav";
    PGMP_ASSERT(blocks(extended, write_req()));
    PGMP_ASSERT(!blocks(extended, read_req()));

    const std::wstring_view nt_prefix =
        L"\\??\\C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames\\slot.sav";
    PGMP_ASSERT(blocks(nt_prefix, write_req()));

    const std::wstring_view device_prefix =
        L"\\\\.\\C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames\\slot.sav";
    PGMP_ASSERT(blocks(device_prefix, write_req()));

    PGMP_ASSERT(blocks(L"\\\\?\\C:/Game/Saved/SaveGames/a.sav", write_req()));
}

void test_dot_segment_normalization() {
    PGMP_ASSERT(blocks(L"C:\\Game\\Saved\\Temp\\..\\SaveGames\\slot.sav", write_req()));
    PGMP_ASSERT(blocks(L"C:\\Game\\Saved\\SaveGames\\sub\\..\\deep\\slot.sav", write_req()));
    PGMP_ASSERT(blocks(L"C:\\Game\\Saved\\SaveGames\\.\\slot.sav", write_req()));
    PGMP_ASSERT(blocks(L"..\\Saved\\SaveGames\\slot.sav", write_req()));
    PGMP_ASSERT(blocks(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\Slot.sav", write_req()));
    PGMP_ASSERT(blocks(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames\\..\\SaveGames\\slot.sav", write_req()));

    PGMP_ASSERT(!blocks(L"C:\\OtherGame\\Saved\\SaveGames\\..\\Config\\slot.sav", write_req()));
    PGMP_ASSERT(!blocks(L"C:\\OtherGame\\Saved\\SaveGames\\..\\..\\Other\\slot.sav", write_req()));
    PGMP_ASSERT(!blocks(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames\\..\\..\\Other\\slot.sav", write_req()));
}

void test_empty_and_null_like_paths() {
    PGMP_ASSERT(!should_block_save_path(std::wstring_view(), write_req(), true));
    PGMP_ASSERT(!should_block_save_path(L"", write_req(), true));
    PGMP_ASSERT(!should_block_save_path(L"\\", write_req(), true));
    PGMP_ASSERT(!should_block_save_path(L"Saved", write_req(), true));
}

void test_redirect_savegames_targets() {
    expect_redirect(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames\\Slot01.sav",
                    L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames_MP\\Slot01.sav");
    expect_redirect(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames\\Slot01.sav.tmp",
                    L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames_MP\\Slot01.sav.tmp");
    expect_redirect(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames\\*",
                    L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames_MP\\*");
    expect_redirect(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames",
                    L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames_MP");
    expect_redirect(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames\\Sub\\nested.sav",
                    L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames_MP\\Sub\\nested.sav");
    expect_redirect(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames\\Sub\\notes.txt",
                    L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames_MP\\Sub\\notes.txt");
    expect_redirect(L"C:\\Game\\Saved\\SaveGames\\slot.sav",
                    L"C:\\Game\\Saved\\SaveGames_MP\\slot.sav");
    expect_redirect(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames\\Slot01.sav",
                    L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\Custom_Profile\\Slot01.sav",
                    L"Custom_Profile");
}

void test_redirect_case_slashes_and_prefixes() {
    expect_redirect(L"C:/GAME/pukey_GOddess_SHOT_trick/SAVED/SaveGames/SubDir/Slot.SAV",
                    L"C:\\GAME\\pukey_GOddess_SHOT_trick\\SAVED\\SaveGames_MP\\SubDir\\Slot.SAV");
    expect_redirect(L"\\\\?\\C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames\\slot.sav",
                    L"\\\\?\\C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames_MP\\slot.sav");
    expect_redirect(L"\\??\\C:\\Game\\Saved\\SaveGames\\slot.sav",
                    L"\\??\\C:\\Game\\Saved\\SaveGames_MP\\slot.sav");
    expect_redirect(L"\\\\.\\C:\\Game\\Saved\\SaveGames\\slot.sav",
                    L"\\\\.\\C:\\Game\\Saved\\SaveGames_MP\\slot.sav");
    expect_redirect(L"\\\\?\\C:/Game/Saved/SaveGames/a.sav",
                    L"\\\\?\\C:\\Game\\Saved\\SaveGames_MP\\a.sav");
}

void test_redirect_dot_segments() {
    expect_redirect(L"C:\\Game\\Saved\\Temp\\..\\SaveGames\\slot.sav",
                    L"C:\\Game\\Saved\\SaveGames_MP\\slot.sav");
    expect_redirect(L"C:\\Game\\Saved\\SaveGames\\sub\\..\\deep\\slot.sav",
                    L"C:\\Game\\Saved\\SaveGames_MP\\deep\\slot.sav");
    expect_redirect(L"C:\\Game\\Saved\\SaveGames\\.\\slot.sav",
                    L"C:\\Game\\Saved\\SaveGames_MP\\slot.sav");
    expect_redirect(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames\\..\\SaveGames\\slot.sav",
                    L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames_MP\\slot.sav");
    expect_redirect(L"C:/Game/Saved/Temp/../SaveGames/./slot.sav",
                    L"C:\\Game\\Saved\\SaveGames_MP\\slot.sav");
    expect_no_redirect(L"C:\\OtherGame\\Saved\\SaveGames\\..\\..\\Other\\slot.sav");
}

void test_redirect_direct_saved_files() {
    expect_redirect(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\Slot01.sav",
                    L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames_MP\\Slot01.sav");
    expect_redirect(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\Slot01.sav.tmp",
                    L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames_MP\\Slot01.sav.tmp");
    expect_redirect(L"C:/GAME/pukey_goddess_shot_trick/SAVED/Slot.SAV",
                    L"C:\\GAME\\pukey_goddess_shot_trick\\SAVED\\SaveGames_MP\\Slot.SAV");
    expect_no_redirect(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\Sub\\foo.sav");
    expect_no_redirect(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\settings.json");
    expect_no_redirect(L"C:\\Game\\Saved\\Slot01.sav");
}

void test_redirect_leaves_non_saves_untouched() {
    expect_no_redirect(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames_MP\\slot.sav");
    expect_no_redirect(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\SaveGames_MP");
    expect_no_redirect(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\pukey_mp.ini");
    expect_no_redirect(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\pukey_mp.log");
    expect_no_redirect(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\Logs\\pukey_mp.log");
    expect_no_redirect(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\Config\\Engine.ini");
    expect_no_redirect(L"C:\\Game\\Pukey_Goddess_Shot_Trick\\Saved\\Config\\slot.sav");
    expect_no_redirect(L"C:\\OtherGame\\SaveGames\\slot.sav");
    expect_no_redirect(L"C:\\Game\\Saved\\Other\\slot.sav");
    expect_no_redirect(L"");
    expect_no_redirect(L"\\");
    expect_no_redirect(L"Saved");

    std::wstring out = L"<untouched>";
    PGMP_ASSERT(!redirect_save_path(L"C:\\Game\\Saved\\SaveGames\\slot.sav", out, L""));
    PGMP_ASSERT(out == L"<untouched>");
}

void test_locallow_actual_game_saves() {
    const std::wstring_view game_sav =
        L"C:\\users\\steamuser\\AppData\\LocalLow\\AllianceArts\\PUKEY_GODDESS_SHOT_TRICK\\GameData.sav";
    const std::wstring_view sys_sav =
        L"C:\\users\\steamuser\\AppData\\LocalLow\\AllianceArts\\PUKEY_GODDESS_SHOT_TRICK\\SystemData.sav";
    expect_redirect(game_sav,
                    L"C:\\users\\steamuser\\AppData\\LocalLow\\AllianceArts\\PUKEY_GODDESS_SHOT_TRICK\\SaveGames_MP\\GameData.sav");
    expect_redirect(sys_sav,
                    L"C:\\users\\steamuser\\AppData\\LocalLow\\AllianceArts\\PUKEY_GODDESS_SHOT_TRICK\\SaveGames_MP\\SystemData.sav");
    expect_redirect(L"C:\\users\\steamuser\\AppData\\LocalLow\\AllianceArts\\PUKEY_GODDESS_SHOT_TRICK\\GameData.sav.tmp",
                    L"C:\\users\\steamuser\\AppData\\LocalLow\\AllianceArts\\PUKEY_GODDESS_SHOT_TRICK\\SaveGames_MP\\GameData.sav.tmp");
    expect_redirect(L"C:\\users\\steamuser\\AppData\\LocalLow\\AllianceArts\\PUKEY_GODDESS_SHOT_TRICK\\GAMEDATA.SAV",
                    L"C:\\users\\steamuser\\AppData\\LocalLow\\AllianceArts\\PUKEY_GODDESS_SHOT_TRICK\\SaveGames_MP\\GAMEDATA.SAV");
    expect_redirect(L"C:\\users\\steamuser\\AppData\\LocalLow\\AllianceArts\\PUKEY_GODDESS_SHOT_TRICK\\*.sav",
                    L"C:\\users\\steamuser\\AppData\\LocalLow\\AllianceArts\\PUKEY_GODDESS_SHOT_TRICK\\SaveGames_MP\\*.sav");
    expect_no_redirect(L"C:\\users\\steamuser\\AppData\\LocalLow\\AllianceArts\\PUKEY_GODDESS_SHOT_TRICK\\steam_autocloud.vdf");
    expect_no_redirect(L"C:\\users\\steamuser\\AppData\\LocalLow\\AllianceArts\\PUKEY_GODDESS_SHOT_TRICK\\SaveGames_MP\\GameData.sav");
    PGMP_ASSERT(blocks(game_sav, write_req()));
    PGMP_ASSERT(blocks(sys_sav, write_req()));
    PGMP_ASSERT(!blocks(game_sav, read_req()));
}

void test_parent_directory_of() {
    PGMP_ASSERT(parent_directory_of(L"C:\\Game\\Saved\\SaveGames_MP\\Slot01.sav") ==
                L"C:\\Game\\Saved\\SaveGames_MP");
    PGMP_ASSERT(parent_directory_of(L"C:\\Game\\Saved\\SaveGames_MP") ==
                L"C:\\Game\\Saved");
    PGMP_ASSERT(parent_directory_of(L"C:\\Game\\Saved\\SaveGames_MP\\") ==
                L"C:\\Game\\Saved");
    PGMP_ASSERT(parent_directory_of(L"C:/Game/SaveGames_MP/slot.sav") ==
                L"C:/Game/SaveGames_MP");
    PGMP_ASSERT(parent_directory_of(L"SaveGames_MP\\slot.sav") ==
                L"SaveGames_MP");
    PGMP_ASSERT(parent_directory_of(L"\\SaveGames_MP\\slot.sav") ==
                L"\\SaveGames_MP");
    PGMP_ASSERT(parent_directory_of(L"Slot01.sav").empty());
    PGMP_ASSERT(parent_directory_of(L"").empty());
}

} // namespace

void run_save_path_tests() {
    test_offline_always_allows();
    test_blocks_save_targets_with_mutation();
    test_allows_pure_read_and_unrelated_files();
    test_case_slashes_and_prefixes();
    test_dot_segment_normalization();
    test_empty_and_null_like_paths();
    test_redirect_savegames_targets();
    test_redirect_case_slashes_and_prefixes();
    test_redirect_dot_segments();
    test_redirect_direct_saved_files();
    test_redirect_leaves_non_saves_untouched();
    test_locallow_actual_game_saves();
    test_parent_directory_of();
    std::printf("[PASS] save path tests\n");
}
