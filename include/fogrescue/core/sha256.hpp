#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace fogrescue::core {

/// Lowercase hexadecimal SHA-256 digest of a byte buffer.
auto sha256_hex(std::span<const std::uint8_t> bytes) -> std::string;

/// Convenience overload for text/string data (hashes raw bytes, not UTF-16).
auto sha256_hex(std::string_view text) -> std::string;

/// Computes SHA-256 of a file. Returns nullopt when the file cannot be opened.
auto sha256_file_hex(std::filesystem::path const& path) -> std::optional<std::string>;

}  // namespace fogrescue::core
