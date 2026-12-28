#include "save_path.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace pgmp {
namespace {

constexpr uint32_t kGenericWrite = 0x40000000u;
constexpr uint32_t kGenericAll = 0x10000000u;
constexpr uint32_t kFileWriteData = 0x00000002u;
constexpr uint32_t kFileAppendData = 0x00000004u;
constexpr uint32_t kDeleteAccess = 0x00010000u;

constexpr uint32_t kCreateNew = 1u;
constexpr uint32_t kCreateAlways = 2u;
constexpr uint32_t kTruncateExisting = 5u;

constexpr uint32_t kFileFlagDeleteOnClose = 0x04000000u;

bool is_ascii_upper(wchar_t c) noexcept {
    return c >= L'A' && c <= L'Z';
}

wchar_t to_ascii_lower(wchar_t c) noexcept {
    return is_ascii_upper(c) ? static_cast<wchar_t>(c + (L'a' - L'A')) : c;
}

bool is_separator(wchar_t c) noexcept {
    return c == L'\\' || c == L'/';
}

bool starts_with_prefix(const std::wstring& s, const wchar_t* prefix, size_t len) noexcept {
    if (s.size() < len) return false;
    for (size_t i = 0; i < len; ++i) {
        if (s[i] != prefix[i]) return false;
    }
    return true;
}

std::vector<std::wstring> normalize_segments(std::wstring_view path) {
    std::wstring lower;
    lower.reserve(path.size());
    for (wchar_t c : path) {
        lower.push_back(c == L'/' ? L'\\' : to_ascii_lower(c));
    }

    for (;;) {
        if (starts_with_prefix(lower, L"\\\\?\\", 4) ||
            starts_with_prefix(lower, L"\\??\\", 4) ||
            starts_with_prefix(lower, L"\\\\.\\", 4)) {
            lower.erase(0, 4);
            continue;
        }
        break;
    }

    std::vector<std::wstring> stack;
    size_t pos = 0;
    while (pos < lower.size()) {
        while (pos < lower.size() && lower[pos] == L'\\') ++pos;
        if (pos >= lower.size()) break;
        size_t end = pos;
        while (end < lower.size() && lower[end] != L'\\') ++end;
        std::wstring segment = lower.substr(pos, end - pos);
        pos = end;

        if (segment == L".") continue;
        if (segment == L"..") {
            if (!stack.empty() && stack.back() != L"..") {
                stack.pop_back();
            } else {
                stack.push_back(std::move(segment));
            }
            continue;
        }
        stack.push_back(std::move(segment));
    }
    return stack;
}

bool ends_with_sav(const std::vector<std::wstring>& segments) noexcept {
    if (segments.empty()) return false;
    const std::wstring& name = segments.back();
    constexpr size_t kSavLen = 4;
    if (name.size() < kSavLen) return false;
    const size_t off = name.size() - kSavLen;
    return name[off] == L'.' && name[off + 1] == L's' &&
           name[off + 2] == L'a' && name[off + 3] == L'v';
}

bool contains_segment_pair(const std::vector<std::wstring>& segments,
                           const wchar_t* first,
                           const wchar_t* second) {
    if (segments.size() < 2) return false;
    for (size_t i = 0; i + 1 < segments.size(); ++i) {
        if (segments[i] == first && segments[i + 1] == second) {
            return true;
        }
    }
    return false;
}

bool is_save_target(const std::vector<std::wstring>& segments) {
    if (segments.empty()) return false;
    const std::wstring& name = segments.back();
    const bool is_tmp_sav = [&]() {
        constexpr wchar_t suffix[] = L".sav.tmp";
        if (name.size() < 8) return false;
        const size_t off = name.size() - 8;
        for (size_t i = 0; i < 8; ++i) {
            if (name[off + i] != suffix[i]) return false;
        }
        return true;
    }();
    if (!ends_with_sav(segments) && !is_tmp_sav) return false;
    if (contains_segment_pair(segments, L"saved", L"savegames")) return true;
    if (contains_segment_pair(segments, L"pukey_goddess_shot_trick", L"saved")) return true;
    return contains_segment_pair(segments, L"alliancearts", L"pukey_goddess_shot_trick");
}

bool is_mutating_request(const CreateFileRequest& req) noexcept {
    if ((req.desired_access & (kGenericWrite | kGenericAll | kFileWriteData |
                               kFileAppendData | kDeleteAccess)) != 0) {
        return true;
    }
    if (req.creation_disposition == kCreateNew ||
        req.creation_disposition == kCreateAlways ||
        req.creation_disposition == kTruncateExisting) {
        return true;
    }
    return (req.flags_and_attributes & kFileFlagDeleteOnClose) != 0;
}

bool segment_equals(std::wstring_view segment, std::wstring_view lower_expected) noexcept {
    if (segment.size() != lower_expected.size()) return false;
    for (size_t i = 0; i < segment.size(); ++i) {
        if (to_ascii_lower(segment[i]) != lower_expected[i]) return false;
    }
    return true;
}

bool ends_with_ci(std::wstring_view value, std::wstring_view lower_suffix) noexcept {
    if (value.size() < lower_suffix.size()) return false;
    const size_t offset = value.size() - lower_suffix.size();
    for (size_t i = 0; i < lower_suffix.size(); ++i) {
        if (to_ascii_lower(value[offset + i]) != lower_suffix[i]) return false;
    }
    return true;
}

bool is_sav_or_tmp_name(std::wstring_view name) noexcept {
    return ends_with_ci(name, L".sav.tmp") || ends_with_ci(name, L".sav");
}

bool is_drive_segment(const std::wstring& segment) noexcept {
    if (segment.size() != 2 || segment[1] != L':') return false;
    const wchar_t c = segment[0];
    return (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z');
}

bool matches_prefix(std::wstring_view value, std::wstring_view canonical_prefix) noexcept {
    if (value.size() < canonical_prefix.size()) return false;
    for (size_t i = 0; i < canonical_prefix.size(); ++i) {
        wchar_t c = value[i];
        if (c == L'/') c = L'\\';
        if (c != canonical_prefix[i]) return false;
    }
    return true;
}

struct SplitPath {
    std::wstring prefix;
    std::vector<std::wstring> segments;
};

SplitPath split_path_preserve_case(std::wstring_view path) {
    SplitPath out;
    std::wstring_view rest = path;
    while (rest.size() >= 4) {
        std::wstring_view canonical;
        if (matches_prefix(rest, L"\\\\?\\")) {
            canonical = L"\\\\?\\";
        } else if (matches_prefix(rest, L"\\??\\")) {
            canonical = L"\\??\\";
        } else if (matches_prefix(rest, L"\\\\.\\")) {
            canonical = L"\\\\.\\";
        } else {
            break;
        }
        if (out.prefix.empty()) out.prefix.assign(canonical);
        rest.remove_prefix(4);
    }

    size_t pos = 0;
    while (pos < rest.size()) {
        while (pos < rest.size() && is_separator(rest[pos])) ++pos;
        if (pos >= rest.size()) break;
        size_t end = pos;
        while (end < rest.size() && !is_separator(rest[end])) ++end;
        std::wstring segment(rest.substr(pos, end - pos));
        pos = end;

        if (segment == L".") continue;
        if (segment == L"..") {
            if (!out.segments.empty() && out.segments.back() != L".." &&
                !is_drive_segment(out.segments.back())) {
                out.segments.pop_back();
            } else {
                out.segments.push_back(std::move(segment));
            }
            continue;
        }
        out.segments.push_back(std::move(segment));
    }
    return out;
}

bool find_saved_savegames(const std::vector<std::wstring>& segments, size_t& savegames_idx) {
    if (segments.size() < 2) return false;
    for (size_t i = 0; i + 1 < segments.size(); ++i) {
        if (segment_equals(segments[i], L"saved") &&
            segment_equals(segments[i + 1], L"savegames")) {
            savegames_idx = i + 1;
            return true;
        }
    }
    return false;
}

bool find_direct_saved_save_file(const std::vector<std::wstring>& segments, size_t& insert_idx) {
    if (segments.size() < 3) return false;
    for (size_t i = 0; i + 2 < segments.size(); ++i) {
        if (!segment_equals(segments[i], L"pukey_goddess_shot_trick")) continue;
        if (!segment_equals(segments[i + 1], L"saved")) continue;
        const size_t file_idx = i + 2;
        if (file_idx + 1 != segments.size()) continue;
        if (!is_sav_or_tmp_name(segments[file_idx])) continue;
        insert_idx = file_idx;
        return true;
    }
    return false;
}

bool find_locallow_save_file(const std::vector<std::wstring>& segments,
                             std::wstring_view mp_folder,
                             size_t& insert_idx) {
    if (segments.size() < 3) return false;
    const std::wstring& name = segments.back();
    const bool ends_sav = ends_with_sav(segments);
    bool ends_tmp = false;
    if (!ends_sav && name.size() >= 8) {
        constexpr wchar_t suffix[] = L".sav.tmp";
        const size_t off = name.size() - 8;
        ends_tmp = true;
        for (size_t i = 0; i < 8; ++i) {
            if (name[off + i] != suffix[i]) { ends_tmp = false; break; }
        }
    }
    if (!ends_sav && !ends_tmp) return false;
    std::wstring lower_folder;
    lower_folder.reserve(mp_folder.size());
    for (wchar_t c : mp_folder) lower_folder.push_back(to_ascii_lower(c));
    for (size_t i = 0; i + 2 < segments.size(); ++i) {
        if (!segment_equals(segments[i], L"alliancearts")) continue;
        if (!segment_equals(segments[i + 1], L"pukey_goddess_shot_trick")) continue;
        if (segment_equals(segments[i + 2], lower_folder)) return false;
        if (segment_equals(segments[i + 2], L"saved") ||
            segment_equals(segments[i + 2], L"savegames")) return false;
        insert_idx = i + 2;
        return true;
    }
    return false;
}

std::wstring join_segments(const std::wstring& prefix, const std::vector<std::wstring>& segments) {
    size_t total = prefix.size();
    for (const std::wstring& segment : segments) total += segment.size() + 1;
    std::wstring out;
    out.reserve(total);
    out += prefix;
    for (size_t i = 0; i < segments.size(); ++i) {
        if (i > 0) out.push_back(L'\\');
        out += segments[i];
    }
    return out;
}

} // namespace

bool should_block_save_path(std::wstring_view path, const CreateFileRequest& req, bool mp_active) noexcept {
    if (!mp_active) return false;
    if (path.empty()) return false;
    try {
        const std::vector<std::wstring> segments = normalize_segments(path);
        return is_save_target(segments) && is_mutating_request(req);
    } catch (...) {
        return false;
    }
}

bool redirect_save_path(std::wstring_view path, std::wstring& out_redirected,
                        std::wstring_view mp_folder) noexcept {
    if (path.empty() || mp_folder.empty()) return false;
    try {
        SplitPath parsed = split_path_preserve_case(path);
        if (parsed.segments.empty()) return false;

        size_t savegames_idx = 0;
        if (find_saved_savegames(parsed.segments, savegames_idx)) {
            parsed.segments[savegames_idx] = std::wstring(mp_folder);
            out_redirected = join_segments(parsed.prefix, parsed.segments);
            return true;
        }

        size_t insert_idx = 0;
        if (find_direct_saved_save_file(parsed.segments, insert_idx) ||
            find_locallow_save_file(parsed.segments, mp_folder, insert_idx)) {
            parsed.segments.insert(
                parsed.segments.begin() + static_cast<std::ptrdiff_t>(insert_idx),
                std::wstring(mp_folder));
            out_redirected = join_segments(parsed.prefix, parsed.segments);
            return true;
        }
        return false;
    } catch (...) {
        return false;
    }
}

std::wstring parent_directory_of(std::wstring_view path) {
    size_t end = path.size();
    while (end > 1 && is_separator(path[end - 1])) --end;
    if (end == 0) return {};

    size_t pos = end;
    while (pos > 0 && !is_separator(path[pos - 1])) --pos;
    if (pos == 0) return {};

    size_t parent_end = pos - 1;
    while (parent_end > 0 && is_separator(path[parent_end - 1])) --parent_end;
    if (parent_end == 0) return std::wstring(1, path[0]);
    return std::wstring(path.substr(0, parent_end));
}

} // namespace pgmp
