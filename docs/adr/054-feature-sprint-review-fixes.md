# ADR-054: 近期功能冲刺审核修复（R-01–R-09）

- **日期**：2026-12-17
- **状态**：Accepted（修复 [ADR-046](046-experiment-integrity-sprint.md)–[ADR-053](053-scene-entity-editing-and-map.md) 引入或遗留的问题）
- **关联**：`docs/04_TIME_AND_FIDELITY.md`、`docs/05_INTEGRATION.md`、`docs/06_WORKBENCH.md`、`docs/REVIEW_ARCHITECTURE.md`

## 背景

对 `20de1ee..f30499b`（ADR-046 至 ADR-053 共 10 个提交）做了一轮代码审核，重点覆盖内存安全、悬空引用、业务逻辑、异常处理与实验可复现性。除 CI 已覆盖的 ASan+UBSan/TSan/clang-tidy 外，审核确认了以下 9 个问题（R-01–R-09），其中 6 个影响重仿真/回放业务正确性，3 个为低优先级一致性/契约问题。

> 内存安全结论：生产代码 diff 未引入裸 `new/delete/malloc/free`；帧存储后台线程由 `Impl::~Impl` 经 `close_all()` 排空队列并 `join()`；重仿真/观测源使用 `shared_ptr`/值语义快照；未发现确定的泄漏或悬空引用。WSL ASan+UBSan 52/52 通过。

## 决策（逐项修复）

### R-01 重仿真忽略代际起始时刻的 manifest epoch
- **问题**：`load_resimulation_plan` 校验全局 metadata 时参考最新 `manifest_epoch`，但重建目标代际时始终使用 `generation_manifests[target_generation]` 不可变初始快照，且允许 `sim_time_ns <= start_time_ns` 的 epoch（如首次步进前更新算法/配置元数据），导致重建旧配置。
- **修复**：先确定目标代际事件与代际起始时刻，再在 `sim_time_ns <= plan.start_time_ns` 的 `manifest_epoch` 中取最新者作为该代际生效 manifest；仍拒绝起始时刻之后的 epoch。测试覆盖起始时刻 epoch 生效。

### R-02 回放录制帧步进使用未排序时间向量
- **问题**：`recorded_frame_times_` 在事件排序前按原始日志顺序填充，而 `step_frame()`/`frame_step_index` 用 `upper_bound`/`lower_bound` 假定有序；乱序日志会跳到错误帧。
- **修复**：在按 `(sim_time_ns, sequence)` 稳定排序后，从 `generation_events_` 构建帧时间向量。测试覆盖 `20 ms` 在 `10 ms` 之前的乱序日志步进/索引。

### R-03 固定输入 tape 的零 `sample_id` 每步被当作新测量
- **问题**：旧/手写 `observation_tape` 样本 `sample_id` 可为 0；重仿真 provider 每步复用同一样本，但 `apply_fixed_sensor_tape` 固定定位路径对 0 值每次都分配新 ID，导致同一样本每步被标记 fresh、重复记录 tape 事件、传感器触发任务每步运行及延迟定位融合重复校正。
- **修复**：对 `sample_id == 0` 的固定 tape 输入按设备样本时间生成稳定 ID（IMU/编码器用上次采样时间，距离传感器用轨迹表，定位用上次定位样本时间）；同一样本保持同一 ID，仅新样本时间分配新 ID。测试验证零 ID tape 的生成 tape 事件数与正常 ID 一致。

### R-04 固定输入 tape 回放改变距离传感器顺序
- **问题**：`TapeCursor` 用 `std::map<sensor_id, sample>` 存储距离传感器，重建 `range_sensors` 时变成字典序，而实车/实时 `SensorSuite` 按配置顺序交付；依赖顺序的算法会出现重仿真不匹配。
- **修复**：改用「首次出现顺序向量 + sensor_id 索引」保持交付/配置顺序并原位更新。测试追加 `z_tof` 后 `a_tof`，验证观测 bundle 顺序为首次出现顺序而非字典序。

### R-05 旧版 `run_resimulation` 重载丢失模型身份与资产指纹
- **问题**：无资产描述符的便利重载只设置 `algorithm_id`，转调 identity 重载时无条件用空 `model_id` 覆盖并把原算法/模型资产全部清除，破坏可复现性记录。
- **修复**：`ResimulationAlgorithmIdentity` 新增 `replace_assets = true`；便利重载保留原 manifest 的 `model_id`（`model:<id>` 前缀仍更新为指定 id）并设置 `replace_assets = false`，identity 重载仅在显式资产描述符下替换资产。测试覆盖便利重载保留原模型 id 与资产哈希。

