# 2026-12-14 WSL Linux 构建与 uv 环境验证

关联 ADR：[`docs/adr/001-python-and-linux-dev.md`](../adr/001-python-and-linux-dev.md)

## 1. WSL 环境探测

命令：`wsl.exe -l -v`、`wsl.exe -d Ubuntu-24.04 -- bash -lc '<version checks>'`

| 项 | 实测值 |
|---|---|
| 发行版 | Ubuntu-24.04 — Ubuntu 24.04.4 LTS（WSL 2） |
| g++ | `g++ (Ubuntu 13.3.0-6ubuntu2~24.04.1) 13.3.0` |
| CMake | `cmake version 3.28.3` |
| Ninja | `1.11.1` |
| make | `GNU Make 4.3` |
| git | `git version 2.43.0` |
| 逻辑核 | 16 |

## 2. uv 管理的 Python 环境

命令（仓库根目录）：

```text
$ uv sync
Using CPython 3.14.6
Creating virtual environment at: .venv
Resolved 1 package in 5ms

$ uv run python --version
Python 3.14.6

$ uv run python tools/verify_baseline.py
Baseline manifest 2026-12-14: 29 files checked, 0 failed
```

- `.venv/` 位于仓库根目录并被 `.gitignore` 排除；`pyproject.toml`、`uv.lock` 纳入仓库。
- 当前无第三方依赖；后续用 `uv add` 追加。

## 3. Linux Debug 构建与测试

命令：`pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-debug -Clean`

```text
==> WSL (Ubuntu-24.04): cd '/mnt/c/Users/<user>/Desktop/FogRescueSimulator' && rm -rf build/linux-gcc-debug && cmake --preset linux-gcc-debug && cmake --build --preset linux-gcc-debug && ctest --preset linux-gcc-debug
Preset CMake variables:

  CMAKE_BUILD_TYPE="Debug"

-- The CXX compiler identification is GNU 13.3.0
-- Configuring done (2.3s)
-- Generating done (0.1s)
-- Build files have been written to: /mnt/c/Users/<user>/Desktop/FogRescueSimulator/build/linux-gcc-debug
[1/4] Building CXX object src/core/CMakeFiles/fogrescue_core.dir/version.cpp.o
[2/4] Building CXX object tests/CMakeFiles/smoke_test.dir/smoke_test.cpp.o
[3/4] Linking CXX static library src/core/libfogrescue_core.a
[4/4] Linking CXX executable tests/smoke_test
Test project /mnt/c/Users/<user>/Desktop/FogRescueSimulator/build/linux-gcc-debug
    Start 1: smoke.version
1/1 Test #1: smoke.version ....................   Passed    0.00 sec
100% tests passed, 0 tests failed out of 1
```

## 4. Linux Release 构建与测试

命令：`pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-release -Clean`

```text
-- The CXX compiler identification is GNU 13.3.0
-- Build files have been written to: /mnt/c/Users/<user>/Desktop/FogRescueSimulator/build/linux-gcc-release
[1/4] Building CXX object src/core/CMakeFiles/fogrescue_core.dir/version.cpp.o
[2/4] Building CXX object tests/CMakeFiles/smoke_test.dir/smoke_test.cpp.o
[3/4] Linking CXX static library src/core/libfogrescue_core.a
[4/4] Linking CXX executable tests/smoke_test
Test project /mnt/c/Users/<user>/Desktop/FogRescueSimulator/build/linux-gcc-release
    Start 1: smoke.version
1/1 Test #1: smoke.version ....................   Passed    0.00 sec
100% tests passed, 0 tests failed out of 1
```

## 5. 已知不足

- 构建目录位于 `/mnt/c/...`（WSL 跨文件系统），仅影响构建速度，当前规模无感。
- 仅验证 smoke test；第三方 C++ 依赖、引擎 PoC、真实功能测试在 Linux 下尚未验证。
- WSL 默认发行版命令 `wsl -d Ubuntu` 不存在，实际名称为 `Ubuntu-24.04`；脚本已按此命名并可通过 `-Distro` 覆盖。
