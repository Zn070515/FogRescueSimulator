# 2026-12-15 实验性运动学测试车辆与重仿真重建验证报告

关联：[ADR-037](../adr/037-experimental-kinematic-test-vehicle.md)、[ADR-015](../adr/015-vehicle-boundary-and-experimental-mission-engine.md)、[ADR-036](../adr/036-offline-resimulation-and-branch-execution.md)、[DEVELOPER_PREVIEW.md](../DEVELOPER_PREVIEW.md)

## 1. 完成内容

| 编号 | 状态 | 实现与测试证据 |
|---|---|---|
| KV-01 运动学测试模型 | PASS | 新增 `ExperimentalKinematicVehicleConfig`/`ExperimentalKinematicVehicleModel`：无默认实车参数的显式配置校验、未标定标志、前轮角/舵机显式映射/偏航率三种 SteeringKind 语义与限幅、速度限幅、精确圆弧积分、采样保持、NaN 指令安全忽略、reset；`core.vehicle` 覆盖参数/标记/直线/圆弧/限幅/倒车/偏航率/零速/servo 映射/复位/Manifest 参数 |
| KV-02 Workbench 集成与 CLI | PASS | `WorkbenchSession` 改为 `unique_ptr<IVehicleModel>` 并按 opt-in 创建模型（默认仍 `TestVehicleStub`，析构顺序安全）；CLI 新增 `--vehicle-model=stub|kinematic_test --wheelbase-m=F --max-front-wheel-rad=F --max-speed-mps=F [--servo-to-wheel-rad=F]`，缺少必填/参数与 stub 混用均报错；徽标/状态/Manifest 保持 `UNCALIBRATED` 与模型 id |
| KV-03 Manifest 参数与重仿真重建 | PASS | `IVehicleModel::parameters_json()` 默认实现；`WorkbenchController` 在 `metadata.vehicle.parameters` 记录测试模型参数；`load_resimulation_plan` 重建 `TestVehicleStub`（test_speed_scale）与 `ExperimentalKinematicVehicleModel`（显式参数校验），非法/缺失参数拒绝；`core.resimulation` 运动学转弯进入任务区域的实验重仿真匹配（使用直行 stub 会丢失 mission_event），非法参数日志被拒绝 |
| KV-04 GUI 端到端 | PASS | `fogrescue_workbench_gui --vehicle-model=kinematic_test --wheelbase-m=0.4 --max-front-wheel-rad=0.5 --max-speed-mps=1.2 --frame-store=on ...` 录制 120 步；`verify_workbench_gui.py --expect-frame-store --expect-vehicle-model ExperimentalKinematicVehicleModel` PASS；`fogrescue_resim --algorithm=demo --require-match`：`frames_submitted=12, frames_skipped_pending=2, matched_events=59, mismatched_events=0, matches_original=true`，退出 0 |
| KV-05 文档 | PASS | 新增 ADR-037 与本报告，更新 README、DEVELOPER_PREVIEW、docs/README、adr/README；明确模型仍未标定、不是实车预测，A11/A12 保持 BLOCKED |

## 2. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug CTest | PASS | 46/46 passed（`core.vehicle`、`core.resimulation` 扩充用例通过） |
| Windows MSVC Release CTest | PASS | 46/46 passed（配置本地模型运行库后） |
| WSL Ubuntu-24.04 ASan+UBSan | PASS | `tools/build-wsl.ps1 -Preset linux-gcc-sanitize`：46/46 passed，无 sanitizer 报告 |
| GUI 运动学车辆自动运行与状态校验 | PASS | 状态 `vehicle_model_id=ExperimentalKinematicVehicleModel`、`vehicle_calibrated=false`、`vehicle_calibration_status=UNCALIBRATED_EXPERIMENTAL_KINEMATIC_TEST_MODEL`；Frame store/Manifest 校验 PASS |
| GUI 日志同算法重仿真 | PASS | 12 帧注入、2 尾随 pending 跳过、59 事件匹配、0 不匹配、`--require-match` 退出 0 |
| Release ZIP 含 `fogrescue_resim` 与新头文件 | PASS | 打包重建并验证 `bin/fogrescue_resim.exe`、`include/fogrescue/core/vehicle.hpp`/`resimulation.hpp` |
| lint / clang-format / docs / baseline / review rules | PASS | `lint_cpp.py`（160 files）、`check_docs.py`、`verify_baseline.py`、`check_review_rules.py` 全部 PASS |
| A11 车辆闭环 / A12 真实性标定 | BLOCKED | 未标定状态保持不变 |

## 3. 复现命令（仓库根目录）

```powershell
pwsh -NoProfile -File tools/build.ps1
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize

build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/kinematic_run/rec "ES1-142-B-P4=build/render_poc/qr.png" --vehicle-model=kinematic_test --wheelbase-m=0.4 --max-front-wheel-rad=0.5 --max-speed-mps=1.2 --frame-store=on --frame-store-budget-mb=32 --frame-store-stride=1 --auto-steps=120 --hidden --screenshot=build/kinematic_run/rec/workbench.png
uv run --extra poc python tools/poc/verify_workbench_gui.py build/kinematic_run/rec --screenshot build/kinematic_run/rec/workbench.png --expect-frame-store --expect-vehicle-model ExperimentalKinematicVehicleModel

build/windows-msvc-debug/poc/resim/fogrescue_resim.exe build/kinematic_run/rec/experiment.json --algorithm=demo --report=build/kinematic_run/report.json --require-match

uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
uv run --no-sync python tools/review/check_review_rules.py
```

## 4. 已知限制

- 运动学测试模型未包含轮胎滑移、质量/惯量、动力总成、转向间隙/延迟、舵机非线性或实测噪声标定；不是实车动力学预测，A11/A12 保持 BLOCKED。
- 必填参数必须显式给出；无 `servo-to-wheel-rad` 时舵机轴命令按零转角处理，不推断映射。
- 重仿真只支持 `TestVehicleStub` 与 `ExperimentalKinematicVehicleModel`，仍仅支持确定性同步运行与录制帧输入。