### R-06 `fogrescue_rerender --closed-loop` 未按代际起始时刻对齐观测源
- **问题**：`RenderObservationSource` 使用 manifest 原始 `start_time_ns`（通常 0），而重置代际可能从更晚时刻开始且之前无因果快照；源在 0 时刻触发刷新/捕获会因缺失历史快照抛错。
- **修复**：以 `plan.start_time_ns` 作为观测源 `start_time_ns`，把捕获相位设为计划中首个不早于代际起始时刻的捕获偏移（若超出周期则退化为以首捕获时刻为起点）；显示刷新不变。`core.render_observation_source` 增加「起点 2 ms、首捕获 10 ms」对齐测试。

### R-07 `fogrescue_rerender` 仍拒绝 ONNX 检测 Profile
- **问题**：ADR-047 已让 ONNX 后端支持 `yolo_grid` 检测，但 rerender 工具遗留「ONNX classification only」检查。
- **修复**：移除该限制，交由 `OnnxModelAlgorithm` 按 Profile 校验。其余固定输入/闭环渲染路径不变（ONNX 检测真实推理由既有 `core.onnx_model_algorithm` 与 `fogrescue_resim` 测试覆盖，本机未额外执行带 ONNX 运行库的 rerender 烟测）。

### R-08 `workbench_state.json` 导出时帧存储完整性字段滞后
- **问题**：`WorkbenchTelemetry` 的已提交/失败/淘汰/flush_ok/resimulation_capable 仅在 export/save 调用的 `sync_frame_store_receipts()` 中刷新；`WorkbenchSession::export_state_json()` 未同步即取 telemetry，异步写入场景下状态导出报告 0 已提交。
- **修复**：暴露 `WorkbenchController::refresh_frame_store_integrity()`（排空异步队列并刷新完整性字段，不用于每帧 UI 轮询），`export_state_json()` 先调用再取 telemetry。`core.workbench_frame_store` 增加同步后 telemetry 断言。

### R-09 `LocalizationFusion` 未遵守 `enabled=false`
- **问题**：直接构造禁用配置的 `LocalizationFusion` 仍会初始化/推算并返回 `valid=true`；仅 Runtime 外层检查了 enabled。
- **修复**：`enabled=false` 时 `reset()` 不以初始位姿种子化，`update()` 保持单调时间检查后返回 `valid=false` 的显式 no-op 样本（不做航位推算/定位校正）。`core.localization_fusion` 增加禁用 no-op 测试。

## 验证

- Windows MSVC Debug / Release 全量构建 + CTest：52/52 PASS。
- WSL Ubuntu-24.04 `linux-gcc-debug`：52/52 PASS；`linux-gcc-sanitize`（ASan+UBSan）52/52 PASS（无 sanitizer 报告）。
- 图形/渲染构建：`fogrescue_workbench_gui`、`fogrescue_rerender`、`test_render_observation_source` 构建 PASS；`core.render_observation_source` 89 项检查 PASS。
- 定向检查：`core.resimulation` 1778 项、`core.localization_fusion` 92 项、`core.workbench_logic` 416 项、`core.workbench_frame_store` 86 项 PASS。
- `tools/lint_cpp.py`、`check_docs.py`、`verify_baseline.py`、review rules 门禁：见验证报告。

## 后果与已知限制

- R-06 对真实 Workbench 记录（capture phase 0、捕获周期与刷新周期对齐）可正确对齐；若自定义 manifest 捕获相位早于代际起点后的首次显示刷新，screen capture 仍可能因首帧曝光期间尚无显示刷新而报错（真实日志不产生此配置）；失败路径保持显式错误。
- R-03 对零 `sample_id` 以样本时间作为身份；同一时间戳但内容不同的手写 tape 条目无法区分（应提供唯一 `sample_id`）。
- 固定输入 tape 距离传感器顺序以「首次在 tape 中出现顺序」为准；运行时注入但从未交付的配置传感器不会凭空出现在输出中。
- 未改变任何 A11/A12 未标定边界；未新增官方规则/协议假设。
