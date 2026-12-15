# 2026-12-15 独立场外定位链路验证报告

关联：[ADR-024](../adr/024-offboard-localization-chain.md)、`docs/03_WORLD.md`、`docs/04_TIME_AND_FIDELITY.md`

## 1. 完成内容

| 能力 | 状态 | 证据 |
|---|---|---|
| 历史真值位姿延迟测量 | PASS | `LocalizationPipeline` 记录权威位姿历史，`update(now)` 在 `now - latency` 处线性插值（yaw 最短角差），目标早于历史时钳制到最早记录 |
| 测量误差模型 | PASS | 位置/航向白噪声、固定偏置、每轴 OU 时间相关漂移与 dropout；命名随机流同种子确定性复现；配置参数校验 |
| 独立写通道 | PASS | 测量仅作为 `LocalizationSample` 进入 `ObservationBundle.localization` / `latest_localization()`，从不写入 `WorldState` 或真值位姿 |
| Runtime 集成与 Reset | PASS | 构造/Reset 创建并重置管线；每步提交后采样；Reset 清除样本并重建；同步/异步算法观测均可携带 |
| Workbench 展示与验证 | PASS | `--localization=on/off`；状态 JSON `localization` + `localization_calibrated=false`；遥测面板定位行；`verify_workbench_gui.py --expect-localization` |
| 单元/集成测试 | PASS | `core.localization`：延迟使用历史位姿而非当前真值、插值、偏置、白噪声/OU 确定性、dropout、校验/Reset、Runtime 附加与真值不变、Reset 清理 |

## 2. 验证结果汇总

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows 默认构建与 CTest | PASS | `pwsh -NoProfile -File tools/build.ps1`：34/34 tests passed（新增 `core.localization`） |
| Windows render-poc GUI 构建 | PASS | `cmake --build build/render-poc --target fogrescue_workbench_gui test_workbench_logic` 成功 |
| GUI 自动验证（传感器 + 定位 + 动态实体） | PASS | `--sensors=on --localization=on --entity-velocity=pedestrian_1=0.05,0.0` + `verify_workbench_gui.py --expect-sensors --expect-localization` 全部 PASS；localization sample_time=400ms、source_time=360ms、valid=true、`localization_calibrated=false` |
| WSL Linux GCC ASan+UBSan | PASS | `build-wsl.ps1 -Preset linux-gcc-sanitize`：34 项中 30 passed、4 skipped（Linux 无模型运行库），无 sanitizer 报告 |
| WSL Coverage 构建与门禁 | PASS | `build-wsl.ps1 -Preset linux-gcc-coverage` 后 `check_coverage.py`：lines 3880/4306 (90.11%)、functions 440/471 (93.42%)，门禁 90.11% >= 80% |
| C++ lint / clang-format | PASS | `uv run python tools/lint_cpp.py`：130 files，1 reviewed aggressive construct，格式化 PASS |
| 文档门禁 / 基线 / 审阅规则 | PASS | 见下方复现命令实际结果 |
| GitHub Actions 远端运行 | NOT RUN | 未触发远端 Actions |

## 3. 复现命令（仓库根目录）

```powershell
pwsh -NoProfile -File tools/build.ps1
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-coverage
# WSL 内覆盖率门禁
# python3 tools/check_coverage.py --build-dir build/linux-gcc-coverage --min-lines 80 --exclude src/core/onnx_model.cpp --exclude src/core/litert_model.cpp --exclude src/algorithms/onnx_model_algorithm.cpp --exclude src/algorithms/tflite_model_algorithm.cpp

cmake --build build/render-poc --target fogrescue_workbench_gui test_workbench_logic
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/localization_verify "ES1-142-B-P4=build/render_poc/verify_final/qr.png" --auto-steps=160 --sensors=on --localization=on --entity-velocity=pedestrian_1=0.05,0.0 --screenshot=build/localization_verify/workbench.png --hidden
uv run --extra poc python tools/poc/verify_workbench_gui.py build/localization_verify --screenshot build/localization_verify/workbench.png --expect-sensors --expect-localization

uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
uv run --no-sync python tools/review/check_review_rules.py
```

## 4. 已知限制

- 定位模型为未标定实验近似：延迟、白噪声、偏置、OU 漂移、丢包均非实测标定；未融合 IMU/编码器/雷达，也未建模定位通信协议、重传或高精度地标定位。
- 历史位姿插值使用线性位置与最短角差 yaw；历史容量有界（65536 条）；最近测量样本在观测之间保持。
- C ABI v1 尚未携带定位/传感器数据；完整动态行人、碰撞语义与虚实坐标同步仍待后续。
