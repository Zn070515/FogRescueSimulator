#include "h264_pipe.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <deque>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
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
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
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

}  // namespace

struct H264Pipe::Impl
{
#ifdef _WIN32
    HANDLE write_handle = nullptr;
    HANDLE process_handle = nullptr;
    HANDLE thread_handle = nullptr;
#else
    int write_fd = -1;
    pid_t child_pid = -1;
    void (*previous_sigpipe)(int) = SIG_DFL;
    bool sigpipe_changed = false;
#endif
    std::mutex mutex;
    std::condition_variable cv;
    std::deque<std::vector<std::uint8_t>> queue;
    std::size_t queued_bytes = 0;
    std::chrono::milliseconds write_timeout{30000};
    std::thread writer_thread;
    bool active = false;
    bool writer_stopping = false;
    bool writer_abort = false;
    bool writer_finished = false;
    bool writer_io_failed = false;
    bool write_end_closed = false;

    static constexpr std::size_t kMaxQueuedFrames = 8U;
    static constexpr std::size_t kMaxQueuedBytes = 16U * 1024U * 1024U;

    void close_write_end()
    {
        if (write_end_closed) {
            return;
        }
        write_end_closed = true;
#ifdef _WIN32
        if (write_handle != nullptr) {
            CloseHandle(write_handle);
            write_handle = nullptr;
        }
#else
        if (write_fd >= 0) {
            (void)::close(write_fd);
            write_fd = -1;
        }
#endif
    }

    auto write_all(std::vector<std::uint8_t> const& chunk) -> bool
    {
#ifdef _WIN32
        std::size_t offset = 0U;
        while (offset < chunk.size()) {
            const DWORD piece =
                static_cast<DWORD>(std::min<std::size_t>(chunk.size() - offset, 1U << 20U));
            DWORD written = 0U;
            if (WriteFile(write_handle, chunk.data() + offset, piece, &written, nullptr) == 0 ||
                written == 0U) {
                return false;
            }
            offset += written;
        }
        return true;
#else
        if (write_fd < 0) {
            return false;
        }
        std::size_t offset = 0U;
        while (offset < chunk.size()) {
            const ssize_t written = ::write(write_fd, chunk.data() + offset, chunk.size() - offset);
            if (written > 0) {
                offset += static_cast<std::size_t>(written);
                continue;
            }
            if (written < 0 && errno == EINTR) {
                continue;
            }
            return false;
        }
        return true;
#endif
    }

    void writer_loop()
    {
        while (true) {
            std::vector<std::uint8_t> chunk;
            {
                std::unique_lock<std::mutex> lock(mutex);
                cv.wait(lock, [this] { return writer_abort || writer_stopping || !queue.empty(); });
                if (writer_abort) {
                    queue.clear();
                    queued_bytes = 0U;
                    close_write_end();
                    writer_finished = true;
                    cv.notify_all();
                    return;
                }
                if (queue.empty()) {
                    close_write_end();
                    writer_finished = true;
                    cv.notify_all();
                    return;
                }
                chunk = std::move(queue.front());
                queue.pop_front();
                queued_bytes -= chunk.size();
                cv.notify_all();
            }
            if (!write_all(chunk)) {
                std::lock_guard<std::mutex> lock(mutex);
                writer_io_failed = true;
                queue.clear();
                queued_bytes = 0U;
                close_write_end();
                writer_finished = true;
                cv.notify_all();
                return;
            }
        }
    }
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
                     double fps, int crf, std::filesystem::path const& output,
                     std::chrono::milliseconds write_timeout) -> H264Pipe
{
    require_quotable(output);
    const std::string fps_text = format_fps(fps);
    auto impl = std::make_unique<Impl>();
    impl->write_timeout = write_timeout;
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
    impl->write_handle = write_handle;
    impl->process_handle = process.hProcess;
    impl->thread_handle = process.hThread;
#else
    int pipe_fds[2] = {-1, -1};
    if (::pipe(pipe_fds) != 0) {
        throw std::runtime_error("failed to create ffmpeg stdin pipe");
    }
    const std::string size_text =
        std::to_string(padded_width) + "x" + std::to_string(padded_height);
    const std::string crf_text = std::to_string(crf);
    const std::string output_text = output.string();
    const std::string ffmpeg_text = ffmpeg.string();
    std::vector<std::string> arguments{
        ffmpeg_text, "-y",       "-hide_banner", "-loglevel", "error",      "-f",     "rawvideo",
        "-pix_fmt",  "rgb24",    "-s",           size_text,   "-r",         fps_text, "-i",
        "-",         "-an",      "-c:v",         "libx264",   "-preset",    "medium", "-crf",
        crf_text,    "-pix_fmt", "yuv420p",      "-movflags", "+faststart", "-f",     "mp4",
        output_text};
    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(pipe_fds[0]);
        ::close(pipe_fds[1]);
        throw std::runtime_error("failed to fork ffmpeg process");
    }
    if (pid == 0) {
        ::close(pipe_fds[1]);
        if (::dup2(pipe_fds[0], STDIN_FILENO) < 0) {
            ::_exit(126);
        }
        ::close(pipe_fds[0]);
        std::vector<char*> argv;
        argv.reserve(arguments.size() + 1U);
        for (auto& argument : arguments) {
            argv.push_back(argument.data());
        }
        argv.push_back(nullptr);
        ::execv(ffmpeg_text.c_str(), argv.data());
        ::_exit(127);
    }
    ::close(pipe_fds[0]);
    // Ignore SIGPIPE while the child pipe is alive: writes to an ffmpeg process
    // that exited early must fail the pipe instead of terminating the exporter.
    void (*previous_sigpipe)(int) = std::signal(SIGPIPE, SIG_IGN);
    bool sigpipe_changed = previous_sigpipe != SIG_ERR;
    if (!sigpipe_changed) {
        previous_sigpipe = SIG_DFL;
    }
    impl->write_fd = pipe_fds[1];
    impl->child_pid = pid;
    impl->previous_sigpipe = previous_sigpipe;
    impl->sigpipe_changed = sigpipe_changed;
