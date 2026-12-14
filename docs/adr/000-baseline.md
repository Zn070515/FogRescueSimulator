# ADR-000: 工程基线与开发环境

- **日期**：2026-12-14
- **状态**：Accepted
- **关联**：`AGENTS.md` 开发流程第 1 条；`docs/07_STACK_AND_ADR.md`；`docs/08_DELIVERY_AND_TESTS.md` W0

## 背景

项目启动时只有需求与设计文档，没有应用代码、构建系统或版本控制。需要先确定标准工程布局、构建基线与开发环境，为后续垂直切片提供可重复的构建和测试入口。

## 开发环境探测（2026-12-14）

完整原始输出保存在 `docs/reports/toolchain-probe.txt`（由 `tools/probe_toolchain.ps1` 生成）。

### 系统与硬件

| 项 | 实测值 |
|---|---|
| 操作系统 | Windows 11 专业工作站版 10.0.26200 |
| CPU | AMD Ryzen 9 9950X 16-Core（32 逻辑核） |
| 内存 | 95.6 GB |
| GPU | NVIDIA GeForce RTX 4090（24564 MiB） |
| Windows SDK | 10.0.26100.0 |

### C/C++ 构建链

| 工具 | 版本 | 备注 |
|---|---|---|
| CMake | 4.4.0 | 系统安装 |
| Ninja | 1.13.2 | MSYS2 UCRT64 |
| MSVC（cl） | 19.44.35228（工具集 14.44.35207） | Visual Studio Build Tools 2022 17.14，`vcvars64.bat` 可用 |
| Clang / clang-format | 22.1.8 | 目标 `x86_64-windows-msvc` |
| GCC (g++) | 16.1.0 | MSYS2 UCRT64 |
| CUDA (nvcc) | 13.0.88 | 可选 GPU 能力 |
| vcpkg / Conan | 未安装 | 依赖管理方案待定；当前使用 vendored 单头文件依赖 |
| Qt6 | 未安装 | 候选工作台框架，待 PoC |
| C++ 第三方库 | MSYS2 UCRT64 中未发现 OpenCV / Eigen / Catch2 的 CMake 包 | 按需引入 |

### Python、工具与其他运行时

| 工具 | 版本/状态 |
|---|---|
| Python | 3.13.14（默认）；另有 3.12 / 3.11 / 3.10 |
| uv / pip | uv 0.13.9；pip 26.2.1 |
| Python 3.13 相关包 | numpy 2.5.4、opencv-python 5.1.0.95、onnxruntime 1.32.0、scipy 1.18.1、pillow 12.3.0、PyYAML 6.0.3、rapidocr-onnxruntime 1.4.4 |
| Godot | 4.7.2.stable.mono |
| Node 生态 | Node 26.4.0、npm 11.17.0、pnpm 12.14.0、bun 1.4.2 |
| 其他语言 | .NET SDK 10.0.404；Rust/cargo 1.97.1；Go 1.26.5；OpenJDK 25.0.5 |
| 媒体/协作 | ffmpeg/ffprobe 8.1.2；git 2.55.0；gh 2.103.3；VS Code 1.150.0 |

## 决策

1. **仓库结构规范化**：采用标准 C++ 工程布局（`include/`、`src/`、`tests/`、`tools/`、`docs/`、`spec/`、`config/`、`poc/`、`third_party/` 与根级 CMake/格式化/编辑器配置）。公开需求基线清单由 `MANIFEST.json` 记录，并可经 `tools/verify_baseline.py` 校验。
2. **版本控制**：使用 `main` 作为主分支；构建产物、本地虚拟环境、本地 IDE 状态与不公开的内部资料在 `.gitignore` 中排除。
3. **W0 构建基线**：C++20；CMake ≥ 3.25 + Ninja；Windows 首选 MSVC v143（`CMakePresets.json` 的 `windows-msvc-debug` / `windows-msvc-release` 与 `tools/build.ps1`）；Linux/WSL 使用 `linux-gcc-debug` / `linux-gcc-release` presets（见 ADR-001）。
4. **当前代码范围**：W0 阶段仅包含 `fogrescue_core` 占位库与构建链 smoke test；后续里程碑按 W1–W3 增量实现。
5. **依赖策略**：vcpkg/Conan 暂未引入；JSON 依赖采用 vendored `nlohmann/json` 3.11.3（见 ADR-004），其他第三方库在 PoC 与实现需要时确定引入方式并记录 ADR。Python 侧依赖仅用于研究、验证脚本与 PoC，不构成 C++ 核心运行必需。

## 验证记录

| 验证项 | 命令 | 结果 |
|---|---|---|
| Debug 构建+测试 | `pwsh -NoProfile -File tools/build.ps1` | PASS（MSVC 19.44 + Ninja + CMake 4.4） |
| Release 构建+测试 | `pwsh -NoProfile -File tools/build.ps1 -Preset windows-msvc-release -Clean` | PASS |
| Clang 兼容探测 | `cmake -S . -B build/probe-clang -G Ninja -DCMAKE_CXX_COMPILER=clang++` + build + ctest | PASS（Clang 22.1.8） |
| GCC 兼容探测 | `cmake -S . -B build/probe-gcc -G Ninja -DCMAKE_CXX_COMPILER=g++` + build + ctest | PASS（GCC 16.1.0 UCRT64） |
| 格式检查 | `clang-format --dry-run --Werror ...` | PASS |

Linux 构建初始记为 NOT RUN；后续已在 WSL Ubuntu-24.04 中验证，见 ADR-001。

## 待决事项

- 渲染/工作台/物理/推理引擎的完整选型尚未完成，见 `docs/07_STACK_AND_ADR.md` 与 ADR-003。当前已用 raylib 5.5 完成离屏渲染 PoC。
- 依赖管理方式（vcpkg/Conan/FetchContent/vendored）按组件评估，不叠加多个管理器。
- 业务待决事项（指令语义、车辆参数、官方规则与协议等）见 `docs/09_OPEN_QUESTIONS.md`。

## 后续更新

- 2026-12-14：Linux 构建已通过 WSL（Ubuntu-24.04）验证，Python 工具链使用仓库根目录 uv 管理的 `.venv`；见 [ADR-001](001-python-and-linux-dev.md)。
- 2026-12-14：公开需求基线整理与文档中性化见 [ADR-002](002-public-release-sanitization.md)。
