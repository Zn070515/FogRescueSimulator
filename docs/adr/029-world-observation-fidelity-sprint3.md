# ADR-029: World & Observation Fidelity Sprint III（定位入画面、多速率传感器、几何一致性与控制权隔离）

- **日期**：2026-12-15
- **状态**：Accepted（P0/P1 切片已实现并有回归测试；实车/真实光学与传感器标定 A11/A12 仍 BLOCKED）
- **关联**：`docs/03_WORLD.md`、`docs/04_TIME_AND_FIDELITY.md`、`docs/06_WORKBENCH.md`、`docs/08_DELIVERY_AND_TESTS.md`、[ADR-021](021-observation-causality-and-fidelity-sprint2.md)、[ADR-022](022-active-algorithm-and-world-sensor-slice.md)、[ADR-024](024-offboard-localization-chain.md)、[ADR-025](025-entity-paths-and-collision-events.md)、[ADR-026](026-fog-attenuated-range-sensors.md)

## 背景

Sprint II/前序切片引入了观测因果链、动态实体、多传感器与独立场外定位，但组合后仍存在子系统间语义不一致：

- 场外定位测量只进入 `ObservationBundle.localization`，比赛显示/车载相机仍直接使用真值位姿；且测量默认暴露给进程内算法。
- `SensorSuite::update()` 只返回当前物理步新产生的采样，非采样步会清空缓存；编码器以末端速度乘整个采样周期累计里程。
- 算法只由图像交付触发，IMU/编码器/雷达/ToF 到期不会独立触发算法；C ABI v1 不携带传感器数据。
- 碰撞与距离传感器都把实体近似为包围圆，长条边线误判且忽略障碍高度。
- 距离传感器的“雾衰减”直接读取虚拟场景 `kFogZone`，混淆虚拟雾与物理大气传播。
- 算法热切换只隔离对象生命周期，不隔离旧结果、旧排队命令与旧有效指令。

## 决策

### 1. 场外定位接入虚拟相机/比赛显示（FRS-13/14）

- 新增 `PhysicalToVirtualTransform` 与 `map_physical_pose_to_virtual()`（默认恒等映射，不假定官方比例）。
- `WorldRenderer` 配置 `use_measured_vehicle_pose` 与 `vehicle_pose_transform`；通过有界、按时间排序的 `record_measured_vehicle_pose()` 记录已映射到 VirtualFrame 的有效定位测量。`kCompetitionDisplay`/`kVehicleCamera` 在渲染事件时刻查询 **不晚于事件时刻** 的最新测量（零阶保持，绝不使用未来测量）；开发者/裁判视图保留真值。`RenderedImage` 记录 `measured_pose_used` 与 `pose_sample_time_ns`。
- Workbench 在启用定位时把 `latest_localization()` 的有效样本映射后写入 renderer（构造、单步、重置均同步）；状态 JSON `latest_display` 导出上述字段。
- `RuntimeConfig::expose_localization_to_algorithm` 默认 `false`；未显式实验开启时，定位测量不进入算法 `ObservationBundle`，仅保留 `latest_localization()` 供遥测/显示链路使用。

### 2. 传感器最新采样缓存、真实编码器积分与物理雾语义（FRS-15/16/22）

- `SensorSuiteOutput` 增加 `imu_fresh`/`encoder_fresh`/`range_fresh`；各设备维护最新有效采样缓存（含 `sample_time_ns`、`delivery_time_ns`、`valid`），物理步之间不清空。`SensorSuiteConfig::max_sample_age_ns > 0` 时过期样本标记 `valid=false`。
- 编码器每个物理步按权威位姿增量积分左右轮行程（含 `track_width_m` 转向差速），采样时按键 ticks 量化并计算区间平均速度；采样周期只影响交付/量化节拍，不改变累计距离。
- `RangeFogConfig` 重命名为 `AtmosphericFogConfig`（字段 `atmospheric_fog`，保留旧类型别名）；模型作用于显式物理大气光程 `exp(-extinction_per_m * path_m)`，**不再读取虚拟场景 `kFogZone`**。虚拟雾仅影响渲染光学，设备 dropout 仍由独立配置表达。

### 3. 多速率算法调度与 C ABI v2（FRS-17、ABI v2）

- `RuntimeConfig::sensor_triggered_algorithm` 开启后，若本步有传感器新采样且没有 Camera 帧交付，Runtime 以无帧 `ObservationBundle`（携带缓存的 IMU/编码器/距离样本）调用一次算法，计入 `sensor_triggered_algorithm_steps`；视觉丢帧不再自动导致独立传感器决策停顿。同步/异步 worker 走同一调度路径。
- C ABI 头文件新增向后兼容的 v2：`FOGRE_ALGORITHM_ABI_VERSION_V2 = 2`、`fogre_algorithm_get_ops_v2`、`fogre_observation_view_v2_t` 与 `fogre_algorithm_ops_v2_t`，传递可选帧、IMU、编码器、距离传感器样本；v1 结构与入口保持不变。`CAlgorithmAdapter` 支持两版构造；`DynamicAlgorithm` 加载时优先 v2 入口，缺失时回退 v1。未经规则确认不通过 ABI 暴露场外定位。

