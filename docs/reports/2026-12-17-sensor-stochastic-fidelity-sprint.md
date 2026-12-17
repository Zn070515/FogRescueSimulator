# 2026-12-17 传感器与随机过程真实性补齐冲刺验证报告

关联：[ADR-048](../adr/048-sensor-stochastic-fidelity-sprint.md)、[ADR-024](../adr/024-offboard-localization-chain.md)、[ADR-026](../adr/026-fog-attenuated-range-sensors.md)

## 1. 完成内容

| 编号 | 状态 | 实现与测试证据 |
|---|---|---|
| S1 通用随机过程 | PASS | `ou_noise.hpp/cpp` 新增 `PeriodicTerm`（幅值/频率/相位校验、零幅值恒等、相位/周期解析值）、`RandomWalkProcess`（`q*sqrt(dt)*xi`、零 q 恒等且不耗 RNG、负 dt 拒绝、`q²·T` 统计方差与固定种子复现）、`BurstFaultModel`（Healthy→Fault→Recovering→Healthy、零概率无 RNG、概率 1 时序、零时长脉冲、最大时间戳饱和、reset）；`core.ou_noise` 200737 项检查通过 |
| S2 传感器共享源设备扰动 | PASS | `SensorSuiteConfig.shared_disturbance` 8 通道 `SensorDisturbanceChannel` + 8×8 对称 PSD 协方差；固定周期网格采样保持（周期边界更新、物理步长无关）；IMU 三轴/陀螺、编码器左右速度、距离偏移/方位映射验证；错误维度/周期 0/非对称协方差拒绝；`core.sensors` 188 项检查通过 |
| S3 传感器突发故障 | PASS | IMU/编码器/各距离传感器 `burst_fault` 状态机接线：故障样本 `valid=false`、距离无检测，故障持续结束后恢复，冷却结束后可再次进入；`reset()` 复位；无效配置（含禁用设备）拒绝 |
| S4 定位随机游走/周期项/突发故障 | PASS | `LocalizationConfig` 新增位置/偏航随机游走 q、`periodic_error`（x/y/yaw 幅值与周期/相位，重置起点）、`burst_fault`；解析周期值/重置相位/随机游走确定性/零 q 恒等/故障时序/字段校验；`core.localization` 274 项检查通过 |
| S5 Manifest 与重仿真重建 | PASS | `workbench.cpp` 记录新传感器/定位字段；`resimulation.cpp` 解析并重建；`core.resimulation` 参考实验启用全部新字段并断言重建后的突发故障/共享协方差/随机游走/周期误差参数一致，同算法重仿真归一化事件匹配 |
| 文档 | PASS | README、`docs/DEVELOPER_PREVIEW.md`、ADR-048、`docs/README.md`、`docs/adr/README.md` 更新；基线 `docs/01–09` 与 `MANIFEST.json` 未改动 |

## 2. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug 全量构建 + CTest | PASS | 50/50 passed |
| Windows MSVC Release 全量构建 + CTest | PASS | 50/50 passed |
| `core.ou_noise` / `core.sensors` / `core.localization` / `core.resimulation` | PASS | 200737 / 188 / 274 / 2032 项检查通过 |
| C++ 安全 lint / clang-format | PASS | `tools/lint_cpp.py` 通过 |
| 文档 / 基线 / 审阅规则门禁 | PASS | `check_docs.py`、`verify_baseline.py`（15/15）、`check_review_rules.py` 与自测通过 |
| WSL Sanitizer / TSan / Release+UBSan / gcov 覆盖率 / clang-tidy / LoongArch / GUI | NOT RUN | 本轮未修改 GUI 代码或平台构建；由 CI 复验 |
| A11 实车闭环 / A12 真实性标定 | BLOCKED | 未标定状态不变 |

## 3. 复现命令（仓库根目录）

```powershell
cmake --build --preset windows-msvc-debug
ctest --preset windows-msvc-debug --output-on-failure
cmake --build --preset windows-msvc-release
ctest --preset windows-msvc-release --output-on-failure
uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
uv run --no-sync python tools/review/check_review_rules.py
uv run --no-sync python tools/review/test_check_review_rules.py -v
```

## 4. 已知限制

- 新随机过程/传感器扰动参数全部是未标定工程假设；共享源协方差跨通道单位混合，不代表实测相关性。
- 周期项仅正弦波形，随机游走为独立单轴过程，突发故障为单一丢失状态机；未实现经验回放、异常分类/退化状态与相关随机游走。
- 新传感器/定位配置通过核心 API 与 Manifest 生效；图形工作台 CLI 仍使用 `--sensors=on`/`--localization=on` 现有实验预设，未新增独立 JSON 配置命令行入口。
- 既有未完成项（完整行人行为机/实体-实体物理碰撞、标定、H.264/H.265 完整编码、异步/非确定性状态重建、官方协议/HIL、A11/A12）保持原状态。
