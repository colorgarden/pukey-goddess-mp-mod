#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <functional>
#include <ostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

namespace pgmp_test {

class AssertionFailure : public std::exception {
public:
    explicit AssertionFailure(std::string message) : message_(std::move(message)) {}

    const char* what() const noexcept override { return message_.c_str(); }

private:
    std::string message_;
};

[[noreturn]] inline void fail_assertion(const char* file, int line, const std::string& message) {
    std::ostringstream oss;
    oss << file << ':' << line << ": " << message;
    throw AssertionFailure(oss.str());
}

namespace detail {

template <typename T, typename = void>
struct is_streamable : std::false_type {};

template <typename T>
struct is_streamable<T, std::void_t<decltype(std::declval<std::ostream&>() << std::declval<const T&>())>>
    : std::true_type {};

template <typename T>
std::string value_to_string(const T& value) {
    using Decayed = std::decay_t<T>;
    if constexpr (std::is_same_v<Decayed, bool>) {
        return value ? "true" : "false";
    } else if constexpr (std::is_pointer_v<Decayed>) {
        using Pointee = std::remove_cv_t<std::remove_pointer_t<Decayed>>;
        if constexpr (std::is_same_v<Pointee, char>) {
            const char* text = value;
            if (text == nullptr) return "nullptr";
            return std::string("\"") + text + "\"";
        } else {
            std::ostringstream oss;
            oss << static_cast<const void*>(value);
            return oss.str();
        }
    } else if constexpr (std::is_enum_v<Decayed>) {
        return std::to_string(static_cast<long long>(value));
    } else if constexpr (is_streamable<Decayed>::value) {
        std::ostringstream oss;
        oss << value;
        return oss.str();
    } else {
        return "<unprintable>";
    }
}

template <typename Actual, typename Expected>
bool values_equal(const Actual& actual, const Expected& expected) {
    using ActualDecayed = std::decay_t<Actual>;
    using ExpectedDecayed = std::decay_t<Expected>;
    if constexpr (std::is_pointer_v<ActualDecayed> && std::is_pointer_v<ExpectedDecayed>) {
        using ActualPointee = std::remove_cv_t<std::remove_pointer_t<ActualDecayed>>;
        using ExpectedPointee = std::remove_cv_t<std::remove_pointer_t<ExpectedDecayed>>;
        if constexpr (std::is_same_v<ActualPointee, char> && std::is_same_v<ExpectedPointee, char>) {
            const char* actual_str = actual;
            const char* expected_str = expected;
            if (actual_str == nullptr || expected_str == nullptr) {
                return actual_str == expected_str;
            }
            return std::strcmp(actual_str, expected_str) == 0;
        } else {
            return actual == expected;
        }
    } else {
        return std::equal_to<>{}(actual, expected);
    }
}

template <typename Actual, typename Expected>
void check_eq(const Actual& actual,
              const Expected& expected,
              const char* actual_expr,
              const char* expected_expr,
              const char* file,
              int line) {
    if (!values_equal(actual, expected)) {
        std::ostringstream oss;
        oss << "PGMP_ASSERT_EQ(" << actual_expr << ", " << expected_expr << ") failed: actual="
            << value_to_string(actual) << ", expected=" << value_to_string(expected);
        fail_assertion(file, line, oss.str());
    }
}

} // namespace detail

inline std::filesystem::path temp_root_dir() {
    for (const char* name : {"TMPDIR", "TEMP", "TMP"}) {
        const char* value = std::getenv(name);
        if (value != nullptr && *value != '\0') {
            return std::filesystem::path(value);
        }
    }
    std::error_code ec;
    std::filesystem::path fallback = std::filesystem::temp_directory_path(ec);
    if (!ec && !fallback.empty()) {
        return fallback;
    }
    return std::filesystem::current_path(ec);
}

class TempDir {
public:
    explicit TempDir(const std::string& prefix = "pgmp_test") {
        static std::atomic<uint64_t> counter{0};
        const auto stamp = static_cast<uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        const uint64_t seq = counter.fetch_add(1, std::memory_order_relaxed);
        const std::filesystem::path root = temp_root_dir();

        for (uint64_t attempt = 0; attempt < 100; ++attempt) {
            std::ostringstream name;
            name << prefix << '_' << stamp << '_' << seq << '_' << attempt;
            std::filesystem::path candidate = root / name.str();
            std::error_code ec;
            if (std::filesystem::create_directories(candidate, ec) && !ec) {
                path_ = std::move(candidate);
                created_ = true;
                return;
            }
        }
        throw std::runtime_error("TempDir: unable to create a unique directory under " + root.string());
    }

    ~TempDir() {
        if (created_) {
            std::error_code ec;
            std::filesystem::remove_all(path_, ec);
        }
    }

    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    TempDir(TempDir&& other) noexcept : path_(std::move(other.path_)), created_(other.created_) {
        other.created_ = false;
    }

    TempDir& operator=(TempDir&& other) noexcept {
        if (this != &other) {
            if (created_) {
                std::error_code ec;
                std::filesystem::remove_all(path_, ec);
            }
            path_ = std::move(other.path_);
            created_ = other.created_;
            other.created_ = false;
        }
        return *this;
    }

    const std::filesystem::path& path() const noexcept { return path_; }
    std::string string() const { return path_.string(); }
    std::filesystem::path file(const std::string& name) const { return path_ / name; }

private:
    std::filesystem::path path_;
    bool created_ = false;
};

} // namespace pgmp_test

#define PGMP_ASSERT(cond)                                                                      \
    do {                                                                                       \
        if (!(cond)) {                                                                         \
            ::pgmp_test::fail_assertion(__FILE__, __LINE__,                                    \
                                        std::string("PGMP_ASSERT(" #cond ") failed"));         \
        }                                                                                      \
    } while (0)

#define PGMP_ASSERT_EQ(actual, expected)                                                       \
    ::pgmp_test::detail::check_eq((actual), (expected), #actual, #expected, __FILE__, __LINE__)
