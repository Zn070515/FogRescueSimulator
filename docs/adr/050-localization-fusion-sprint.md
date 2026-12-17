# ADR-050: 场外定位融合实验模型（延迟互补校正 + 编码器/IMU 航位推算）

- **日期**：2026-12-17
- **状态**：Accepted（扩展 [ADR-024](024-offboard-localization-chain.md)、[ADR-046](046-experiment-integrity-sprint.md)）
- **关联**：`docs/03_WORLD.md`、`docs/04_TIME_AND_FIDELITY.md`、`docs/DEVELOPER_PREVIEW.md`

## 背景

README「尚未完成」记录「场外定位融合/通信协议与实测标定」缺口：现有 `LocalizationPipeline` 仅产生带延迟/噪声/偏置/OU 游走/随机游走/周期误差/丢失的独立测量样本，没有将定位测量与车载运动信息（编码器速度、IMU 偏航角速度）融合的实验模型。官方定位协议、通信传输与实测标定仍未知，因此本轮补齐**显式未标定实验模型**，不虚构协议或标定。

## 决策

### 1. `LocalizationFusion` 核心模型（`core/localization_fusion`）
- 配置 `LocalizationFusionConfig{enabled, position_gain ∈ (0,1], yaw_gain ∈ (0,1], max_extrapolation_ns >= 0, history_capacity >= 1}`；非法配置构造时抛 `std::invalid_argument`。
- 输入仅为测量量：最新一次交付的场外定位样本（可无效/缺失）、编码器左右速度（有效时取均值）、IMU 偏航角速度（有效时使用）；**不读取世界真值，不写出 WorldState**。
- 预测步：从上一次更新时刻到 `now_ns`（单调约束）以单轮车运动学积分：`yaw_mid = yaw + 0.5*omega*dt`，`x += v*dt*cos(yaw_mid)`，`y += v*dt*sin(yaw_mid)`，`yaw += omega*dt` 并归一化；`dt == 0` 不传播。
- 校正步：有效定位到达时，在融合位姿历史中按 `localization.source_time_ns`（钳制到 `now_ns`）做线性插值（偏航走最短角），得到延迟源时刻的融合参考位姿；计算 innovation = measurement - reference，施加 `position_gain` / `yaw_gain` 校正到当前位姿（偏航最短角包裹），记录 `correction_x_m/correction_y_m/correction_yaw_rad` 与 `localization_applied`；未初始化时用首个有效定位样本种子化当前位姿。
- 历史：有界容量 `history_capacity`，按时间单调记录融合位姿，超容淘汰最旧项；校正后同步当前（最后一条）历史位姿。
- 有效性：未初始化或距最近一次有效定位超过 `max_extrapolation_ns`（非零时）则 `valid=false`；无有效定位更新的步标记 `dead_reckoning_only=true`；无效定位样本被忽略且不刷新最近有效定位时刻。
- `reset(start_ns, optional<initial_pose>)` 清空历史/状态；显式初始位姿时从该位姿开始（不读取世界真值）；否则等待首个有效定位。

### 2. Runtime / Workbench / Manifest 集成
- `RuntimeConfig.localization_fusion`（可选，`enabled` 才创建）；每物理步在传感器输出产生后，将本步新到达的定位样本（`sample_id` 新鲜才传入，避免重复校正）与传感器输出中的编码器/IMU 样本送入融合器；`latest_fused_localization()` 暴露最近融合结果（未配置/复位后为 `nullptr`）；`reset()` 清空并按配置重建。
- 融合结果不进入 `ObservationBundle`、不参与虚拟任务位姿/显示定位替换（原始定位样本语义保持不变），仅作为独立实验测量状态输出。
- Workbench `workbench_state.json` 新增 `fused_localization`（`valid/time_ns/x_m/y_m/yaw_rad/dead_reckoning_only/localization_applied/校正量/speed_mps/yaw_rate_radps/uncalibrated`）；`WorkbenchSessionConfig.localization_fusion` 透传；CLI 新增 `--localization-fusion=on|off`（开启时自动启用定位输入预设）。
- Manifest `run_config.localization.fusion` 记录配置（`enabled/position_gain/yaw_gain/max_extrapolation_ns/history_capacity/calibrated=false`）；`fogrescue_resim` 解析重建，旧日志缺省不启用。

## 验证

- Windows MSVC Debug / Release 全量构建 + CTest：51/51 PASS（新增 `core.localization_fusion` 81 项检查：配置校验、未初始化/无效样本、单轮车/线性航位推算、延迟源时刻历史插值创新校正、偏航最短角包裹、超时失效与重新有效、历史容量与复位、Runtime 定位种子/复位/无定位无效/不回写世界状态；`core.resimulation` 校验融合配置经 Manifest 重建）。
- `tools/lint_cpp.py`、`tools/check_docs.py`、`tools/verify_baseline.py`、review rules 门禁：见验证报告。
- 图形工作台构建、WSL Sanitizer/TSan/覆盖率/clang-tidy/LoongArch：见验证报告（未运行项由 CI 复验）。

## 后果与已知限制

- 为互补增益延迟校正 + 航位推算的未标定实验模型，不进行协方差传播/EKF、不估计传感器偏置/尺度/轮距、不处理打滑/颠簸/时变延迟；增益、超时、历史容量均为工程假设，不得当作实车定位精度或标定结论。
- 历史查找为逐次更新位姿的线性插值；校正仅作用于当前位姿与当前历史尾项（不回溯修正全部历史），在长时间延迟/大增益下可能产生偏差累积。
- 仅经 Runtime 访问器与 Workbench 状态导出，不暴露给车载算法、不替换虚拟任务/显示所用原始定位样本；官方场外定位协议、C ABI 定位传输与实测标定仍未实现（A12 BLOCKED）。
