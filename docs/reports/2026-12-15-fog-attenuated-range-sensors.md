# 2026-12-15 雾区衰减距离传感器（ToF/雷达）验证报告

关联：[ADR-026](../adr/026-fog-attenuated-range-sensors.md)、`docs/03_WORLD.md`、`docs/04_TIME_AND_FIDELITY.md`

## 1. 完成内容

| 能力 | 状态 | 证据 |
|---|---|---|
| 雾区几何光程接口 | PASS | `fog_zone_path_length` 支持旋转雾区盒体，多雾区累加，空场景为 0，非有限端点抛 `invalid_argument`；`core.fog` 新增测试 |
| 距离传感器雾衰减模型 | PASS | `RangeFogConfig` + `SensorSuite`：按命中点雾区路径计算 `exp(-extinction_per_m * path)` 回波检测概率，关闭或 extinction=0 时不改变既有 RNG 序列 |
| Workbench CLI/状态导出 | PASS | `--range-fog=<1/m>` 需配合 `--sensors=on`；状态 JSON 导出 `range_fog_enabled` 与 `range_fog_extinction_per_m`；`verify_workbench_gui.py --expect-range-fog` 校验 |
| 回归/统计测试 | PASS | 无雾保持检测、高衰减完全过滤、50% 透过率 400 次确定性统计比例在 0.40–0.60、非法配置拒绝 |
| GUI 自动验证 | PASS | `--sensors=on --range-fog=0.5 --entity-velocity=...` + `verify_workbench_gui.py --expect-sensors --expect-range-fog 0.5` |

## 2. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug + CTest | PASS | 37/37 tests passed |
| WSL Linux GCC ASan+UBSan | PASS | 37 项 33 passed、4 skipped，无 sanitizer 报告 |
| WSL Linux GCC TSan | PASS | 37 项 33 passed、4 skipped，无 TSan 报告 |
| WSL Linux GCC Release+UBSan | PASS | 37 项 33 passed、4 skipped，无 UBSan 报告 |
| GUI 自动验证 | PASS | `verify_workbench_gui.py --expect-sensors --expect-range-fog 0.5`：RESULT PASS |
| clang-tidy（core/algorithms） | PASS | 35 文件 clean |
| `lint_cpp.py` / clang-format | PASS | 135 文件，格式检查通过 |
| 文档门禁 / 基线 / 审阅规则 | PASS | `check_docs.py`、`verify_baseline.py`、14 条规则与自测通过 |

## 3. 复现命令（仓库根目录）

```powershell
pwsh -NoProfile -File tools/build.ps1
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-tsan
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-ubsan-release

cmake --build build/render-poc --target fogrescue_workbench_gui test_workbench_logic
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/fog_sensor_verify "ES1-142-B-P4=build/render_poc/verify_final/qr.png" --auto-steps=160 --sensors=on --range-fog=0.5 --entity-velocity=pedestrian_1=0.05,0.0 --screenshot=build/fog_sensor_verify/workbench.png --hidden
uv run --extra poc python tools/poc/verify_workbench_gui.py build/fog_sensor_verify --screenshot build/fog_sensor_verify/workbench.png --expect-sensors --expect-range-fog 0.5

uv run python tools/lint_cpp.py
uv run --no-sync python tools/run_clang_tidy.py --build-dir build/windows-msvc-debug --clang-tidy "C:/Program Files/LLVM/bin/clang-tidy.exe" --paths src/core --paths src/algorithms
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
uv run --no-sync python tools/review/check_review_rules.py
```

## 4. 已知限制

- `extinction_per_m` 为未标定工程假设；雷达/ToF 共用同一 extinction，未区分传感器波长/调制方式，不改变量程与噪声幅值，不建模反射率、多径或雨雾粒子分布。
- 距离射线仍为 XY 包围圆与安装高度平面近似；不处理雾区三维边界软化/非均匀浓度；未进行真实雾实测标定，A12 仍为 BLOCKED/未标定。
- 与 ADR-025 物理碰撞、ADR-024 定位等的联合实验仍需后续参数/规则输入。
