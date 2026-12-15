# ADR-024: 独立场外定位链路（历史位姿延迟测量、噪声/漂移与独立写通道）

- **日期**：2026-12-15
- **状态**：Accepted（实验/未标定模型）
- **关联**：`docs/03_WORLD.md`、`docs/04_TIME_AND_FIDELITY.md`、[ADR-022](022-active-algorithm-and-world-sensor-slice.md)、[ADR-023](023-unified-async-workspace-service.md)

## 背景

`docs/03_WORLD.md` 明确要求：“场外定位使用历史真实位姿生成测量位姿；测量状态与真值状态不共享写入通道。” `docs/04_TIME_AND_FIDELITY.md` 的端到端链路也包含“真实位姿 → 定位采样与误差 → 位姿通信”。此前 Runtime 已具备 IMU/编码器/ToF/雷达实验传感器契约，但没有独立定位采样链路和带延迟的历史位姿测量，算法观测中也没有定位测量字段。

## 决策

### 1. 数据契约与配置

新增 `include/fogrescue/core/localization.hpp`：

- `LocalizationSample`：`sample_time_ns`（产生测量样本的仿真时刻）、`source_time_ns`（被测量的历史真值位姿时间戳）、`valid`、`x_m`/`y_m`/`yaw_rad`。
- `LocalizationConfig`（全部为实验/UNCALIBRATED 工程假设）：
  - `enabled`、`period_ns`、`latency_ns`；
  - 位置/航向白噪声 sigma、固定偏置；
  - 位置/航向 OU 时间相关漂移（`position_drift_ou_sigma_m`、`yaw_drift_ou_sigma_rad`、`drift_ou_tau_s`）；
  - `dropout_probability`。
- 配置校验：周期必须为正、延迟非负、sigma 有限非负、偏置有限、tau 有限为正、dropout 在 [0,1]。

### 2. `LocalizationPipeline`

- `observe(time_ns, pose)` 记录有界（65536 条）权威历史位姿；`reset(start_ns, initial_pose)` 清空历史、重置采样时刻与 OU 漂移。
- `update(now_ns)` 按周期到期生成样本：取 `target = now_ns - latency_ns`，在历史位姿间线性插值（yaw 走最短角差）；目标早于最早历史时钳制到最早记录。正延迟下不会使用当前或未来真值位姿。
- 在历史位姿上叠加固定偏置、OU 漂移与白噪声；使用命名随机流（`localization_noise_x/y/yaw`、`localization_drift_x/y/yaw`、`localization_dropout`）保证同种子可复现。
- 丢包时仍按采样节拍返回 `valid=false` 样本；禁用配置不产生样本。
- 输出只作为测量数据返回，不修改真值位姿或任何 `WorldState` 字段。

### 3. Runtime 与观测集成

- `RuntimeConfig` 新增可选 `localization`；Runtime 构造/Reset 时使用当前会话 RNG 创建并重置 `LocalizationPipeline`，初始位姿来自权威快照。
- 每步提交权威世界状态后，Runtime 记录当前真值位姿历史并更新定位管线；最新样本通过 `latest_localization()` 暴露，并作为 `ObservationBundle.localization` 附加到同步/异步算法观测。
- Runtime Reset 清除最新定位样本并重建管线；真值 `PhysicalState.vehicle_pose` 保持权威不变，测量状态与真值状态分离。
- C ABI v1 未扩展定位字段，既有插件保持兼容（仅进程内 `ObservationBundle` 可选字段）。

### 4. Workbench 与验证

- CLI 新增 `--localization=on|off`，启用实验默认配置（20 ms 周期、40 ms 延迟、位置/航向白噪声、OU 漂移、2% 丢包）。
- 状态 JSON 导出 `localization`（valid/sample_time_ns/source_time_ns/x_m/y_m/yaw_rad）与 `localization_calibrated=false`；遥测面板显示定位行。
- `verify_workbench_gui.py` 新增 `--expect-localization`，校验样本存在、valid、有限值、未标定标记以及 `source_time_ns <= sample_time_ns <= sim_time_ns`。
- 新增 `core.localization` 测试：理想延迟使用历史位姿而非当前真值、历史位姿插值、固定偏置、白噪声+OU 漂移同种子确定性、dropout、配置校验/Reset、Runtime 观测附加与真值位姿不被回写、Reset 清理与重建。

## 后果与限制

- 算法首次可以通过合规观测获得带延迟/噪声/漂移/丢包的独立定位测量，且该测量不会污染权威真值世界状态；为后续定位融合与虚实同步提供独立链路。
- 当前为未标定实验模型：延迟、噪声、偏置、OU 漂移与丢包均为工程假设；未做 IMU/编码器/雷达融合、地标/二维码定位或场外-桌面虚实坐标同步，也不包含独立通信协议/丢包重传模型。
- 历史位姿插值为线性、航向最短角差；历史容量有界；测量样本在所有观测交付间保持最近值（与既有传感器保持策略一致）。
- 真车运动学闭环（A11/A12）、完整动态行人/碰撞、C ABI 传感器/定位传输仍待后续。
