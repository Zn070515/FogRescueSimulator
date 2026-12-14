# 2026-12-14 基线整理与构建链验证

关联 ADR：[`docs/adr/000-baseline.md`](../adr/000-baseline.md)

## 1. 目录归类（kickoff R1 → 标准工程布局）

| 原路径（`FogRescueSimulator-kickoff/` 下） | 新路径（仓库根下） | 内容是否改动 |
|---|---|---|
| `AGENTS.md` | `AGENTS.md` | 否 |
| `MANIFEST.json` | `MANIFEST.json` | 否 |
| `docs/01_SCOPE.md` … `docs/09_OPEN_QUESTIONS.md` | `docs/01_SCOPE.md` … `docs/09_OPEN_QUESTIONS.md` | 否 |
| `spec/*` | `spec/*` | 否 |
| `references/*` | `references/*` | 否 |
| `README.md` | `docs/baseline/kickoff-r1-README.md` | 否（仅移动，由新 `README.md` 取代入口） |

新增的标准工程文件：`.gitignore`、`.gitattributes`、`.editorconfig`、`.clang-format`、
`CMakeLists.txt`、`CMakePresets.json`、`src/core/*`、`include/fogrescue/core/version.hpp`、
`tests/*`、`tools/build.ps1`、`tools/probe_toolchain.ps1`、`tools/verify_baseline.py`、
`config/README.md`、`src/README.md`、`docs/README.md`、`docs/adr/README.md`、`docs/adr/000-baseline.md`、本报告。

验证：`python tools/verify_baseline.py` → `Baseline manifest 2026-12-14: 29 files checked, 0 failed`。

## 2. 构建与测试结果（真实执行输出摘要）

### MSVC 19.44 + Ninja + CMake 4.4（Debug）

命令：`pwsh -NoProfile -File tools/build.ps1`

```text
==> cmake --preset windows-msvc-debug
-- The CXX compiler identification is MSVC 19.44.35228.0
-- Configuring done (0.9s)
-- Generating done (0.0s)
-- Build files have been written to: C:/Users/<user>/Desktop/FogRescueSimulator/build/windows-msvc-debug
==> cmake --build --preset windows-msvc-debug
[1/4] Building CXX object src\core\CMakeFiles\fogrescue_core.dir\version.cpp.obj
[2/4] Building CXX object tests\CMakeFiles\smoke_test.dir\smoke_test.cpp.obj
[3/4] Linking CXX static library src\core\fogrescue_core.lib
[4/4] Linking CXX executable tests\smoke_test.exe
==> ctest --preset windows-msvc-debug
    Start 1: smoke.version
1/1 Test #1: smoke.version ....................   Passed    0.01 sec
100% tests passed out of 1
```

### MSVC 19.44 + Ninja + CMake 4.4（Release）

命令：`pwsh -NoProfile -File tools/build.ps1 -Preset windows-msvc-release -Clean`

```text
==> cmake --preset windows-msvc-release
-- The CXX compiler identification is MSVC 19.44.35228.0
-- Configuring done (0.4s)
-- Generating done (0.0s)
-- Build files have been written to: C:/Users/<user>/Desktop/FogRescueSimulator/build/windows-msvc-release
==> cmake --build --preset windows-msvc-release
[1/4] Building CXX object src\core\CMakeFiles\fogrescue_core.dir\version.cpp.obj
[2/4] Building CXX object tests\CMakeFiles\smoke_test.dir\smoke_test.cpp.obj
[3/4] Linking CXX static library src\core\fogrescue_core.lib
[4/4] Linking CXX executable tests\smoke_test.exe
==> ctest --preset windows-msvc-release
    Start 1: smoke.version
1/1 Test #1: smoke.version ....................   Passed    0.01 sec
100% tests passed out of 1
```

### 其他编译器兼容探测

| 编译器 | 配置命令（要点） | 结果 |
|---|---|---|
| Clang 22.1.8 | `cmake -S . -B build/probe-clang -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Debug` + build + ctest | PASS，1/1 |
| GCC 16.1.0 (MSYS2 UCRT64) | `cmake -S . -B build/probe-gcc -G Ninja -DCMAKE_CXX_COMPILER=g++ -DCMAKE_BUILD_TYPE=Debug` + build + ctest | PASS，1/1 |

## 3. 已知不足与未运行项

- `smoke.version` 仅验证构建链，不代表任何仿真功能或验收矩阵条目（A01 完整门禁需按 README 从干净目录构建并在 Linux 复核后另行记录）。
- Linux 构建/测试：**NOT RUN**。
- 渲染 / 工作台 / 物理 / 推理引擎 PoC：**NOT RUN**。
- 第三方 C++ 依赖（Catch2、OpenCV、Eigen、JSON schema 等）：尚未引入。
- 工具链原始探测记录见 [`toolchain-probe.txt`](toolchain-probe.txt)。

> 后续更新（2026-12-14）：Linux 构建已在 WSL Ubuntu-24.04 验证通过，见 [`2026-12-14-wsl-linux-build.md`](2026-12-14-wsl-linux-build.md) 与 ADR-001。
>
> 公开仓库脱敏（2026-12-14，ADR-002）：上述 29 文件本地基线校验为历史记录；公开仓库中的 `MANIFEST.json` 已重建为 15 个脱敏后基线文件，`references/` 不随公开仓库分发。

