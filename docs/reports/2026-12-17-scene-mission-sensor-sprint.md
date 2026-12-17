# 2026-12-17 任务跨线与 IMU 误差模型补齐冲刺验证报告

关联：[ADR-052](../adr/052-mission-cross-line-and-imu-error-model.md)、[ADR-015](../adr/015-vehicle-boundary-and-experimental-mission-engine.md)、[ADR-048](../adr/048-sensor-stochastic-fidelity-sprint.md)

## 1. 完成内容

| 编号 | 状态 | 实现与测试证据 |
|---|---|---|
| M1 任务跨线规则 | PASS | `MissionRuleType::kCrossLine` 与 `MissionRule` 线段端点字段；任务 JSON schema v1 新增 `line_start_m`/`line_end_m`（`cross_line` 必填且有限/非退化，其他类型拒绝）；`MissionEngine` 按相邻有效位姿移动线段与规则线段相交（含端点）且侧别变化触发，无方向、首次位姿仅锚定、线上点保持侧别、线段外不触发，`repeat`/`event_label` 沿用；定位失效间隙默认 `suppress`，可配置 `on_recovery: "trigger"` 仅在失联前后重构线段确实穿越时触发；`reset()` 清空跨线状态；`core.mission` 163 项检查通过 |
| M2 Workbench/Manifest/重仿真跨线集成 | PASS | `WorkbenchController` 任务事件日志写入 `type: "cross_line"`，Manifest `metadata.mission.rules` 记录 `line_start_m/line_end_m`；`fogrescue_resim` 解析重建；`core.workbench` 297 项检查（含跨线任务事件与 Manifest 字段）、`core.resimulation` 1762 项检查（含跨线规则字段重建与同算法确定性复现）通过 |
| S1 IMU 比例误差与加计偏置 | PASS | `ImuSensorConfig` 新增 `accel_scale_error`/`gyro_scale_error`（要求有限且 > -1）与 `accel_bias_forward/left/up_mps2`；测量公式 `ideal * (1 + scale_error) + bias + disturbance + noise`，默认 0 时与原模型逐位一致；`core.sensors` 222 项检查（精确值/默认一致/非法配置拒绝）通过 |
| S2 IMU 字段 Manifest/重仿真重建 | PASS | Manifest `run_config.sensors.imu` 记录五个新字段，`fogrescue_resim` 解析重建；`core.resimulation` 校验重建值与同算法确定性复现通过 |
| 文档 | PASS | README、`docs/DEVELOPER_PREVIEW.md`、ADR-052、`docs/README.md`、`docs/adr/README.md` 更新；基线 `docs/01–09` 与 `MANIFEST.json` 未改动 |

## 2. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug 全量构建 + CTest | PASS | 52/52 passed |
| Windows MSVC Release 全量构建 + CTest | PASS | 52/52 passed |
| `core.mission` / `core.sensors` / `core.workbench` / `core.resimulation` | PASS | 163 / 222 / 297 / 1762 项检查通过 |
| WSL Ubuntu-24.04 `linux-gcc-debug` 构建 + CTest | PASS | 52/52 passed（GCC warnings-as-errors） |
| 图形工作台构建与自动冒烟（`fogrescue_workbench_gui`） | PASS | 编译链接通过；以 `demo_fog_rescue.json` + 临时跨线任务 `build/sprint_cross_line_mission.json` + `--sensors=on --auto-steps=60 --hidden` 运行 rc=0，`workbench_state.json` 显示 `mission_id=sprint_cross_line_smoke`、`mission_status=experimental_not_official`（该 60 步路径未穿越该线段，`mission_events_recorded=0`）；跨线事件本身由 `core.mission` / `core.workbench` 单元测试覆盖 |
| C++ 安全 lint / clang-format | PASS | `tools/lint_cpp.py` 通过（188 文件，3 reviewed c-alloc，clang-format 通过） |
| 文档 / 基线 / 审阅规则门禁 | PASS | `check_docs.py`、`verify_baseline.py`（15/15）、`check_review_rules.py` 与自测通过 |
| WSL Sanitizer / TSan / Release+UBSan / gcov 覆盖率 / clang-tidy / LoongArch | NOT RUN | 本轮未执行，由 CI 复验 |
| A11 实车闭环 / A12 真实性标定 | BLOCKED | 未标定状态不变 |

## 3. 复现命令（仓库根目录）

```powershell
pwsh -NoProfile -File tools/build.ps1 -Preset windows-msvc-debug
pwsh -NoProfile -File tools/build.ps1 -Preset windows-msvc-release
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-debug
cmake --build build/render-poc --target fogrescue_workbench_gui
uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
uv run --no-sync python tools/review/check_review_rules.py
uv run --no-sync python tools/review/test_check_review_rules.py -v
```

## 4. 已知限制

- 跨线规则为实验规则而非官方判罚：以相邻有效采样的参考点位姿线段判定，不建模车辆宽度/压线、方向约束、官方停止线/区域协议或采样间多次往返；`on_recovery: "trigger"` 使用失联前最后有效位姿与恢复位姿的直线重构假设。
- IMU 比例误差为全局单轴标量（无三轴独立增益/非正交/温漂/非线性），加速度计偏置为固定偏置（无 OU/随机游走），全部未标定；未增加 CLI 传感器参数入口（沿用现有传感器默认配置经代码/Manifest/重仿真路径）。
- 既有未完成项（定位融合标定、完整行为机/物理碰撞响应、标定、H.264/H.265 完整编码、帧存储分段、异步/非确定性状态重建、官方协议/HIL、A11/A12）保持原状态。
