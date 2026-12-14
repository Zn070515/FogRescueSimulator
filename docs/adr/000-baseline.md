# ADR-000: 工程基线与本机工具链

- **日期**：2026-12-14
- **状态**：Accepted
- **关联**：`AGENTS.md` 开发流程第 1 条；`docs/07_STACK_AND_ADR.md`；`docs/08_DELIVERY_AND_TESTS.md` W0

## 背景与现状

- 接手时项目目录下只有 `FogRescueSimulator-kickoff/` 启动包：无应用代码、无构建系统、无版本控制。
- 启动包共 29 个受管文件，`MANIFEST.json` 记录的 SHA-256 全部复核通过（`python tools/verify_baseline.py` → `29 files checked, 0 failed`）。
- 本次整理将启动包内容提升到仓库根目录，保持 `AGENTS.md`、`docs/01–09`、`spec/`、`references/`、`MANIFEST.json` 的原相对路径与字节内容不变；仅原 `README.md` 移至 `docs/baseline/kickoff-r1-README.md`（内容未改），由新的工程根 `README.md` 取代入口角色。`tools/verify_baseline.py` 内含该单条路径映射。

## 本机开发工具链探测（2026-12-14 实测）

原始输出保存在 `docs/reports/toolchain-probe.txt`（由 `tools/probe_toolchain.ps1` 生成）。

### 硬件与系统

| 项 | 实测值 |
|---|---|
| OS | Windows 11 专业工作站版 10.0.26200 |
| CPU | AMD Ryzen 9 9950X 16-Core（32 逻辑核） |
| 内存 | 95.6 GB |
| GPU | NVIDIA GeForce RTX 4090（24564 MiB） |
| Windows SDK | 10.0.26100.0 |

### C/C++ 与构建链

| 工具 | 版本 | 位置/备注 |
|---|---|---|
| CMake | 4.4.0 | `C:\Program Files\CMake\bin` |
| Ninja | 1.13.2 | `C:\msys64\ucrt64\bin\ninja.exe` |
| MSVC（cl） | 19.44.35228（工具集 14.44.35207） | VS BuildTools 2022 17.14.37502.11，`vcvars64.bat` 可用 |
| Clang / clang-format | 22.1.8 | `C:\Program Files\LLVM\bin`，目标 `x86_64-windows-msvc` |
| GCC (g++) | 16.1.0 | MSYS2 UCRT64 |
| CUDA (nvcc) | 13.0.88（CUDA Toolkit 13.0） | GPU 计算可用（可选） |
| vcpkg / Conan | 未安装（MISSING） | 依赖管理方案待定 |
| Qt6 | 未探测到（`C:\Qt` 不存在，`Qt6_DIR` 未设置） | 候选工作台框架，待 PoC |
| C++ 第三方库 | MSYS2 UCRT64 中未发现 OpenCV / Eigen / Catch2 / nlohmann_json 的 CMake 包 | 尚需安装或拉取 |

### Python、脚本与其他运行时

| 工具 | 版本/状态 |
|---|---|
| Python | 3.13.14（默认，`py -3.13`）；另有 3.12 / 3.11 / 3.10 |
| uv / pip | uv 0.13.9；pip 26.2.1 |
| Python 3.13 已装相关包 | numpy 2.5.4、opencv-python 5.1.0.95、onnxruntime 1.32.0、scipy 1.18.1、pillow 12.3.0、PyYAML 6.0.3、rapidocr-onnxruntime 1.4.4 |
| Godot | 4.7.2.stable.mono（`D:\Dev\Godot\4.7.2-mono\...`，PATH 可调用） |
| Node 生态 | Node 26.4.0、npm 11.17.0、pnpm 12.14.0、bun 1.4.2 |
| 其他语言 | .NET SDK 10.0.404；Rust/cargo 1.97.1；Go 1.26.5；OpenJDK 25.0.5 |
| 媒体/协作 | ffmpeg/ffprobe 8.1.2；git 2.55.0.windows.2；gh 2.103.3；VS Code 1.150.0 |

## 决策

