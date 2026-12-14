# FogRescue Simulator

[![CI](https://github.com/Zn070515/FogRescueSimulator/actions/workflows/ci.yml/badge.svg)](https://github.com/Zn070515/FogRescueSimulator/actions/workflows/ci.yml)

面向第二十二届全国大学生智能汽车竞赛「雾镜驰援（龙芯）/ 雾境驰援」组的高保真虚实融合智能驾驶仿真平台。以世界状态、因果关系、观测与扰动真实性为核心，支持真实比赛代码接入、闭环验证与可重复实验。

> **当前阶段：W2 进行中（2026-12-14）。** W1 仿真核心（时钟/事件/延迟/随机流/OU与共享源噪声/指令扰动通道/会话复位）已完成；
> W2/W3 已新增版本化场景 JSON 加载（schema v1 严格校验 + 示例双世界场景）、针孔相机投影、不可变观察帧/调试隔离类型、观察帧延迟/抖动交付管线，
> 场景驱动的 raylib/OpenGL 离屏渲染 PoC（多视角读回、构造 RGB8 Frame、真实 QR 解码、投影误差 0.45 px），
> 运行时闭环（`IAlgorithm` 生命周期、帧→观察延迟→算法→指令扰动→生效指令、reset/generation 与异常隔离），
> 以及演示级真实像素视觉算法 `DemoVisionAlgorithm` 与闭环演示程序（10 帧真实渲染观察→像素道路/红色实体检测→带延迟/抖动/噪声的 10 条生效指令 CSV）；
> **正式比赛视觉算法/C ABI/模型推理接入、完整雾效/拍屏模型与车辆模型尚未完成**。
> 需求基线来自 kickoff R1 包（公开脱敏版，见 [`docs/README.md`](docs/README.md) 与 [`MANIFEST.json`](MANIFEST.json)；脱敏说明见 [ADR-002](docs/adr/002-public-release-sanitization.md)）。

## 快速开始（Windows / MSVC）

前置：Visual Studio 2022（或 Build Tools）含 MSVC v143 x64 工具链、CMake ≥ 3.25、Ninja。

```powershell
# 一条命令完成 configure + build + ctest（自动通过 vswhere / vcvars64 定位 MSVC）
pwsh -NoProfile -File tools/build.ps1
pwsh -NoProfile -File tools/build.ps1 -Preset windows-msvc-release -Clean

# 也可在 Visual Studio Developer PowerShell 中直接使用 CMake preset
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug
ctest --preset windows-msvc-debug
```

## 快速开始（Linux / WSL）

本机通过 WSL `Ubuntu-24.04`（g++ 13.3 / CMake 3.28 / Ninja 1.11）验证：

```powershell
pwsh -NoProfile -File tools/build-wsl.ps1                                   # linux-gcc-debug
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-release -Clean
```

也可在 WSL 内直接执行 `cmake --preset linux-gcc-debug && cmake --build --preset linux-gcc-debug && ctest --preset linux-gcc-debug`。

## Python 工具环境（uv）

工具脚本使用仓库根目录的 uv 管理环境（`.venv/` 本地生成、不提交；`pyproject.toml` 与 `uv.lock` 纳入仓库）：

```powershell
uv sync                              # 首次或依赖变更后
uv run python tools/verify_baseline.py
uv run --extra poc python tools/poc/generate_qr_asset.py build/render_poc/qr.png   # 渲染 PoC 需要 OpenCV
```

`python tools/verify_baseline.py` 校验 `MANIFEST.json` 中 kickoff R1 基线文件的 SHA-256；`pwsh -NoProfile -File tools/probe_toolchain.ps1` 重新探测本机工具链。

本机工具链实测结果见 [`docs/adr/000-baseline.md`](docs/adr/000-baseline.md)、[`docs/adr/001-python-and-linux-dev.md`](docs/adr/001-python-and-linux-dev.md) 及 `docs/reports/` 下两份验证记录。

## 持续集成（GitHub Actions）

`.github/workflows/ci.yml` 在推送到 `main` 与 PR 时运行：Windows MSVC Debug、Ubuntu Linux GCC Debug（`ctest` 全部测试）以及公开基线校验/Python 工具语法检查。渲染 PoC（raylib FetchContent + OpenGL）需网络与图形环境，不在默认 CI 中运行，按 `docs/adr/003-render-poc-raylib.md` 手动复现。

## 仓库结构

```text
FogRescueSimulator/
├── .github/               # GitHub Actions CI、PR/Issue 模板、CODEOWNERS、Dependabot
├── AGENTS.md              # 开发 Agent 执行约束（基线原件，勿随意改写）
├── MANIFEST.json          # kickoff R1 基线文件清单与 SHA-256
├── CMakeLists.txt         # 顶层构建入口（C++20）
├── CMakePresets.json      # Windows MSVC / Linux GCC 的 Debug/Release (Ninja) presets
├── pyproject.toml / uv.lock  # uv 管理的 Python 工具环境（.venv/ 本地生成、不入库）
├── docs/                  # 需求基线、ADR、报告（见 docs/README.md）
│   ├── 01_SCOPE.md … 09_OPEN_QUESTIONS.md   # 需求与设计基线（01–09）
│   ├── adr/               # 架构决策记录（只追加）
│   └── reports/           # 工具链探测与构建验证记录
├── spec/                  # 机器可读需求索引与样例配置草案（未标定）
├── references/            # 原始研究资料（内部材料，已在 .gitignore 排除敏感/大文件）
├── include/fogrescue/     # 公共头文件（core: time / event_scheduler / delay_queue / random / ou_noise / command_channel / camera / observation / observation_pipeline / scene / world / session / runtime；algorithms: demo_vision）
├── src/core/              # W1/W2/W3 核心实现（时钟、事件、延迟、随机流、相关噪声、指令通道、相机投影、观察帧与交付管线、场景加载、会话快照、运行时闭环）
├── src/algorithms/        # 演示级真实像素视觉算法 DemoVisionAlgorithm（独立库 FogRescue::Algorithms）
├── tests/                 # CTest 测试（smoke + core.time / event_scheduler / delay_queue / random / session / ou_noise / command_channel / camera / observation / observation_pipeline / scene / runtime / demo_vision）
├── third_party/           # vendored 第三方依赖（nlohmann/json 3.11.3 + MIT license）
├── tools/                 # build.ps1 / build-wsl.ps1 / probe_toolchain.ps1 / verify_baseline.py / poc/ 资源与验证脚本（含 closed-loop 校验）
├── poc/                   # 可选渲染与闭环演示（raylib 5.5，-DFOGRE_BUILD_RENDER_POC=ON，默认关闭）
└── config/                # 运行时配置；config/scenes/ 示例场景（未标定实验场景）
```

规划模块依赖（见 `docs/07_STACK_AND_ADR.md`）：
`sim_core`（时钟/状态/事件/随机流）← `world` / `mission` / `vehicle_interface` / `observation`；
`renderer` 消费不可变快照，`runtime` 消费观测并产出指令，`workbench` / `cli` 组合服务。核心不依赖 GPU、UI 或推理后端。

## 文档入口

- 开工前必读：[`AGENTS.md`](AGENTS.md)、[`docs/01_SCOPE.md`](docs/01_SCOPE.md)、[`docs/07_STACK_AND_ADR.md`](docs/07_STACK_AND_ADR.md)
- 文档总索引：[`docs/README.md`](docs/README.md)
- 验收矩阵与交付路线：[`docs/08_DELIVERY_AND_TESTS.md`](docs/08_DELIVERY_AND_TESTS.md)
- 待决事项：[`docs/09_OPEN_QUESTIONS.md`](docs/09_OPEN_QUESTIONS.md)

## 边界提醒

- `references/` 含团队内部会议原文、聊天截图与演示视频，仅保留在本地内部环境，已在 `.gitignore` 中整体排除，不随公开仓库分发。
- 车辆动力学参数、轴距、舵机映射与正式竞赛规则尚未确定；任何占位配置必须显式标注为实验假设 / 未标定。
- 不集成数据集、标注、训练、模型转换或量化生产工具；YOLO 是普通可替换算法，不是中心依赖。