#endif
    impl->active = true;
    Impl* const raw_impl = impl.get();
    impl->writer_thread = std::thread([raw_impl] { raw_impl->writer_loop(); });
    H264Pipe pipe;
    pipe.impl_ = std::move(impl);
    return pipe;
}

auto H264Pipe::write(std::span<const std::uint8_t> bytes) -> bool
{
    if (!impl_ || !impl_->active) {
        return false;
    }
    std::unique_lock<std::mutex> lock(impl_->mutex);
    const auto deadline = std::chrono::steady_clock::now() + impl_->write_timeout;
    auto has_space = [&] {
        if (impl_->queue.empty()) {
            return true;
        }
        return impl_->queue.size() < Impl::kMaxQueuedFrames &&
               impl_->queued_bytes + bytes.size() <= Impl::kMaxQueuedBytes;
    };
    while (impl_->active && !impl_->writer_io_failed && !impl_->writer_abort && !has_space()) {
        if (impl_->cv.wait_until(lock, deadline) == std::cv_status::timeout) {
            return false;
        }
    }
    if (!impl_->active || impl_->writer_io_failed || impl_->writer_abort) {
        return false;
    }
    if (bytes.empty()) {
        return true;
    }
    impl_->queue.emplace_back(bytes.begin(), bytes.end());
    impl_->queued_bytes += bytes.size();
    impl_->cv.notify_all();
    return true;
}

auto H264Pipe::finish(std::chrono::milliseconds timeout) -> int
{
    if (!impl_ || !impl_->active) {
        return 0;
    }
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->active = false;
        impl_->writer_stopping = true;
        impl_->cv.notify_all();
    }

    int exit_code = 1;
    bool timed_out = false;
#ifdef _WIN32
    const DWORD wait_ms =
        timeout.count() > 0
            ? static_cast<DWORD>(std::min<std::int64_t>(timeout.count(), 0x7FFFFFFFLL))
            : 0U;
    DWORD wait_result = WaitForSingleObject(impl_->process_handle, wait_ms);
    if (wait_result == WAIT_TIMEOUT) {
        timed_out = true;
        (void)TerminateProcess(impl_->process_handle, 124U);
        (void)WaitForSingleObject(impl_->process_handle, 5000U);
        exit_code = 124;
    } else if (wait_result == WAIT_OBJECT_0) {
        DWORD code = 1U;
        if (GetExitCodeProcess(impl_->process_handle, &code) != 0) {
            exit_code = static_cast<int>(code);
        }
    }
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->writer_abort = true;
        impl_->cv.notify_all();
    }
    if (impl_->writer_thread.joinable()) {
        impl_->writer_thread.join();
    }
    impl_->close_write_end();
    if (impl_->process_handle != nullptr) {
        CloseHandle(impl_->process_handle);
        impl_->process_handle = nullptr;
    }
    if (impl_->thread_handle != nullptr) {
        CloseHandle(impl_->thread_handle);
        impl_->thread_handle = nullptr;
    }
#else
    if (impl_->child_pid > 0) {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        int status = 0;
        while (true) {
            const pid_t waited = ::waitpid(impl_->child_pid, &status, WNOHANG);
            if (waited == impl_->child_pid) {
                if (WIFEXITED(status)) {
                    exit_code = WEXITSTATUS(status);
                } else if (WIFSIGNALED(status)) {
                    exit_code = 128 + WTERMSIG(status);
                }
                break;
            }
            if (waited < 0 && errno != EINTR) {
                exit_code = 1;
                break;
            }
            if (std::chrono::steady_clock::now() >= deadline) {
                timed_out = true;
                (void)::kill(impl_->child_pid, SIGKILL);
                (void)::waitpid(impl_->child_pid, &status, 0);
                exit_code = 124;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        impl_->child_pid = -1;
    } else {
        exit_code = 0;
    }
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->writer_abort = true;
        impl_->cv.notify_all();
    }
    if (impl_->writer_thread.joinable()) {
        impl_->writer_thread.join();
    }
    impl_->close_write_end();
    if (impl_->sigpipe_changed) {
        (void)std::signal(SIGPIPE, impl_->previous_sigpipe);
        impl_->sigpipe_changed = false;
    }
#endif
    (void)timed_out;
    return exit_code;
}

}  // namespace fogrescue::video_export
