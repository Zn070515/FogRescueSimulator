# ADR-027: LoongArch64 交叉编译测试与跨架构行为差异探针

- **日期**：2026-12-15
- **状态**：Accepted
- **关联**：`docs/01_SCOPE.md`、`docs/05_INTEGRATION.md`、[ADR-006](006-algorithm-c-abi.md)、[ADR-015](015-vehicle-boundary-and-experimental-mission-engine.md)、[ADR-026](026-fog-attenuated-range-sensors.md)

## 背景

本项目面向第二十二届全国大学生智能汽车竞赛「雾境驰援（龙芯）」组：比赛主控限定龙芯平台，当前按 Loongson 2K0300/2K0301（K300/K301，LoongArch64 Linux）设计赛题；`AGENTS.md` 明确 LoongArch 仅运行比赛算法而非整个图形工作台。此前仓库只有 Windows MSVC 与 x86_64 Linux GCC 构建/测试，没有验证比赛架构上的编译、C ABI/插件加载、测试执行或浮点/离散行为一致性，审核矩阵中「LoongArch 目标编译及运行验证」为未形成。

## 决策

### 1. LoongArch64 交叉编译工具链与预设

- 新增 `cmake/toolchains/loongarch64-linux-gnu.cmake`：
  - `CMAKE_SYSTEM_NAME=Linux`、`CMAKE_SYSTEM_PROCESSOR=loongarch64`；
  - 默认使用 Ubuntu/Debian `loongarch64-linux-gnu-gcc-13` / `g++-13`（可用 `LOONGARCH_CC`/`LOONGARCH_CXX` 环境变量覆盖）；
  - 支持 `LOONGARCH_SYSROOT` 与 `LOONGARCH_CROSS_EMULATOR` 覆盖；默认测试仿真器为 `qemu-loongarch64-static -L /usr/loongarch64-linux-gnu`。
- `CMakePresets.json` 新增 `linux-loongarch64-cross` 配置/构建/测试 preset：Debug、warnings-as-errors、默认不启用 renderer/GUI/工作台（遵守 LoongArch 只运行比赛算法的边界），构建 `FogRescue::Core`、`FogRescue::Algorithms`、默认 tests 与行为探针。
- 交叉构建沿用 GCC 深度告警与安全加固选项；`tools/build-wsl.ps1` 接受该 preset。

### 2. 跨架构行为差异探针

- 新增 `tests/behavior_probe.cpp`（目标 `fogre_behavior_probe`，CTest `core.behavior_probe`）：
  - 输出固定结构、确定性 JSON（`probe_schema_version=1`），不包含路径、墙钟、地址等环境信息；
  - 覆盖：有理周期时间与仿真时钟、延迟队列排序、命名随机流整数/标准正态/均匀序列、雾区光程与衰减、Scene/Mission/ModelProfile/ExperimentLog JSON 解析、YOLO 网格解码、C ABI Adapter（命令/调试 sink）、`DemoVisionAlgorithm`、以及闭环 Runtime/Workbench 场景（DemoVision + TestVehicleStub + Mission + 动态实体路径 + IMU/编码器/ToF 传感器 + 独立定位 + 物理碰撞事件，120 步）。
- 新增 `tools/check_arch_behavior.py`：
  - 对原生 x86_64 与目标 LoongArch64 探针 JSON 做递归比较：对象键集合、列表长度、布尔/字符串/null/整数/枚举等离散字段必须完全一致；浮点字段允许 `abs=1e-9 + rel=1e-7`（可调）的 libm 舍入差异；统计最大绝对/相对差异并输出差异路径；
  - 任何结构/离散差异或超差浮点差异返回非零，报告前 N 条差异；
  - 新增 `tools/test_check_arch_behavior.py` 标准库自测并在 CI baseline 运行。

### 3. CI 接入

- `.github/workflows/ci.yml` 新增 `loongarch64-cross` job：
  1. 安装 `gcc-13-loongarch64-linux-gnu`、`g++-13-loongarch64-linux-gnu`、`binutils-loongarch64-linux-gnu`、`libc6-dev-loong64-cross`、`qemu-user-static`；
  2. 构建并运行 x86_64 原生 `fogre_behavior_probe`；
  3. 以 `linux-loongarch64-cross` 交叉构建全部默认目标；
  4. 使用 CTest（CMake `CROSSCOMPILING_EMULATOR` = qemu-loongarch64-static）在 QEMU 下运行全部 38 项测试；
  5. 在 QEMU 下运行 LoongArch64 行为探针并用 `check_arch_behavior.py` 比较原生/目标输出。
- RA-013 增加 LoongArch preset、行为比较脚本令牌要求，RA-010 增加行为探针锚点；PR 模板与文档索引同步。

## 后果与限制

- 比赛核心算法（C ABI 插件、DemoVision、模型 Profile/解码、传感器/定位/任务/碰撞逻辑）现在有可重复的 LoongArch64 Linux 交叉编译与 QEMU 运行验证；C ABI 动态库加载、线程/异步 worker、插件热重载测试也在 QEMU 用户态通过。
- 跨架构行为探针提供可审计的离散/浮点差异检测；当前实测 190 字段（68 浮点）最大差异为 0，但不代表所有路径/未来编译器版本都保证逐位一致；默认容差用于容忍 libm/FP 舍入，不用于掩盖结构/离散差异。
- QEMU 用户态仿真只验证 ABI/语义/数值行为，不模拟 2K0300/2K0301 的真实 CPU 性能、内存带宽、延迟、外设（摄像头/屏幕/DMA/PWM/编码器中断）或竞赛板卡 Linux 环境；不得将 QEMU 通过等同于实车/真实龙芯性能或 HIL 验证。
- 默认交叉构建不包含 raylib renderer/GUI 工作台（符合 AGENTS.md 的「LoongArch 仅运行比赛算法，不运行整个工作台」）；ONNX Runtime/LiteRT 的 LoongArch 运行库未提供，相关 4 项模型运行测试在交叉/QEMU 下标记 Skipped。
- 比赛板卡实际工具链可能为龙芯官方 GCC 8.3/逐飞 rc1.6 等版本；CI 使用 Ubuntu LoongArch64 GCC 13.3 作为可用基线，实际板卡工具链兼容性仍需在硬件上验证。
