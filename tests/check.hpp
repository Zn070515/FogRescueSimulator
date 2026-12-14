// Minimal dependency-free test helpers shared by the CTest executables.
#pragma once

#include <cmath>
#include <cstdio>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#ifdef _MSC_VER
#include <cstdlib>
#endif

namespace fogrescue::test::detail {

// Test executables run under CTest; never block automation with OS crash/abort dialogs.
struct CrashDialogSuppressor
{
    CrashDialogSuppressor() noexcept
    {
#if defined(_WIN32)
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
#endif
#ifdef _MSC_VER
        _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
        _set_error_mode(_OUT_TO_STDERR);
#endif
    }
};

inline CrashDialogSuppressor crash_dialog_suppressor{};

}  // namespace fogrescue::test::detail

namespace fogrescue::test {

inline int failures = 0;
inline int checks = 0;

inline int summary(char const* name)
{
    if (failures == 0) {
        std::printf("PASS %s (%d checks)\n", name, checks);
        return 0;
    }
    std::fprintf(stderr, "FAIL %s (%d/%d checks failed)\n", name, failures, checks);
    return 1;
}

}  // namespace fogrescue::test

#define FOGRE_CHECK(expr)                                                        \
    do {                                                                         \
        ++fogrescue::test::checks;                                               \
        if (!(expr)) {                                                           \
            ++fogrescue::test::failures;                                         \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
        }                                                                        \
    } while (false)

#define FOGRE_CHECK_NEAR(actual, expected, eps)                                                    \
    do {                                                                                           \
        double const va_ = static_cast<double>(actual);                                            \
        double const vb_ = static_cast<double>(expected);                                          \
        double const ve_ = static_cast<double>(eps);                                               \
        ++fogrescue::test::checks;                                                                 \
        if (!(std::fabs(va_ - vb_) <= ve_)) {                                                      \
            ++fogrescue::test::failures;                                                           \
            std::fprintf(stderr, "FAIL %s:%d: |%.12g - %.12g| > %.12g\n", __FILE__, __LINE__, va_, \
                         vb_, ve_);                                                                \
        }                                                                                          \
    } while (false)
