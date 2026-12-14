// W0 build-chain smoke test.
// Verifies that the CMake / Ninja / MSVC (or other C++20) toolchain can
// configure, compile, link and run a test binary. It is NOT a simulator
// acceptance test; see docs/08_DELIVERY_AND_TESTS.md for the acceptance matrix.
#include <cstdio>
#include <string_view>

#include "fogrescue/core/version.hpp"

#ifndef FOGRE_TEST_EXPECTED_VERSION
#error "FOGRE_TEST_EXPECTED_VERSION must be defined by the build system"
#endif

int main()
{
    constexpr std::string_view kExpected = FOGRE_TEST_EXPECTED_VERSION;
    const std::string_view actual = fogrescue::core::version();

    if (actual != kExpected) {
        std::fprintf(stderr, "version() mismatch: expected '%.*s', got '%.*s'\n",
                     static_cast<int>(kExpected.size()), kExpected.data(),
                     static_cast<int>(actual.size()), actual.data());
        return 1;
    }

    std::printf("FogRescueSimulator core smoke test OK (version %.*s)\n",
                static_cast<int>(actual.size()), actual.data());
    return 0;
}
