# ADR-022: Active Algorithm Selection、异步执行与动态实体/传感器首个切片

- **日期**：2026-12-14
- **状态**：Accepted（优先级 1 主闭环替换 + 异步执行已打通；优先级 2 为动态实体状态与传感器契约/扰动接线首个切片，完整世界行为与传感器真实性仍待后续）
- **关联**：`docs/03_WORLD.md`、`docs/04_TIME_AND_FIDELITY.md`、`docs/05_INTEGRATION.md`、[ADR-021](021-observation-causality-and-fidelity-sprint2.md)

## 背景

审核建议下一步优先完成：
1. 导入的 C ABI 插件/模型成为 Runtime 主算法，统一 GUI/Runtime 算法执行，避免阻塞 UI；
2. `WorldState` 具备可演化实体状态，扩展 `ObservationBundle` 传感器契约（IMU/编码器/雷达/ToF），并将已有 OU/噪声随机过程接入设备扰动链。

## 决策

### 1. Active Algorithm Selection 与异步执行

- 新增 `core::AlgorithmSlot`（`include/fogrescue/core/algorithm_slot.hpp`）：线程安全的可替换 `IAlgorithm` 槽。
  - `replace()` 先初始化候选后端，成功后原子替换；初始化失败保留旧后端；
  - 旧后端通过 `Entry` 的 `shared_ptr` 生命周期延迟 `on_shutdown()`，确保异步 worker 在途 `on_step` 不会遇到卸载/销毁竞争；
  - 记录 `switch_count` 与 `active_id`。
- `WorkbenchSession` 改为持有 `AlgorithmSlot`，支持运行时主算法切换：
  - CLI：`--active-algorithm=demo|plugin|model`、`--algorithm-plugin=<path>`、`--model-*` 配置；`--algorithm-mode=sync|async` 选择 Runtime 同步确定性或后台异步 worker。
  - 激活失败安全回退 DemoVisionAlgorithm，并记录错误与 `active_algorithm` 事件。
  - UI：Model/Algorithm Workspace 增加 `Use Active` 按钮；顶部徽标显示当前活动算法；参数调参仅作用于 Demo 实例；状态下发 `active_algorithm_id/error/switch_count`。
  - 插件作为主算法时真实驱动车辆指令（sync 与 async 模式均验证 speed=0.4 指令生效）；模型后端可作为活动算法运行（分类模型不产生控制指令，属于感知输出）。
- 运行时异步 worker 继续由 `SimulationRuntime` 管理；本批完成的异步服务化覆盖活动主算法执行。Model/Algorithm Workspace 独立观察面板的 Auto-run 仍为同步调用（保留后续统一服务化）。

### 2. 动态实体运行时状态

- `WorldState` 扩展：`PhysicalState.entity_states` 与 `VirtualState.entity_states` 保存 `EntityRuntimeState`（entity_id、bottom-center 位置、yaw、active），静态 `SceneDefinition` 仍为初始/资产定义。
- 新增 `core::EntityDynamicsEngine`：从场景初始化全部实体运行时状态，按配置的常速度脚本运动确定性更新，输出 `EntityStateUpdate`；非有限速度拒绝。
- `SimulationSession::step_physics_with_state(..., EntityStateUpdate)` 将车辆位姿、任务计数与实体运行时状态原子提交到快照；新增 `set_entity_states` 用于初始/重置提交；`SimulationRuntime` 配置 `entity_dynamics` 后在构造与 Reset 时初始化/重置引擎。
- `WorldRenderer` 渲染场景时优先应用快照中的运行时实体状态（位置/yaw/active），使动态虚拟实体/障碍驱动所有视图；缺失状态时回退静态场景。
- Workbench CLI 支持 `--entity-velocity=<id>=<vx>,<vy>`；状态 JSON 导出当前物理/虚拟实体运行时状态，供验证与后续工作台使用。

### 3. 传感器契约与实验扰动链

