# ADR-048: 传感器与随机过程真实性补齐（共享源设备扰动、突发丢失、随机游走与周期项）

- **日期**：2026-12-17
- **状态**：Accepted（扩展 [ADR-024](024-offboard-localization-chain.md)、[ADR-026](026-fog-attenuated-range-sensors.md)、[ADR-029](029-world-observation-fidelity-sprint3.md)、[ADR-045](045-audit-fixes-sprint.md)、[ADR-046](046-experiment-integrity-sprint.md)）
- **关联**：`docs/04_TIME_AND_FIDELITY.md`（随机过程表与共享源协方差要求）、`docs/DEVELOPER_PREVIEW.md`

## 背景

按 `docs/04_TIME_AND_FIDELITY.md` 的随机过程表核对功能面，发现以下文档已规定但实现缺失或仅部分覆盖：

1. **共享源协方差设备扰动**：`CorrelatedGaussianSource` 已有并通过单元测试，但未接入任何真实设备模型；传感器各通道只有独立白噪声，不能满足「多轴/设备共享物理扰动时使用显式共同源与半正定协方差矩阵」。
2. **异常/突发/丢失**：传感器仅距离/定位存在逐次 Bernoulli 丢弃，没有「概率进入、持续时间、恢复机制」的状态机，且 IMU/编码器完全没有丢失语义。
3. **随机游走与周期项**：文档随机过程表列出 `increment = q * sqrt(dt) * xi` 的随机游走与周期项，但核心库没有对应可复用过程，定位链路只有 OU 漂移。

这些均为核心保真度能力，不依赖官方规则或车辆参数，可全部标记为未标定实验模型补齐。

## 决策

### 1. 通用随机过程（`core/ou_noise`）
- `PeriodicTerm` / `PeriodicTermConfig{amplitude, frequency_hz, phase_rad}`：`amplitude * sin(2π f t_s + phase)`，幅值/频率非负且有限、相位有限；零幅值为精确恒等。
- `RandomWalkProcess` / `RandomWalkConfig{q}`：`increment = q * sqrt(dt_s) * xi`；`q` 有限非负；`dt == 0` 或 `q == 0` 返回当前值且不消耗随机数（与 OU/高斯通道一致）；负 `dt` 抛 `std::invalid_argument`。
- `BurstFaultModel` / `BurstFaultConfig{enter_probability, fault_duration_ns, recovery_delay_ns}`：`Healthy → Fault → Recovering → Healthy` 状态机；健康样本按概率进入 Fault，Fault 期样本丢失（`on_sample` 返回 true），故障持续结束后样本恢复有效并进入 Recovering 冷却（期间有效但不允许再次进入故障），冷却结束后回到 Healthy；`enter_probability == 0` 恒健康且不消耗随机数；所有时间加法饱和防溢出；`reset()` 回到 Healthy。
- 验证：概率、持续时间、冷却、零概率无 RNG、零时长单样本故障、最大时间戳饱和、随机游走统计方差 `q²·T` 与固定种子可复现。

### 2. 传感器共享源设备扰动与突发故障（`core/sensors`）
- `SensorDisturbanceChannel` 定义 8 个显式通道（各自单位）：IMU 三轴加速度（m/s²）、IMU 偏航陀螺（rad/s）、编码器左右速度（m/s）、距离偏移（m）、距离方位偏移（rad）。
- `SensorSharedDisturbanceConfig{enabled, period_ns, covariance}`：8×8 对称半正定协方差（直接经 `CorrelatedGaussianSource` 检验对称/PSD/有限）；共享扰动在固定周期网格上采样并保持（sample-and-hold），更新跨越多个周期时逐周期抽取，采样序列与物理步长无关；共享扰动与各设备独立噪声随机流分离；零/错误维度/非对称/非 PSD 配置在构造时显式拒绝。
- IMU/编码器/各距离传感器配置增加 `BurstFaultConfig burst_fault`（默认禁用）：构造时按需创建独立命名随机流；故障期 IMU/编码器样本仍按节拍产出但 `valid=false`，距离样本 `valid=false` 且无检测；故障结束样本自动恢复有效；`reset()` 复位故障状态机与共享扰动状态/调度；无效配置即使设备禁用也拒绝。
- `SensorSuite` 应用映射：IMU 加 `[0..3]`；编码器速度加 `[4..5]`（里程/刻度仍由真实运动积分，不受速度扰动影响）；距离检测加 `[6..7]`。
- Manifest v4 `run_config.sensors` 记录共享扰动配置与各设备 `burst_fault`，`fogrescue_resim` 重建（旧日志缺省字段默认为禁用/零值）。

### 3. 定位链路补齐（`core/localization`）
- `LocalizationConfig` 新增：
  - `position_random_walk_q_m_per_sqrt_s`、`yaw_random_walk_q_rad_per_sqrt_s`（x/y 与 yaw 随机游走，独立随机流，新增 `RandomWalkProcess`）；
  - `LocalizationPeriodicErrorConfig periodic_error{x_amplitude_m, y_amplitude_m, yaw_amplitude_rad, period_s, phase_rad}`（基于重置起点的确定性周期误差，经 `PeriodicTerm`）；
  - `BurstFaultConfig burst_fault`（在逐样本 dropout 之前推进，故障样本 `valid=false`，支持 `reset()` 重置）。
- 所有新字段严格校验；默认零/禁用配置不消耗任何新随机数，既有理想/噪声/OU/dropout 行为与随机序列保持不变。
- Manifest `run_config.localization` 记录并由 `fogrescue_resim` 重建；重仿真测试配置包含全部新字段并校验重建一致与事件复现。

## 验证

- Windows MSVC Debug（warnings-as-errors）构建 + CTest：50/50 PASS（`core.ou_noise`、`core.sensors`、`core.localization` 扩充；`core.resimulation` 校验新 Manifest 字段重建与同算法复现）。
- Windows MSVC Release 构建 + CTest：见验证报告。
- `tools/lint_cpp.py`、`tools/check_docs.py`、`tools/verify_baseline.py`、review rules 门禁：见验证报告。
- WSL Sanitizer/TSan/释放+UBSan/覆盖率/clang-tidy/LoongArch 与 GUI 未在本轮运行（NOT RUN，由 CI/既有验证覆盖）。

## 后果与已知限制

- 所有新增概率、幅值、频率、协方差矩阵均为未标定工程假设；共享源协方差矩阵跨通道单位混合（m/s²、rad/s、m/s、m、rad），仅表达工程近似耦合，不代表实测设备相关性。
- 周期项以 sin 为唯一波形（未实现任意谐波/经验回放）；随机游走为单维独立过程（未实现跨设备相关随机游走）；突发故障为单状态机（未实现多种异常分类或退化状态）。
- 传感器新配置目前通过核心/工作台配置 API 与 Manifest 生效，图形工作台 CLI 仍使用原有 `--sensors=on`、`--localization=on` 实验预设，未新增独立命令行 JSON 配置入口。
- A12 真实性标定仍为 BLOCKED；未新增任何官方规则/协议假设。
