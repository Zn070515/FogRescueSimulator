# 2026-12-16 端到端实验完整性与观测因果性冲刺验证报告（FRS-53–FRS-61 与 FRS-40/41 残余）

关联：[ADR-046](../adr/046-experiment-integrity-sprint.md)、[ADR-045](../adr/045-audit-fixes-sprint.md)、[ADR-044](../adr/044-system-correctness-sprint.md)、[REVIEW_ARCHITECTURE](../REVIEW_ARCHITECTURE.md)

## 1. 完成内容

| 编号 | 状态 | 实现与测试证据 |
|---|---|---|
| FRS-53 固定输入未来传感器回填 | PASS | 删除 `observation_input_timeline.front()` 未来回填；旧日志只在存在 `time <= release` 快照时使用；`test_resimulation` 反例注入 10s 未来首条快照，算法全程收到空传感器而非未来数据；无 tape 时也禁用新轨迹传感器合成 |
| FRS-54 Observation Tape 多速率观测归档 | PASS | 传感器/定位样本增加 `sample_id`；新增 `observation_tape` 独立交付事件（IMU/编码器/距离/定位）与 Runtime fixed tape providers；`AlgorithmTimingRecord` 记录各测量 ID；`test_resimulation` 验证 tape 事件数高于视觉帧数、ID 唯一、原始 timing 引用 tape ID、固定输入下接入了原算法未启用的 Decision/Control 任务且样本时间不晚于任务时间 |
| FRS-55 闭环未来快照与捕获计划 | PASS | pull provider 使用按时序保存的 `snapshot_at_or_before(capture_time)`；捕获计划优先来自 Manifest `observation_source` 周期/相位；`test_resimulation` 验证 provider 收到的快照时间 `<= capture_time`、Manifest 20ms 周期生成独立于旧 observation 数量的捕获计划且无 legacy 回退 warning |
| FRS-56 正式 Renderer/光学闭环入口 | PASS | 新增 `ClosedLoopStepProvider`；`fogrescue_rerender --closed-loop` 接入 `WorldRenderer` + `RenderObservationSource`（显示刷新/拍屏曝光/滚动快门/定位测量位姿策略）；真实构建 `build/render-poc` 编译通过，并对既有 GUI 录制 `build/inter_gui_out/experiment.json` 实际运行：`rc=0`、`frames_submitted=9`、`observation_source_frames_generated=9`、720×540 screen_capture 帧生成成功；core 测试覆盖 step provider 路径 |
| FRS-57 异步帧入队/提交一致性 | PASS | 异步 `store()` 返回 `kQueued`；新增 `FrameStoreRecordState`（Queued/Committed/DroppedBudget/DroppedIo/Evicted/DroppedQueue）与 `receipt()/receipts()`；淘汰逐条标记 `kEvicted`；工作台入队日志写 `frame_store_state=queued`/`frame_pixels_recorded=false`，导出时依据回执更新 committed/omitted 状态与 CRC/stored_bytes；`test_frame_store`/`test_workbench_frame_store` 验证 queued→committed、淘汰回执、日志最终状态 |
| FRS-58 导出 flush 失败与完整性摘要 | PASS | `sync_frame_store_receipts()` 捕获 flush 结果并写入顶层 `integrity`（flush_ok/committed/failed/evicted/missing/evicted/failed indices/dropped_events/resimulation_capable）；`test_workbench_frame_store` 使用目录型失败存储验证 `flush_ok=false`、failed_frames≥1、observation 标记 `dropped_io` 且 `resimulation_capable=false` |
| FRS-59 权威日志原子替换 | PASS | `ExperimentRecorder::save_json/save_csv` 与 `WorkbenchSession` 侧车复制改为临时文件 + `replace_file_safely`；`replace_file_safely` 拒绝覆盖目录目标；`test_workbench` 验证 JSON/CSV 原子保存、目录目标抛错且无临时残留 |
| FRS-60 时间域分离与交付超期 | PASS | `AlgorithmTimingRecord` 新增 `enqueue_time_ns`、Host monotonic `host_execution_start/end_ns`、`delivery_deadline_missed`；异步 Worker 用原子当前仿真时钟记录实际开始时刻；`AlgorithmTaskStats` 增加交付超期计数；`test_runtime_async` 验证排队任务 `enqueue < start <= application`、host 起止/wall 耗时一致；`test_target_timing` 验证交付超期统计与 TimingRecord |
| FRS-61 定位恢复区域语义 | PASS | 区域状态增加 Known/Unknown；无效期进入 Unknown；`on_recovery: suppress|trigger` 可配置，默认 suppress；`test_mission` 验证默认恢复不重复触发 repeat EnterZone、trigger 配置触发、JSON 解析/非法值拒绝 |
| FRS-40 残余：重仿真资产身份 | PASS | 新增 `ResimulationAlgorithmIdentity`；重仿真剥离旧算法/模型资产并写入实际资产 SHA-256、实际 model_id、配置与 parent_experiment/generation；`fogrescue_resim`/`fogrescue_rerender` CLI 计算真实资产指纹并使用实际 profile ID；`test_resimulation` 验证旧资产哈希被移除、新哈希写入与 parent lineage |
| FRS-41 残余：代际 Manifest 不可变与 Epoch | PASS | `update_metadata` 不再覆盖既有代际初始 Manifest；新增 `manifest_epoch` 事件保存 epoch 完整 metadata；重仿真按目标代际初始 Manifest 重建，校验最新代际/epoch 与全局 metadata 一致并拒绝中途 epoch；`test_workbench`/`test_resimulation` 验证初始 Manifest 不可变、epoch 记录与中途 epoch 拒绝 |
| 审核问题抽象进 test/CI/worklint | PASS | 所有 FRS-39–FRS-61 均有测试锚点；新增 `RA-015`（category `ci`）检查测试锚点与源码不变量（禁止未来回填、tape/causal snapshot/receipt/atomic log/epoch/asset identity/time-domain/recovery guard）；`workflow-lint.yml` 的 `--category ci` 与 CI baseline job 自动执行，规则自测覆盖，`docs/REVIEW_ARCHITECTURE.md` 更新 |

