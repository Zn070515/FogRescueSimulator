# ADR-052: 任务跨线规则与 IMU 比例误差/加计偏置实验模型

- **日期**：2026-12-17
- **状态**：Accepted（扩展 [ADR-015](015-vehicle-boundary-and-experimental-mission-engine.md)、[ADR-025](025-entity-paths-and-collision-events.md)、[ADR-048](048-sensor-stochastic-fidelity-sprint.md)）
- **关联**：`docs/03_WORLD.md`（任务条件：进入区域、离开、跨线、停驻、碰撞、超时）、`docs/04_TIME_AND_FIDELITY.md`（随机过程与传感器误差：IMU 偏置、漂移与比例误差）、`docs/DEVELOPER_PREVIEW.md`

## 背景

继续按基线文档梳理功能面后，发现两处「文档已描述、实现未覆盖」的非阻塞缺口：

1. `docs/03_WORLD.md` 将「跨线」列为版本化实验任务事件条件之一，但 `MissionRuleType` 仅有进入区域/离开区域/区域停留/超时/碰撞，缺少跨线规则。
2. `docs/04_TIME_AND_FIDELITY.md` 要求 IMU 理想测量由运动状态推导并叠加偏置、漂移与比例误差；现有 `ImuSensorConfig` 已含陀螺固定偏置、OU 偏置、加速度/陀螺白噪声与突发丢失，但缺少比例误差（scale error）与加速度计固定偏置。

两项均不需要官方规则、实测标定或实车参数，可在显式实验/未标定边界内补齐，不触碰 A11/A12 的 BLOCKED 状态。

## 决策

### 1. 任务跨线规则 `cross_line`（实验规则，非官方判罚）
- `MissionRuleType` 新增 `kCrossLine = 6`；`MissionRule` 新增世界平面线段端点字段 `line_start_x_m/line_start_y_m/line_end_x_m/line_end_y_m`。
- Mission JSON schema v1 规则新增可选字段 `line_start_m: [x, y]` 与 `line_end_m: [x, y]`（米，世界 XY 平面）；`cross_line` 规则必须提供两字段，且端点必须有限、线段非退化（长度 > 0）；非 `cross_line` 规则出现这两个字段显式拒绝；`duration_ns` 仍只允许 stay/timeout；`repeat`、`event_label` 与 `on_recovery` 对跨线规则沿用既有语义。
- `MissionEngine` 跨线语义：
  - 无方向（任意方向穿越均触发），仅当相邻两次**有效**位姿的移动线段与规则线段相交（含端点，t/u ∈ [0,1] 容差 1e-12）且位于规则线段两侧时触发一次；首次有效位姿仅用于锚定侧别，不触发。
  - 位姿恰好落在规则直线（侧别为 0）时保持上一次明确侧别，待后续明确位于另一侧的有效位姿再判定穿越（移动线段自线上点出发时同样要求与规则线段相交）。
  - `virtual_pose_valid == false`（定位失效 / Invalid Display）时进入 Unknown 间隙，不更新侧别、不累积虚假穿越；恢复后默认 `on_recovery: "suppress"`（仅重新锚定侧别，不因失联前后侧别不同而伪造穿越），可选 `on_recovery: "trigger"` 在「上一有效位姿 → 恢复位姿」重构线段确实穿越规则线段时触发（沿用 FRS-61 保守默认）。
  - `repeat=false` 触发一次后不再触发；`repeat=true` 每次穿越均可触发；`reset()` 清空侧别与位姿历史。
- 集成：`WorkbenchController` 任务事件日志与 Manifest `metadata.mission.rules` 记录 `type: "cross_line"` 及 `line_start_m/line_end_m`；`fogrescue_resim` 解析并按相同字段重建（重仿真对比与事件归一化沿用既有路径）。
- 边界：跨线仅记录客观实验事件，不提供官方停止线/区域计分语义、方向约束、压线容差宽度或车辆轮廓（仍以参考点位置判定）；不是正式裁判规则。

### 2. IMU 比例误差与加速度计固定偏置（未标定实验模型）
- `ImuSensorConfig` 新增：
  - `accel_scale_error` / `gyro_scale_error`：无量纲乘性比例误差，`measured = ideal * (1 + scale_error) + bias + disturbance + noise`；要求有限且 `> -1`（保持测量符号，默认 0 关闭，0 时与原模型逐位一致）。
  - `accel_bias_forward_mps2` / `accel_bias_left_mps2` / `accel_bias_up_mps2`：车体系加速度计固定偏置（m/s²），在比例缩放后、共享源扰动与白噪声之前叠加；默认 0。
- 应用顺序：加速度计三轴（前向加速度、向心加速度 `v·ω`、重力）先乘 `(1 + accel_scale_error)` 再加固定偏置；陀螺偏航角速度先乘 `(1 + gyro_scale_error)` 再加 `gyro_bias_radps`、OU 偏置、共享源扰动与白噪声。比例误差不缩放噪声/扰动/偏置项。
- 校验：非有限值或 `scale_error <= -1` 在 `SensorSuite` 构造时抛 `std::invalid_argument`。
- 集成：Manifest `run_config.sensors.imu` 记录五个新字段，`fogrescue_resim` 解析重建并保持同算法确定性复现；字段均为未标定工程假设，默认值保持旧实验行为不变。

## 验证

- Windows MSVC Debug 构建 + CTest 52/52 PASS（含 `core.mission` 跨线穿越/端点在段内/线段外/方向无关/重复/线上点/定位失效恢复 suppress 与 trigger/复位/JSON 校验/构造校验；`core.sensors` 比例误差与加计偏置精确值、默认逐位一致、非法配置拒绝；`core.workbench` 跨线任务事件与 Manifest 字段；`core.resimulation` 跨线与 IMU 字段重建及确定性复现）。
- Windows MSVC Release、WSL `linux-gcc-debug`、图形工作台构建与自动冒烟、`tools/lint_cpp.py`、`tools/check_docs.py`、`tools/verify_baseline.py`、review rules 门禁：见验证报告。

## 后果与已知限制

- 跨线判定使用参考点位姿与 `MissionEngine::update` 的离散采样相邻位姿；在两次采样之间多次往返穿越、或绕过线段端点附近时只按相邻有效采样线段几何判定；不建模车辆宽度、压线、方向或官方停止线/区域协议。
- `on_recovery: "trigger"` 的跨线触发基于失联前最后有效位姿与恢复位姿的直线重构，失联期间真实轨迹未知，仍属于配置化实验语义。
- IMU 比例误差为全局单轴标量（不区分三轴各自增益/非正交/温度漂移）；加速度计偏置为固定偏置（无 OU 漂移/随机游走）；未增加陀螺/加速度计交叉轴灵敏度、非线性和实测标定；A11/A12 仍 BLOCKED。