1. **仓库结构规范化**：采用标准 C++ 工程布局（`include/`、`src/`、`tests/`、`tools/`、`docs/`、`spec/`、`references/`、`config/`、根级 CMake/格式化/编辑器配置）。基线文件路径与哈希保持不变。
2. **版本控制**：`git init -b main` 已初始化本地仓库；`references/private/`、`references/videos/`、`references/keyframes/` 与构建产物在 `.gitignore` 中排除。尚未创建任何 commit，未配置远程。
3. **W0 构建基线**：C++20；CMake ≥ 3.25 + Ninja；Windows 首选 MSVC v143（通过 `CMakePresets.json` 的 `windows-msvc-debug` / `windows-msvc-release` 与 `tools/build.ps1` 调用）。Clang 22 与 GCC 16 仅作为兼容性探测，未写入预设。
4. **当前代码范围**：仅 `fogrescue_core` 占位库（`version()`）与 `smoke.version` CTest，用于证明 configure→compile→link→test 链路可用；不声称任何仿真功能已实现。
5. **依赖策略暂缓**：vcpkg/Conan 均未安装；Catch2、JSON schema、OpenCV、Eigen 等引入方式（vcpkg vs FetchContent）留待渲染/推理 PoC 时确定并另立 ADR。Python 侧 opencv/onnxruntime 仅用于研究分析与离线校验，不作为 C++ 核心运行必需。

## 验证记录

| 验证项 | 命令 | 结果 |
|---|---|---|
| Debug 构建+测试 | `pwsh -NoProfile -File tools/build.ps1` | PASS，1/1 tests passed（MSVC 19.44 + Ninja + CMake 4.4） |
| Release 构建+测试 | `pwsh -NoProfile -File tools/build.ps1 -Preset windows-msvc-release -Clean` | PASS，1/1 tests passed |
| Clang 兼容探测 | `cmake -S . -B build/probe-clang -G Ninja -DCMAKE_CXX_COMPILER=clang++` + build + ctest | PASS，1/1 tests passed（Clang 22.1.8） |
| GCC 兼容探测 | `cmake -S . -B build/probe-gcc -G Ninja -DCMAKE_CXX_COMPILER=g++` + build + ctest | PASS，1/1 tests passed（GCC 16.1.0 UCRT64） |
| 基线哈希校验 | `python tools/verify_baseline.py` | PASS，29/29 文件匹配 |
| 格式检查 | `clang-format --dry-run --Werror include/... src/... tests/...` | PASS，`.clang-format` 生效 |

说明：`probe-clang` / `probe-gcc` 为一次性探测目录，不纳入预设。Linux 构建目标本轮 **NOT RUN**（本机为 Windows；未在 WSL 中验证）。

## 待决项

- 渲染/工作台/物理/推理引擎的 PoC 选型尚未进行（`docs/07_STACK_AND_ADR.md` PoC Gate）。本机已有 Godot 4.7.2 mono；raylib、Qt6、Dear ImGui、Project Chrono、MuJoCo、Bullet、Jolt、NCNN、ONNX Runtime C++ 均未探测到安装，PoC 前需获取依赖。
- 依赖管理方式（vcpkg 或 Conan 二选一 vs FetchContent）待定。
- 业务待决事项（指令语义、车辆参数、官方规则与协议等）见 `docs/09_OPEN_QUESTIONS.md`，本 ADR 不重复冻结。
- `.clang-format` 仅为初始默认，团队 C 风格（团队编码规范内部资料，不随仓库分发）正式约定仍待确认。

## 后续更新

- 2026-12-14：Linux 构建已通过 WSL（Ubuntu-24.04）验证，Python 工具链改为仓库根目录 uv 管理的 `.venv`；见 [ADR-001](001-python-and-linux-dev.md)。本 ADR 中「Linux 构建 NOT RUN」的结论由 ADR-001 取代，其余结论仍有效。
- 2026-12-14：公开仓库脱敏与基线重建见 [ADR-002](002-public-release-sanitization.md)。本 ADR 中「29 个基线文件字节不变 / 原样保留」的相关描述由 ADR-002 更新。