- 新增 `core/sensors.hpp/.cpp`：
  - 数据契约：`ImuSample`（body 轴加速度/重力、yaw 角速度、时间戳/valid）、`EncoderSample`（左右距离/ticks/速度、时间戳/valid）、`RangeSensorSample` + `RangeDetection`（range/bearing，**不携带真值标签/地图**）、`SensorSuiteConfig`（均为实验/UNCALIBRATED 参数）。
  - `SensorSuite`：从权威快照/位姿轨迹与场景按周期派生理想测量并施加配置噪声：
    - IMU：由位姿轨迹差分速度/加速度/角速度，叠加固定偏置、白噪声以及通过 `OuProcess` 实现的陀螺偏置 OU 时间相关过程（独立随机流 `sensor_imu_gyro_ou`），加速度含重力；
    - 编码器：轮速差分（`track_width_m` 未标定默认 0），按 `ticks_per_meter` 量化累积 ticks/距离，可叠加速度噪声；
    - ToF/雷达：多波束射线与 `sensor_visible()` 实体包围圆在 XY 求交（优先使用运行时实体状态），按范围/波束角输出 range/bearing，支持距离/方位噪声与 dropout，不返回实体身份真值。
  - `SensorSuite::reset()` 清空轨迹/积分/到期时刻；Runtime Reset 后在新的会话 RNG 注册表上重建 suite。
- `ObservationBundle` 新增可选 `imu`、`encoder`、`range_sensors`（默认空，保持现有算法与 C ABI 兼容）；`SimulationRuntime` 在每步 commit 后更新传感器并将其附加到算法观测 bundle（同步与异步 worker 路径一致），提供 `latest_sensor_output()` 访问器。
- Workbench CLI `--sensors=on|off` 启用实验默认传感器套件（IMU/编码器/ToF/雷达）；遥测面板显示传感器状态，状态 JSON 导出最新 IMU/编码器/距离采样。

### 4. 测试

- 默认核心 CI 新增：
  - `core.algorithm_slot`：初始化、替换、失败保留旧后端、旧后端延迟 shutdown；
  - `core.entity_dynamics`：常速度运动、非有限输入拒绝、Runtime 原子提交与 Reset 复位；
  - `core.sensors`：理想 IMU/编码器/ToF 测量、`sensor_visible` 过滤、固定偏置/白噪声/OU 确定性复现、dropout、Runtime 向 ObservationBundle 附加传感器与 Reset 清理。
- 可选 GUI/Renderer 测试：
  - `core.workbench_logic` 增加 AlgorithmSlot 在 Demo/插件间切换验证（无 GL）；
  - GUI 自动验证覆盖活动插件同步/异步驱动车辆（speed=0.4、plugin DebugOutput 文本）、`--sensors=on --entity-velocity` 传感器与实体状态导出。

## 后果与限制

- 队友导入的 C ABI 插件现在可以作为 Runtime 主算法真实控制车辆，支持同步确定性或后台异步 worker 执行，且热替换失败不会中断旧算法；GUI 可通过 `Use Active` 切换插件/模型活动算法。
- 世界快照首次具备可演化实体状态；渲染器与距离传感器均消费运行时状态，`sensor_visible` 不再是未消费字段；IMU/编码器/雷达/ToF 数据契约与实验模型进入真实观测 bundle，OU 过程已实际接入陀螺偏置通道。
- 已知限制（保留）：
  - `EntityDynamicsEngine` 为简单常速度脚本运动，不含虚拟行人行为、实体碰撞/任务交互、场外定位与虚实同步；
  - 传感器模型为实验近似（包围圆、未标定噪声/偏置/安装参数、无雨雾对雷达/ToF 衰减、无共享源协方差接入设备、无执行器/地形扰动），A12 仍未标定；
  - 活动模型算法当前输出为感知 DebugOutput（分类模型不产生车辆控制指令），模型作为控制组件需组合算法；
  - Model/Algorithm Workspace 独立观察面板的 Auto-run 仍同步执行；统一异步工作台推理服务待后续；
  - C ABI v1 尚未传递 IMU/编码器/距离传感器数据（仅进程内 `ObservationBundle` 扩展），需要 ABI 版本化后对插件开放。
