# 2026-12-15 System Semantics Sprint 验证报告

关联：[ADR-033](../adr/033-system-semantics-sprint.md)、[ADR-028](../adr/028-target-timing-service-model.md)、[ADR-029](../adr/029-world-observation-fidelity-sprint3.md)、[ADR-030](../adr/030-gui-usability-and-log-fixes.md)、[ADR-031](../adr/031-experiment-manifest-v2-and-replay-workspace.md)

## 1. 完成内容

| 编号 | 状态 | 实现与测试证据 |
|---|---|---|
| FRS-25 | PASS | Target Timing 默认 `kExecutionService`：任务入队等待服务资格，`process_next()` Start 时才调用算法，Completion 才应用；被 pending latest-wins 替换的任务不调用算法；保留 `kResultLatency` 显式模式。`core.target_timing` 验证 3 帧仅调用 frame1/frame3（calls=2，frame2 永不调用） |
| FRS-26 | PASS | 调度器在接纳新到达前先结算更早完成/开始事件；Runtime 在每步处理观测前 drain。测试 A(0→20ms)、B(5)、C(25) 中 C 不替换已开始的 B，B start=20 finish=40 |
| FRS-27 | PASS | 新增三态位姿契约 `VirtualState::vehicle_pose`（Virtual GT / Virtual Observed）；物理碰撞使用 Physical GT，虚拟碰撞/Mission 使用可配置 Virtual GT 或 Virtual Observed 并缩放虚拟碰撞半径；测试 scale=2 映射下物理/虚拟碰撞位置与 observed pose mission 判定均正确 |
| FRS-28 | PASS | 新增 `AlgorithmTaskKind`、默认仅 `kObservation` 的 `IAlgorithm::accepts_task_kind`、`MultiRateScheduleConfig` 与 `request_emergency_task()`；测试固定 2.5 ms control / 20 ms decision / emergency 独立于相机触发，旧算法不 opt-in 时 0 次额外调用 |
| FRS-29 | 部分 PASS（限制保留） | 修复 ring-buffer 淘汰时像素预算回收（测试首帧像素被淘汰后第二帧仍能录制）；新增 `--record-frame-budget-mb`；仍为有界 JSON base64，独立二进制长时帧存储未完成 |
| FRS-30 | PASS | 新增 `LocalizationPosePolicy` 四态；Renderer 记录 valid=false 样本并按事件时刻应用；默认 HoldLast，InvalidDisplay 输出明确 `LOCALIZATION INVALID` 帧，GroundTruthFallback 经显式 Physical→Virtual 映射；渲染测试覆盖四策略 |
| FRS-31 | PASS | `SensorSuite::reset(start, initial_pose)` + Runtime 用初始快照建立积分基准；传感器测试在首个 5ms 周期移动 2.5mm 得 25 ticks / 0.5 m/s |
| FRS-32 | PASS | stale 旧 epoch 异步结果在进入结果延迟目标队列前直接按 stale 记录（不提交命令、不占用服务台）；目标时序测试验证 applied=false、无 target 字段、无有效命令、dropped=0 |
| FRS-33 | PASS | `core.sha256` NIST 向量/文件测试；Manifest v3 增加 assets SHA-256/大小、模型 profile id、虚拟位姿/多速率配置、观测源采集周期；GUI 自动导出验证 assets 含 scene 与 QR SHA-256 |
| FRS-34 | PASS | ReplayWorkspace 按 `(sim_time_ns, sequence)` 稳定排序；乱序导入日志测试按 10/15/20ms 正确 Prev/Next 定位 |

## 2. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug CTest | PASS | 41/41 tests passed（`core.target_timing`、`core.runtime_control`、`core.sensors`、`core.workbench`、`core.workbench_logic` 等） |
| Renderer/GUI 构建与渲染测试 | PASS | `build/render-poc` 构建成功；`ctest --test-dir build/render-poc -R render_observation_source` PASS（含 FRS-30 四策略测试） |
| Workbench GUI 自动验证 | PASS | `verify_workbench_gui.py --expect-sensors --expect-localization` RESULT PASS；Manifest v3 assets/虚拟位姿契约/多速率配置/定位策略字段实测导出正确，`measured_pose_used=true` |
| WSL ASan+UBSan | PASS | `pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize`：41/41 tests passed（含真实 ONNX/LiteRT 模型测试），无 sanitizer 报告 |
| LoongArch64 交叉 + QEMU | PASS | 交叉构建成功；QEMU 41 项中 37 passed、4 skipped（无 LoongArch 模型运行库）；原生 vs LoongArch64 行为探针 232 fields / 68 floats 等价（max diff 0） |
| clang-tidy / lint / docs / review rules / actionlint | PASS | clang-tidy 41 files clean；`lint_cpp.py` 148 files PASS；`check_docs.py` 104 markdown PASS；baseline 15 files PASS；review rules 14 条 PASS；actionlint 0 findings |
| A11 车辆闭环 / A12 真实性标定 | BLOCKED | 车辆参数/官方规则/实测标定仍未确认 |

## 3. 复现命令（仓库根目录）

```powershell
pwsh -NoProfile -File tools/build.ps1

cmake --build build/render-poc --target fogrescue_renderer test_render_observation_source fogrescue_workbench_gui
ctest --test-dir build/render-poc -R render_observation_source --output-on-failure

build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/audit2_gui_verify "ES1-142-B-P4=build/render_poc/qr.png" --auto-steps=160 --sensors=on --sensor-triggered=on --multirate=on --localization=on --collisions=on --mission=config/missions/demo_fog_rescue_experimental.json --entity-path=pedestrian_1=0.05,loop,1.3,0.85,1.4,0.85 --record-frame-pixels=on --screenshot=build/audit2_gui_verify/workbench.png --hidden
uv run --extra poc python tools/poc/verify_workbench_gui.py build/audit2_gui_verify --screenshot build/audit2_gui_verify/workbench.png --expect-sensors --expect-localization

uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
uv run --no-sync python tools/review/check_review_rules.py
```

## 4. 已知限制

- FRS-29 的长时连续视觉回放仍需独立二进制帧存储/索引（当前已修复预算回收并支持 `--record-frame-budget-mb`，但默认仍为有界 JSON base64）。
- Target Execution Service 与异步 worker 组合时目标任务同步串行调用；尚未模拟抢占/多核服务台。
- 多速率任务仅对重写 `accepts_task_kind()` 的 C++ 算法开放，C ABI v1/v2 插件保持原观察任务语义。
- 官方虚拟任务判罚采用 Virtual GT 还是 Virtual Observed Pose 仍需官方软件确认；目前默认 Virtual GT 且可配置。
- A11/A12 仍 BLOCKED，所有车辆/传感器/定位/雾参数仍为未标定实验假设。