### 4. 统一世界几何查询（FRS-18/21）

- 新增 `core/geometry.hpp/.cpp`：`ray_entity_hit_distance()`（水平射线 vs 旋转 OBB/圆柱 + 垂直区间高度检查）与 `circle_vs_entity_xy()`（车辆圆包络 vs 实体真实 2D 轮廓与穿透深度）。
- `CollisionDetector` 使用运行时位姿/朝向与统一几何查询，长条边线 (2.8m×0.05m) 不再被放大为半径 1.4m 的包围圆；距离传感器共用同一查询并考虑 `mount_height_m` 与实体 `extent_z_m` 高度范围。车辆包络仍为未标定圆半径假设。

### 5. 控制权 epoch 与切换隔离（FRS-19/20）

- `RuntimeConfig` 增加 `algorithm_epoch_provider` 与 `ControlHandoffBehavior{kStop,kHold}`（默认 `kStop`）。Runtime 每步推进前同步 epoch；变化时丢弃 pending worker 任务/已完成结果、目标时序队列与命令通道待生效旧命令；后续旧 epoch 结果（异步/目标时序）按 stale 丢弃并计入 `epoch_discarded_results`。
- `kStop` 明确注入零速/零转角生效指令，避免切换至纯感知模型后隐式延续旧算法运动；`kHold` 提供显式实验保持策略。`CommandChannel` 增加 `discard_pending()`。
- Workbench 以 `AlgorithmSlot::switch_count()` 作为 epoch provider，算法切换自动触发上述隔离。

### 6. 工作台任务/路径/多速率配置接入（FRS-24）

- `WorkbenchSessionConfig` 增加 `mission`、`vehicle_pose_transform`、`sensor_triggered_algorithm` 并接入 Runtime/Renderer。
- Workbench CLI 新增 `--mission=<path>`（版本化任务 JSON，按场景校验）、`--entity-path=<id>=<speed>,<loop|pingpong>,<x1>,<y1>,...`（显式实体路径配置）与 `--sensor-triggered=on|off`（需配合 `--sensors=on`）。
- Workbench 遥测/状态 JSON 导出 `sensor_triggered_algorithm_steps`、`control_handoffs`、`epoch_discarded_results`、`atmospheric_fog_*` 与 `latest_display.measured_pose_used/pose_sample_time_ns`。

## 理由

- 端到端链路与 `docs/03_WORLD.md`、`docs/04_TIME_AND_FIDELITY.md` 对齐：定位误差真实进入视觉输入且保持时间因果性。
- 缓存与积分修正消除与真实参数无关的基础错误；多速率调度与 ABI v2 允许 C 主力比赛工程使用 IMU/编码器/雷达/ToF。
- 统一几何查询避免碰撞与测距各自维护不一致近似；分离虚拟雾与物理介质避免把赛题视觉雾误当成实体介质。
- epoch/控制权切换防止旧控制器结果和运动指令污染新控制器。

## 替代方案

- 直接把定位测量写回 `WorldState.physical.vehicle_pose`：违反世界唯一权威与测量/真值分离，拒绝。
- 在渲染器内隐含读取 Runtime 全局定位单值：会破坏时间因果性（早期刷新事件可能看到未来测量），改为带时间戳历史查询。
- 编码器使用采样端点速度乘全周期：简单但已证明在变速/间歇运动下错误，拒绝。
- 只扩展 C ABI v1 结构体：会破坏已有插件 ABI，拒绝；采用 v2 新入口并保留 v1。
- 以更大包围圆/包围盒统一所有实体：仍无法表达长条与高度，拒绝。

## 后果与已知限制

- A11（真实车辆闭环）与 A12（真实性标定）仍 BLOCKED；车辆碰撞包络、传感器噪声/安装参数与定位误差参数仍为未标定实验假设。
- 距离传感器仍使用水平射线与单高度切片，未做完整 3D 网格/多径/材质反射；静态雾区几何与物理大气模型已解耦但无实测系数。
- 显示在首个有效定位样本前回退到快照位姿（启动退化窗口），已在渲染结果中标记 `measured_pose_used=false`；后续应研究初始位姿规则确认。
- C ABI v2 仅开放帧/IMU/编码器/距离传感器；场外定位坐标仍未通过 ABI 暴露（需规则确认）。
- 异步 worker 仍有受信任代码无法强制终止的界限；完整场景编辑器/实验回放/发布打包仍为后续缺口。
