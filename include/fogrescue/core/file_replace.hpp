#pragma once

#include <filesystem>
#include <system_error>

namespace fogrescue::core {

/// Atomically replaces `target_path` with the already-written `temp_path`
/// (FRS-43). The existing target is never deleted before the replacement is
/// ready; on failure it is preserved (or restored from a temporary backup on
/// platforms where rename cannot overwrite in place). Returns false and sets
/// `error` when replacement could not be completed.
auto replace_file_safely(std::filesystem::path const& temp_path,
                         std::filesystem::path const& target_path, std::error_code& error) -> bool;

}  // namespace fogrescue::core
