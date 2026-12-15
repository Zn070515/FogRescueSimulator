// Minimal fake ffmpeg process for H264Pipe / exporter failure-path tests.
// Mode is selected by FOGRE_FAKE_FFMPEG_MODE:
//   ok         - consume stdin, write non-empty bytes to the output path
//   empty      - consume stdin, create an empty output file
//   exit-early - exit 1 immediately without consuming stdin (broken pipe)
//   hang       - sleep forever (parent must enforce its timeout)
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <thread>

int main(int argc, char** argv)
{
    std::string mode = "ok";
#ifdef _WIN32
    char* mode_env = nullptr;
    std::size_t mode_env_size = 0U;
    if (_dupenv_s(&mode_env, &mode_env_size, "FOGRE_FAKE_FFMPEG_MODE") == 0 &&
        mode_env != nullptr) {
        mode = mode_env;
        // fogre-lint: handled c-alloc: _dupenv_s buffer copied to std::string then freed
        std::free(mode_env);
    }
#else
    const char* mode_env = std::getenv("FOGRE_FAKE_FFMPEG_MODE");
    if (mode_env != nullptr) {
        mode = mode_env;
    }
#endif
    if (mode == "exit-early") {
        return 1;
    }
    if (mode == "hang") {
        while (true) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
        }
    }
    char buffer[65536];
    while (std::fread(buffer, 1U, sizeof(buffer), stdin) > 0U) {
    }
    if (argc < 2) {
        return 2;
    }
    std::ofstream out(argv[argc - 1], std::ios::binary | std::ios::trunc);
    if (!out) {
        return 2;
    }
    if (mode == "empty") {
        out.close();
        return out ? 0 : 2;
    }
    const char data[] = "fake-mp4-output";
    out.write(data, static_cast<std::streamsize>(sizeof(data) - 1U));
    out.close();
    return out ? 0 : 2;
}
