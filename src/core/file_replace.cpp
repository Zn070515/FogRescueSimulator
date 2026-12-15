#include "fogrescue/core/file_replace.hpp"

#include <system_error>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace fogrescue::core {

auto replace_file_safely(std::filesystem::path const& temp_path,
                         std::filesystem::path const& target_path, std::error_code& error) -> bool
{
    error.clear();
    std::error_code status_error;
    const auto target_status = std::filesystem::status(target_path, status_error);
    if (!status_error && std::filesystem::is_directory(target_status)) {
        error = std::make_error_code(std::errc::is_a_directory);
        return false;
    }
    status_error.clear();
    const auto temp_status = std::filesystem::status(temp_path, status_error);
    if (!status_error && std::filesystem::is_directory(temp_status)) {
        error = std::make_error_code(std::errc::is_a_directory);
        return false;
    }
#ifdef _WIN32
    const std::wstring temp_text = temp_path.wstring();
    const std::wstring target_text = target_path.wstring();
    if (MoveFileExW(temp_text.c_str(), target_text.c_str(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0) {
        return true;
    }
    const DWORD replace_error = GetLastError();
    // Fallback for filesystems that reject direct replacement: preserve the
    // original by moving it to a backup and restore it if the second move fails.
    std::error_code exists_error;
    const bool target_exists = std::filesystem::exists(target_path, exists_error);
    if (exists_error) {
        error = exists_error;
        return false;
    }
    std::filesystem::path backup_path = target_path;
    backup_path += ".replace.bak";
    std::error_code ignored;
    std::filesystem::remove(backup_path, ignored);
    if (target_exists) {
        std::error_code backup_error;
        std::filesystem::rename(target_path, backup_path, backup_error);
        if (backup_error) {
            error = backup_error;
            return false;
        }
    }
    if (MoveFileExW(temp_text.c_str(), target_text.c_str(), MOVEFILE_WRITE_THROUGH) != 0) {
        std::filesystem::remove(backup_path, ignored);
        return true;
    }
    const DWORD move_error = GetLastError();
    if (target_exists) {
        // Restore original target; never delete the only copy of the old file.
        if (MoveFileExW(backup_path.wstring().c_str(), target_text.c_str(),
                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0) {
            error = std::error_code(static_cast<int>(move_error), std::system_category());
        } else {
            std::error_code restore_error;
            std::filesystem::rename(backup_path, target_path, restore_error);
            if (restore_error) {
                error = restore_error;
            } else {
                error = std::error_code(static_cast<int>(replace_error), std::system_category());
            }
        }
    } else {
        error = std::error_code(static_cast<int>(move_error), std::system_category());
    }
    return false;
#else
    std::filesystem::rename(temp_path, target_path, error);
    if (error) {
        return false;
    }
    return true;
#endif
}

}  // namespace fogrescue::core
