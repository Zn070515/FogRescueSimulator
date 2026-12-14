#pragma once

#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <memory>

namespace fogrescue::test {

/// Cross-platform environment-variable lookup for optional test resources.
/// Returns an empty path when the variable is unset or empty.
inline auto env_path(char const* name) -> std::filesystem::path
{
#ifdef _MSC_VER
    char* value = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&value, &length, name) == 0 && value != nullptr) {
        std::unique_ptr<char, decltype(&std::free)> guard(value, &std::free);
        if (length > 1) {
            return std::filesystem::path(value);
        }
    }
    return {};
#else
    if (const char* value = std::getenv(name)) {  // fogre-lint: allow getenv
        if (value[0] != '\0') {
            return std::filesystem::path(value);
        }
    }
    return {};
#endif
}

}  // namespace fogrescue::test
