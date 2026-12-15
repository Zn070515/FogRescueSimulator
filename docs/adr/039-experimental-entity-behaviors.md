# ADR-039: 实验性动态实体行为（路点停留与让行车辆）

- **日期**：2026-12-15
- **状态**：Accepted
- **关联**：`docs/03_WORLD.md`、`docs/04_TIME_AND_FIDELITY.md`、[ADR-029](029-world-observation-fidelity-sprint3.md)、[ADR-034](034-developer-preview-and-experimental-scenes.md)、[ADR-036](036-offline-resimulation-and-branch-execution.md)

## 背景

`EntityDynamicsEngine` 此前仅支持常速度运动与纯时间函数的闭合循环/往返路点路径；动态行人无法在路口停留、等待车辆通过或在车辆接近时让行，限制了交叉口/走廊场景的任务与避障算法测试。官方行人/交通规则尚未明确，不能假装实现完整行为机或官方规则，因此需要显式版本化的实验行为配置、确定性逐步推进与可重仿真重建。

## 决策

### 1. 行为配置与严格 JSON 加载
- `include/fogrescue/core/entity_dynamics.hpp` 新增：
  - `EntityBehaviorMode { kDwellPatrol=1, kYieldToVehicle=2 }`；
  - `EntityBehaviorSpec { entity_id, waypoints(>=2), speed_mps, path_mode, behavior, dwell_times_s, start_delay_s, yield_distance_m, resume_delay_s }`；
  - `EntityDynamicsConfig::behaviors`（保持原 `motions`/`paths` 兼容）。
- 校验：非空唯一 entity_id、至少两路点且相邻不重合（loop 闭合段也需 >0）、speed>0、dwell 为空或每路点一项且 >=0、start_delay/resume_delay/yield_distance >=0；`yield_to_vehicle` 必须 `yield_distance_m>0`，`dwell_patrol` 禁止非零 yield 距离；同一实体不得同时配置 motion/path/behavior；behavior 目标实体必须存在于场景。
- 新增严格加载器 `load_entity_behaviors_from_json/file()`：schema_version=1、status 非空、behaviors 非空数组、未知字段拒绝、点位 `[x,y]`/`[x,y,z]` 有限数、重复 entity_id 拒绝；抛出带路径上下文的 `std::invalid_argument`。

### 2. 确定性逐步行为引擎
- 新增 `EntityDynamicsEngine::update_step(TimeNs, DurationNs dt_ns, Pose2D const& vehicle_pose)`（Runtime 使用）：`dt_ns` 必须非负；`dt_ns==0` 只返回当前行为状态不推进。
- 行为实体状态保存于引擎内部（路径进度、start/dwell/yield 计时、yield 标志），`reset(start_ns)` 重置到初始路点与 start_delay。
- 步进语义：
  - `start_delay_s`：先消耗起始等待，再处理剩余步长；
  - `kYieldToVehicle`：每步先以当前行为位姿与权威车辆位姿的平面距离判断；距离 <= `yield_distance_m` 时暂停并刷新 `resume_delay_s`；车辆离开后需连续等待 `resume_delay_s` 才恢复移动；暂停期间 dwelling 计时冻结；
  - `dwell_times_s`：到达 waypoint 事件时开始停留；停留可在同一步内消耗完剩余时间后继续移动，未消耗完则暂停至后续步；
  - 路点事件按 `loop`（含闭合段与回到 wp0 的环回事件）或 `pingpong`（正向与反向经过中间路点各一次，两端点折返）预生成；移动按段事件推进，保持精确位置/航向由既有 `path_pose` 计算；
  - 所有计时/推进基于固定物理步的仿真纳秒/秒，无 wall-clock 依赖，确定可重复。
- 既有纯函数 `update(TimeNs) const` 保持原 motion/path 语义；behavior 实体在该旧接口中按 `speed * elapsed` 普通路径求值（不包含 dwell/yield 状态），文档明确需用 `update_step()` 获得行为语义。
- Runtime 集成：构造与 reset 以 `dt=0` 初始化/复位行为状态；每个物理步以 `step_target`、`step_ns` 与这一物理步计算出的权威 `next_pose` 调用 `update_step()`，结果与其他实体一起原子提交到快照，因此碰撞/任务判定消费最新的行为实体状态。

### 3. Manifest、CLI 与重仿真
- `WorkbenchController` Manifest v4 `run_config.entity_dynamics.behaviors` 记录每个行为的 entity_id/behavior/path_mode/speed/waypoints/dwell_times_s/start_delay_s/yield_distance_m/resume_delay_s。
- `core.resimulation` 的 `parse_entity_dynamics` 解析并重建 behaviors；重仿真沿用同一固定步长与车辆位姿/命令/输入帧语义，确定性对比覆盖由行为引起的碰撞/任务事件。
- Workbench CLI 新增 `--entity-behaviors=<json>`（与 `--entity-path`/`--entity-velocity` 合并进 EntityDynamicsConfig，同一实体冲突在运行时显式报错）。
- 新增示例 `config/behaviors/exp_intersection_pedestrians.json`：pedestrian_1 使用 yield_to_vehicle 往返让行（含 dwell/start/resume），pedestrian_2 使用 dwell_patrol 循环巡逻停留；参数均标记 `experimental_not_official`。

## 后果与已知限制

- 该行为仅为两类显式脚本化实验行为（停留巡逻/遇车让行），不是完整行人行为模型：不含意图规划、社交力/避让、多人交互、信号灯/规则遵从或实体-实体碰撞物理响应；`yield_distance_m` 为实体参考点与车辆物理参考点的平面距离，未计入车辆/实体包围盒尺寸或传感器真实感知推理。
- 行为推进绑定固定物理步与调用顺序；直接调用无状态 `update(time)` 不会包含 dwell/yield 状态，只有 Runtime/`update_step` 路径具有完整行为语义；非固定 dt 调用结果依赖外部步长序列。
- 官方场景行为/行人规则未确认，示例中的停留/让行参数是未标定实验假设；A11/A12 保持 BLOCKED。
