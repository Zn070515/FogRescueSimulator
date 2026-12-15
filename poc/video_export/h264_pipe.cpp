#include "h264_pipe.hpp"

#include <algorithm>
#include <cstdio>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/wait.h>
#endif

namespace fogrescue::video_export {
namespace {

auto format_fps(double fps) -> std::string
{
    std::ostringstream stream;
    stream << std::fixed << std::setprecision(3) << fps;
    std::string value = stream.str();
    while (value.size() > 2U && value.back() == '0') {
        value.pop_back();
    }
    if (!value.empty() && value.back() == '.') {
        value.pop_back();
    }
    return value;
}

void require_quotable(std::filesystem::path const& path)
{
    const std::string text = path.string();
    if (text.find('"') != std::string::npos) {
        throw std::invalid_argument("path contains unsupported quote character: " + text);
    }
}

#ifndef _WIN32
auto quote_posix(std::string const& value) -> std::string
{
    std::string escaped;
    escaped.reserve(value.size() + 2U);
    escaped.push_back('\'');
    for (char ch : value) {
        if (ch == '\'') {
            escaped += "'\\''";
        } else {
            escaped.push_back(ch);
        }
    }
    escaped.push_back('\'');
    return escaped;
}
#endif

}  // namespace

struct H264Pipe::Impl
{
#ifdef _WIN32
    HANDLE write_handle = nullptr;
    HANDLE process_handle = nullptr;
    HANDLE thread_handle = nullptr;
#else
    std::FILE* file = nullptr;
#endif
    bool active = false;
};

H264Pipe::H264Pipe() = default;

H264Pipe::~H264Pipe()
{
    if (impl_ && impl_->active) {
        (void)finish();
    }
}

H264Pipe::H264Pipe(H264Pipe&& other) noexcept : impl_(std::move(other.impl_)) {}

auto H264Pipe::operator=(H264Pipe&& other) noexcept -> H264Pipe&
{
    if (this != &other) {
        if (impl_ && impl_->active) {
            (void)finish();
        }
        impl_ = std::move(other.impl_);
    }
    return *this;
}

auto H264Pipe::start(std::filesystem::path const& ffmpeg, int padded_width, int padded_height,
                     double fps, int crf, std::filesystem::path const& output) -> H264Pipe
{
    require_quotable(output);
    const std::string fps_text = format_fps(fps);
#ifdef _WIN32
    SECURITY_ATTRIBUTES security{};
    security.nLength = sizeof(security);
    security.bInheritHandle = TRUE;
    HANDLE read_handle = nullptr;
    HANDLE write_handle = nullptr;
    if (CreatePipe(&read_handle, &write_handle, &security, 0) == 0) {
        throw std::runtime_error("failed to create ffmpeg stdin pipe");
    }
    if (SetHandleInformation(write_handle, HANDLE_FLAG_INHERIT, 0) == 0) {
        CloseHandle(read_handle);
        CloseHandle(write_handle);
        throw std::runtime_error("failed to configure ffmpeg stdin pipe");
    }
    std::wstring command_line;
    command_line += L"-y -hide_banner -loglevel error -f rawvideo -pix_fmt rgb24 -s ";
    command_line += std::to_wstring(padded_width);
    command_line += L"x";
    command_line += std::to_wstring(padded_height);
    command_line += L" -r ";
    command_line += std::wstring(fps_text.begin(), fps_text.end());
    command_line += L" -i - -an -c:v libx264 -preset medium -crf ";
    command_line += std::to_wstring(crf);
    command_line += L" -pix_fmt yuv420p -movflags +faststart -f mp4 \"";
    command_line += output.wstring();
    command_line += L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    startup.hStdInput = read_handle;
    startup.hStdOutput = GetStdHandle(STD_ERROR_HANDLE);
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION process{};
    const std::wstring ffmpeg_text = ffmpeg.wstring();
    std::vector<wchar_t> mutable_command(command_line.begin(), command_line.end());
    mutable_command.push_back(L'\0');
    const BOOL started = CreateProcessW(ffmpeg_text.c_str(), mutable_command.data(), nullptr,
                                        nullptr, TRUE, 0, nullptr, nullptr, &startup, &process);
    CloseHandle(read_handle);
    if (started == 0) {
        CloseHandle(write_handle);
        throw std::runtime_error("failed to start ffmpeg (CreateProcess error " +
                                 std::to_string(GetLastError()) + ")");
    }
    H264Pipe pipe;
    pipe.impl_ = std::make_unique<Impl>();
    pipe.impl_->write_handle = write_handle;
    pipe.impl_->process_handle = process.hProcess;
    pipe.impl_->thread_handle = process.hThread;
    pipe.impl_->active = true;
    return pipe;
#else
    std::string command = quote_posix(ffmpeg.string());
    command += " -y -hide_banner -loglevel error -f rawvideo -pix_fmt rgb24 -s ";
    command += std::to_string(padded_width) + "x" + std::to_string(padded_height);
    command += " -r " + fps_text;
    command += " -i - -an -c:v libx264 -preset medium -crf " + std::to_string(crf);
    command += " -pix_fmt yuv420p -movflags +faststart -f mp4 ";
    command += quote_posix(output.string());
    std::FILE* file = popen(command.c_str(), "w");
    if (file == nullptr) {
        throw std::runtime_error("failed to start ffmpeg");
    }
    H264Pipe pipe;
    pipe.impl_ = std::make_unique<Impl>();
    pipe.impl_->file = file;
    pipe.impl_->active = true;
    return pipe;
#endif
}

auto H264Pipe::write(std::span<const std::uint8_t> bytes) -> bool
{
    if (!impl_ || !impl_->active) {
        return false;
    }
#ifdef _WIN32
    std::size_t offset = 0U;
    while (offset < bytes.size()) {
        const DWORD chunk =
            static_cast<DWORD>(std::min<std::size_t>(bytes.size() - offset, 1U << 20U));
        DWORD written = 0U;
        if (WriteFile(impl_->write_handle, bytes.data() + offset, chunk, &written, nullptr) == 0 ||
            written == 0U) {
            return false;
        }
        offset += written;
    }
    return true;
#else
    if (bytes.empty()) {
        return true;
    }
    return std::fwrite(bytes.data(), 1U, bytes.size(), impl_->file) == bytes.size();
#endif
}

auto H264Pipe::finish() -> int
{
    if (!impl_ || !impl_->active) {
        return 0;
    }
#ifdef _WIN32
    impl_->active = false;
    CloseHandle(impl_->write_handle);
    impl_->write_handle = nullptr;
    WaitForSingleObject(impl_->process_handle, INFINITE);
    DWORD exit_code = 1U;
    GetExitCodeProcess(impl_->process_handle, &exit_code);
    CloseHandle(impl_->process_handle);
    CloseHandle(impl_->thread_handle);
    impl_->process_handle = nullptr;
    impl_->thread_handle = nullptr;
    return static_cast<int>(exit_code);
#else
    impl_->active = false;
    const int status = pclose(impl_->file);
    impl_->file = nullptr;
    if (status == -1) {
        return 1;
    }
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    return 1;
#endif
}

}  // namespace fogrescue::video_export