## 2. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug 全量构建 + CTest | PASS | 49/49 passed |
| Windows MSVC Release 全量构建 + CTest | PASS | 49/49 passed |
| 正式 Renderer 构建（`build/render-poc`） | PASS | `fogrescue_rerender` / `fogrescue_workbench_gui` 编译链接成功 |
| 正式 Renderer 闭环入口真实冒烟 | PASS | `fogrescue_rerender build/inter_gui_out/experiment.json --closed-loop ...`：rc=0，`frames_submitted=9`，9 帧 720×540 screen_capture 生成 |
| C++ 安全 lint / clang-format | PASS | `tools/lint_cpp.py` PASS（177 文件，3 reviewed c-alloc） |
| Review 架构规则与规则自测 | PASS | 15 规则 PASS（含 RA-015），规则自测 11 项通过 |
| 文档 / 基线门禁 | PASS | `check_docs.py` PASS；`verify_baseline.py` 15/15 PASS |
| WSL Ubuntu-24.04 ASan+UBSan | PASS | `tools/build-wsl.ps1 -Preset linux-gcc-sanitize`：49/49 passed |
| WSL Ubuntu-24.04 ThreadSanitizer | PASS | `tools/build-wsl.ps1 -Preset linux-gcc-tsan`：49/49 passed，无 TSan 报告 |
| WSL Ubuntu-24.04 clang-tidy | PASS | `tools/run_clang_tidy.py --build-dir build/linux-gcc-debug --paths src/core --paths src/algorithms`：42/42 clean |
| WSL Ubuntu-24.04 LoongArch64 交叉 + QEMU | PASS | `tools/build-wsl.ps1 -Preset linux-loongarch64-cross`：44 passed / 5 skipped（4 模型运行库 + `core.video_export_cli` 子进程测试）/ 0 failed |
| A11 实车闭环 / A12 真实性标定 | BLOCKED | 未标定状态不变 |

## 3. 复现命令（仓库根目录）

```powershell
cmake --build --preset windows-msvc-debug
ctest --preset windows-msvc-debug --output-on-failure
cmake --build --preset windows-msvc-release
ctest --preset windows-msvc-release --output-on-failure
cmake --build build/render-poc --target fogrescue_rerender fogrescue_workbench_gui
build/render-poc/src/renderer/fogrescue_rerender.exe build/inter_gui_out/experiment.json `
  --out-dir=build/closed_loop_smoke --closed-loop --algorithm=demo "ES1-142-B-P4=build/render_poc/qr.png"

uv run python tools/lint_cpp.py
uv run --no-sync python tools/review/check_review_rules.py
uv run --no-sync python tools/review/test_check_review_rules.py -v
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
```

## 4. 已知限制

- Observation Tape 以独立事件类型保存在实验 JSON 日志内，而不是单独二进制文件；仍受实验日志有界容量限制，溢出后 `integrity`/`dropped_events` 会明确显示不完整。
- `fogrescue_resim` core-only CLI 仍只提供固定输入 replay；完整 Renderer/光学闭环入口在需要 Renderer/OpenGL 的 `fogrescue_rerender --closed-loop`。
- 闭环光学/传感器参数保持未标定实验假设；A11/A12 保持 BLOCKED；`on_recovery` 默认保守 suppress 等待官方规则确认。
- 旧日志（缺少 `observation_tape`）固定输入只能回放 observation 时刻的传感器快照且不进行未来回填；完整多速率还原需要重新录制。
