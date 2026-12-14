# 文档索引

## 基线文档（公开脱敏版，2026-12-14）

| 文档 | 内容 |
|---|---|
| [`01_SCOPE.md`](01_SCOPE.md) | 已确认需求 R01–R09、交付优先级、非目标、时间边界 |
| [`02_EVIDENCE.md`](02_EVIDENCE.md) | 证据等级、官方资料索引、视频证据与尚缺资料 |
| [`03_WORLD.md`](03_WORLD.md) | 世界唯一权威、坐标约定、实体交互、四类视图、车辆接口边界 |
| [`04_TIME_AND_FIDELITY.md`](04_TIME_AND_FIDELITY.md) | 仿真时钟、端到端链路、随机过程、观测误差传播、真实性标定 |
| [`05_INTEGRATION.md`](05_INTEGRATION.md) | 算法/模型/硬件接口草案、真实模型导入、时序与 HIL |
| [`06_WORKBENCH.md`](06_WORKBENCH.md) | 工作台布局、工作流、可见遥测 |
| [`07_STACK_AND_ADR.md`](07_STACK_AND_ADR.md) | 技术栈候选、PoC Gate、模块依赖结构、ADR 状态 |
| [`08_DELIVERY_AND_TESTS.md`](08_DELIVERY_AND_TESTS.md) | 工作包 W0–W7、验收矩阵 A01–A14、示例场景 S01–S06 |
| [`09_OPEN_QUESTIONS.md`](09_OPEN_QUESTIONS.md) | 待决清单与变更管理 |

> 公开仓库已按 [ADR-002](adr/002-public-release-sanitization.md) 脱敏：队员姓名改为角色称谓，内部原始资料引用已移除。

## ADR

- 目录：[`adr/`](adr/README.md)
- 已记录：[`adr/000-baseline.md`](adr/000-baseline.md) — 仓库现状、本机工具链探测、构建基线、待决项（历史记录）
- 已记录：[`adr/001-python-and-linux-dev.md`](adr/001-python-and-linux-dev.md) — 根目录 uv `.venv` 与 WSL Ubuntu-24.04 Linux 构建基线
- 已记录：[`adr/002-public-release-sanitization.md`](adr/002-public-release-sanitization.md) — 公开仓库脱敏、删除内部存档、重建公开基线 MANIFEST 与历史清理
- 已记录：[`adr/003-render-poc-raylib.md`](adr/003-render-poc-raylib.md) — 渲染选型 PoC（raylib/OpenGL）实测结果与 W2 初始渲染路径
- 已记录：[`adr/004-scene-json-and-nlohmann.md`](adr/004-scene-json-and-nlohmann.md) — 版本化场景 JSON schema v1 与 vendored nlohmann/json 3.11.3

## 报告与原始记录

- [`reports/toolchain-probe.txt`](reports/toolchain-probe.txt) — 本机 Windows 工具链探测原始输出（`tools/probe_toolchain.ps1` 生成）
- [`reports/2026-12-14-baseline-build.md`](reports/2026-12-14-baseline-build.md) — W0 目录规范化与 Windows 构建链验证记录
- [`reports/2026-12-14-wsl-linux-build.md`](reports/2026-12-14-wsl-linux-build.md) — uv 环境与 WSL Ubuntu-24.04 下 Linux Debug/Release 构建验证记录
- [`reports/2026-12-14-w1-core.md`](reports/2026-12-14-w1-core.md) — W1 仿真核心初版（时钟/事件/延迟/随机流/扰动/会话）与 A02/A03/A04/A09 部分验证记录
- [`reports/2026-12-14-w1-perturbance-channel.md`](reports/2026-12-14-w1-perturbance-channel.md) — OU 相关噪声、共享源协方差与指令扰动通道（A05/A10）验证记录
- [`reports/2026-12-14-w2-camera-observation-render-poc.md`](reports/2026-12-14-w2-camera-observation-render-poc.md) — 场景 JSON 加载、相机投影、不可变观察帧与 raylib 场景驱动离屏渲染 PoC 验证记录
- [`reports/2026-12-14-w2-w3-runtime-loop.md`](reports/2026-12-14-w2-w3-runtime-loop.md) — 运行时闭环（帧→观察延迟→算法→指令扰动→生效指令）与 generation/异常隔离验证记录
- [`reports/2026-12-14-w2-w3-closed-loop-demo.md`](reports/2026-12-14-w2-w3-closed-loop-demo.md) — 真实渲染→像素视觉算法→指令记录闭环演示与 OpenCV 校验记录

## 基线与资料

- [`../MANIFEST.json`](../MANIFEST.json) — 公开脱敏基线 15 个文件（`AGENTS.md`、`docs/01–09`、`spec/*`）的字节数与 SHA-256；用 `uv run python tools/verify_baseline.py` 校验
- [`../spec/`](../spec/README.md) — 机器可读需求索引与样例配置草案（未标定，非正式 schema）
- `references/` — 原始会议材料、演示视频与关键帧（仅本地内部资料，已由 `.gitignore` 排除，不随公开仓库分发）
