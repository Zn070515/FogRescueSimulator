# ADR-015: W6 车辆边界占位与 W7 实验任务事件引擎

- **日期**：2026-12-14
- **状态**：Accepted（W6 接口边界与未标定测试替身；W7 实验任务规则切片；A11/A12 仍 BLOCKED）
- **关联**：`docs/03_WORLD.md`（车辆接口边界、实体与任务规则）、`docs/08_DELIVERY_AND_TESTS.md`（W6、W7、A11/A12）、`docs/09_OPEN_QUESTIONS.md`

## 背景

按文档工作包顺序，W6 需要车辆参数、轴距、舵机映射与指令语义确认后才能实现真实运动闭环与标定；当前这些资料未确认，A11/A12 必须保持 BLOCKED，不得用测试替身宣称通过。文档同时允许提供明确命名的 `TestPoseProvider` / `TestVehicleStub` 验证投影、时序与指令链，并要求工作台醒目标记未标定。W7 则包含任务与实验规则扩展，但正式任务顺序/计分/判罚未知，只能实现版本化实验事件规则，不冒充官方规则。

## 决策

1. **车辆接口边界（`core/vehicle`）**：
   - 定义中性 `IVehicleModel`：`model_id()`、`calibration_status()`、`is_calibrated()`、`on_reset(pose)`、`step(time_ns, dt_ns, active_command, pose)`；
   - `TestPoseProvider`：脚本/人工位姿采样（按时间排序、取不晚于当前时刻的最近位姿），忽略指令，用于投影与时序测试；`model_id="TestPoseProvider"`、`calibration_status="UNCALIBRATED_TEST_POSE_PROVIDER"`、`is_calibrated=false`；
   - `TestVehicleStub`：显式非物理指令链测试替身，仅按 `effective_speed * test_speed_scale * dt` 沿当前朝向平移，忽略转向，不模拟车辆动力学；`model_id="TestVehicleStub"`、`calibration_status="UNCALIBRATED_NON_PHYSICAL_TEST_STUB"`、`is_calibrated=false`；配置非有限值拒绝；
   - `SimulationRuntime` 增加可选 `RuntimeConfig::vehicle`（默认空，不改变既有行为）：构造/reset 调用 `on_reset` 恢复初始位姿；每步在有效指令收集后用最新有效指令（sample-and-hold）调用 `step`，并通过 `SimulationSession::set_vehicle_pose` 提交到权威物理状态与不可变快照；reset 清空 active command 与运行时车辆状态；
   - `SimulationRuntime` / `WorkbenchTelemetry` / 实验元数据暴露 `vehicle_model_id`、`calibration_status`、`vehicle_calibrated`，确保界面/导出醒目标记未标定。
2. **实验任务规则引擎（`core/mission`）**：
   - schema v1 严格 JSON：`schema_version`、`id`、`status`、`rules[]`；规则类型 `enter_zone` / `exit_zone` / `stay_in_zone` / `timeout`，支持 `zone_entity_id`（进入/离开/停留）、`duration_ns`（停留/超时）、`event_label`、`repeat`；
   - 校验规则 id 唯一、区域实体存在且水平范围为正、类型与字段组合合法、无未知字段；
   - 区域判定使用场景实体的旋转外接矩形（位置中心 + yaw + extent_x/y 半宽）；停留计时在连续位于区域内累计，重复规则支持周期触发；超时从 `reset(start_ns)` 起算，重复规则按周期触发；
   - `MissionEngine::update(now_ns, pose)` 返回新事件并记录历史，`reset` 清空事件并重设起始时间；
   - 示例 `config/missions/demo_fog_rescue_experimental.json` 标注 `experimental_not_official`，不包含正式计分/判罚。

## 后果与验证

- 测试替身与未标定状态通过接口、遥测与元数据显式暴露；W6 真实车辆闭环/标定（A11/A12）仍为 **BLOCKED**，未以 TestVehicleStub 宣称验收通过。
- 任务规则为实验性质，可用于场景事件记录与后续工作台集成；正式规则适配仍待官方资料。
- 本地验证见 `docs/reports/2026-12-14-w6-w7-vehicle-mission-slice.md`：Windows 27/27 tests passed（`core.vehicle` 68 checks、`core.mission` 62 checks）；WSL Sanitizer 23 passed，4 skipped。
- 已知限制：未实现真实车辆动力学/标定与舵机映射；`MissionEngine` 尚未接入 `SimulationRuntime`/工作台自动驱动与 `VirtualState.mission_events_recorded` 更新；未实现官方赛事规则适配；未实现多区域/跨线/碰撞等其他任务条件。
