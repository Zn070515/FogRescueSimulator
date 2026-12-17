# 2026-12-17 场外定位融合实验模型冲刺验证报告

关联：[ADR-050](../adr/050-localization-fusion-sprint.md)、[ADR-024](../adr/024-offboard-localization-chain.md)

## 1. 完成内容

| 编号 | 状态 | 实现与测试证据 |
|---|---|---|
| L1 `LocalizationFusion` 核心模型 | PASS | 新增 `localization_fusion.hpp/cpp`：配置校验、单轮车航位推算（编码器平均速度 + IMU 偏航角速度）、延迟源时刻历史插值互补增益校正、偏航最短角包裹、超时失效、无效定位忽略、有界历史、reset/初始位姿种子；`core.localization_fusion` 81 项检查通过 |
| L2 Runtime 集成 | PASS | `RuntimeConfig.localization_fusion`、逐步融合更新（仅本步新鲜定位样本）、`latest_fused_localization()`、`reset()` 清空/重建；不写回 `WorldState`、不进入 `ObservationBundle`；Runtime 测试覆盖有效定位种子/多步有效/复位/无定位输入保持 invalid/世界位姿不变 |
| L3 Workbench / Manifest / 重仿真 | PASS | `workbench_state.json` 导出 `fused_localization`；Manifest `run_config.localization.fusion` 记录；`fogrescue_resim` 解析重建，重仿真参考实验配置融合增益/超时/容量并断言重建一致、同算法复现；CLI 新增 `--localization-fusion=on|off`（自动启用定位输入预设） |
| 文档 | PASS | README、`docs/DEVELOPER_PREVIEW.md`、ADR-050、`docs/README.md`、`docs/adr/README.md` 更新；基线 `docs/01–09` 与 `MANIFEST.json` 未改动 |

## 2. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug 全量构建 + CTest | PASS | 51/51 passed |
| Windows MSVC Release 全量构建 + CTest | PASS | 51/51 passed |
| `core.localization_fusion` / `core.resimulation` | PASS | 81 项检查 / 重仿真重建与复现通过 |
| WSL Ubuntu-24.04 `linux-gcc-debug` 构建 + CTest | PASS | 51/51 passed（GCC warnings-as-errors） |
| 图形工作台构建与自动冒烟（`fogrescue_workbench_gui`） | PASS | 编译链接通过；`--localization=on --localization-fusion=on --sensors=on --auto-steps=120` 运行 rc=0，`workbench_state.json` 导出 `fused_localization`（valid=true、localization_applied=true、带校正量/speed/yaw_rate/uncalibrated=true） |
| C++ 安全 lint / clang-format | PASS | `tools/lint_cpp.py` 通过 |
| 文档 / 基线 / 审阅规则门禁 | PASS | `check_docs.py`、`verify_baseline.py`（15/15）、`check_review_rules.py` 与自测通过 |
| WSL Sanitizer / TSan / Release+UBSan / gcov 覆盖率 / clang-tidy / LoongArch | NOT RUN | 由 CI 复验 |
| A11 实车闭环 / A12 真实性标定 | BLOCKED | 未标定状态不变 |

## 3. 复现命令（仓库根目录）

```powershell
cmake --build --preset windows-msvc-debug
ctest --preset windows-msvc-debug --output-on-failure
cmake --build --preset windows-msvc-release
ctest --preset windows-msvc-release --output-on-failure
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-debug
cmake --build build/render-poc --target fogrescue_workbench_gui
uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
uv run --no-sync python tools/review/check_review_rules.py
uv run --no-sync python tools/review/test_check_review_rules.py -v
```

## 4. 已知限制

- 互补增益延迟校正 + 编码器/IMU 航位推算为未标定实验模型；无协方差传播/EKF、无偏置/尺度/轮距在线估计、无打滑/颠簸处理；增益/超时/历史容量均为工程假设。
- 校正仅作用于当前位姿与当前历史尾项；历史查找为线性插值，长时间延迟/大增益下可能偏差累积。
- 融合结果仅经 Runtime 访问器与 Workbench 状态导出，不暴露给车载算法，不替换虚拟任务/显示所用原始定位样本；官方场外定位协议、C ABI 定位传输与实测标定仍未实现。
- 既有未完成项（完整行为机/物理碰撞响应、标定、H.264/H.265 完整编码、帧存储分段、异步/非确定性状态重建、官方协议/HIL、A11/A12）保持原状态。
