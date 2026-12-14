# ADR-016: 世界集成冲刺——步进事务因果性、世界语义与有界事件流

- **日期**：2026-12-14
- **状态**：Accepted（修复 P0/P1 审核项；光学/屏幕/拍屏链路与相关噪声世界接线仍待后续）
- **关联**：`docs/03_WORLD.md`、`docs/04_TIME_AND_FIDELITY.md`、`docs/05_INTEGRATION.md`、`docs/08_DELIVERY_AND_TESTS.md`、[ADR-013](013-workbench-core-experiment-log.md)、[ADR-015](015-vehicle-boundary-and-experimental-mission-engine.md)

## 背景

对 `0bbafc07` 的深度审核发现：车辆步进存在时间因果错误（新指令提前影响已过去的物理区间）；示例场景把虚拟道路/边界/二维码标牌归入 Physical World；`MissionEngine` 未进入世界更新循环；车辆位姿未驱动渲染相机；运行时历史记录与任务事件无界增长；异步执行与动态库热重载存在并发卸载风险；控制指令缺少乱序与 NaN/Inf 防护；转向噪声未区分指令语义单位；SimClock/任务超时存在溢出边界；实验回放不支持跨会话时间定位；量化转换在浮点域限幅前调用 `llround`。

## 决策

1. **步进事务与时间因果性**：
   - `SimulationRuntime::step_physics()` 按 `[t, t+dt)` 使用上一时刻已生效指令积分车辆；随后计算任务事件并通过 `SimulationSession::step_physics_with_state` 原子提交车辆位姿与 `VirtualState.mission_events_recorded` 并发布不可变快照；最后才处理 `t+dt` 到期的观测交付、算法执行和有效指令收集，新指令仅用于下一个积分区间。
   - `TestPoseProvider` 按目标时刻采样脚本位姿；`TestVehicleStub` 仍为明确未标定非物理替身。
2. **双世界实体归属与交互语义**：
   - 纠正示例场景：道路、边界、二维码标牌、虚拟实体、雾区属于 Virtual World；仅真实障碍属于 Physical World。
   - 场景 schema 强制上述 kind/layer 一致性，禁止 virtual 实体设置 `collidable`（物理碰撞）；补充可选字段 `virtual_collidable`、`sensor_visible` 与查询方法 `physical_collision()/virtual_task_collision()/vehicle_camera_visible()/distance_sensor_visible()`（保留既有字段兼容）。
3. **世界更新闭环**：
   - `RuntimeConfig::mission` 可选接入 `MissionEngine`；每步在提交前按 `t+dt` 位姿评估任务规则，事件计数写入权威 `VirtualState`，并通过 `RuntimeEventCallbacks::on_mission_event` 流式通知工作台（记录 `mission_event` 事件与元数据）。
   - 新增 `vehicle_camera.hpp` 的 `VehicleCameraMount`/`camera_pose_from_vehicle_pose`，渲染闭环演示由快照车辆位姿驱动相机并输出 `pose_trace.csv`；继续显式标记未标定并保留 BLOCKED/A11/A12 结论。
4. **有界事件流与回放会话语义**：
   - `RuntimeHistoryConfig` 为观测/调试/时序/有效指令/错误历史设置容量（默认 4096/256），满时丢最旧并计数；新增单调总量计数器与 `history_dropped_count()`。
   - `RuntimeEventCallbacks` 同步流式回调，`WorkbenchController` 改为回调记录，不再依赖增长中的运行时向量；`MissionEngine` 保留事件有界并提供 total/dropped。
   - 实验事件增加 `session_generation`，JSON/CSV 导出与加载支持；`ExperimentReplay::for_generation(generation)` 提供会话内仿真时间定位，全局记录顺序仍由原日志/重放保持。
5. **控制、噪声与时间/数值边界**：
   - `CommandChannel` 拒绝旧序号（`out_of_order_rejected_count`）与非有限/未知转向语义命令（`invalid_rejected_count`），`SimulationRuntime` 记录拒绝错误；车辆替身/位姿 provider 拒绝非有限输入。
   - `CommandNoiseConfig` 拆分 `steering_sigma_rad`（前轮角）/`steering_sigma_yaw_rate_rad_per_s`/`steering_sigma_servo_shaft_rad`，按 `SteeringKind` 选择单位，零 sigma 不消耗随机流。
   - `SimClock` 改为显式 `current_ns_` 并检查 step/advance 溢出；`MissionEngine` 超时与停留计时使用受检/无符号差值。
   - `TfliteModelAlgorithm` 输入量化先在浮点域限幅后 `llround`，分类/检测输出与 YOLO 解码拒绝非有限值。
   - `DynamicAlgorithm` 增加互斥保护 `on_init/on_step/on_reset/on_shutdown/reload`，热重载等待执行中的插件调用完成后再卸载旧库；`library_path()` 返回副本。

## 后果与验证

- 修复了审核中的时间因果、世界归属、任务未接线、无界历史、热重载并发、乱序/NaN 指令、转向噪声量纲、时间/量化边界与跨会话回放问题。
- 本地验证见 `docs/reports/2026-12-14-world-integration-fidelity-sprint.md`：Windows 27/27 tests passed；WSL ASan/UBSan/LSan 23 passed 4 skipped；渲染闭环演示重建并 `verify_closed_loop.py` PASS（含相机随位姿移动的 pose_trace 校验）。
- 仍未完成（明确保留）：独立虚拟摄像机/显示屏/拍屏相机完整链路、真实雾区遮挡、光学畸变/摩尔纹/曝光、OU/共享协方差噪声接入执行器/环境扰动、图形化工作台、完整世界回放重建、正式规则/实车模型/标定（A11/A12 BLOCKED）。
