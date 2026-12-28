#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace pgmp {

enum class SaveIsolationMode : uint8_t {
    Block = 0,
    Redirect = 1,
};

struct CreateFileRequest {
    uint32_t desired_access = 0;
    uint32_t creation_disposition = 0;
    uint32_t flags_and_attributes = 0;
};

bool should_block_save_path(std::wstring_view path, const CreateFileRequest& req, bool mp_active) noexcept;

bool redirect_save_path(std::wstring_view path, std::wstring& out_redirected,
                        std::wstring_view mp_folder = L"SaveGames_MP") noexcept;

std::wstring parent_directory_of(std::wstring_view path);

} // namespace pgmp
