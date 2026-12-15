# ADR-035: 二进制帧侧车存储（FGFS v1）与回放解析

- **日期**：2026-12-15
- **状态**：Accepted
- **关联**：`docs/04_TIME_AND_FIDELITY.md`、`docs/06_WORKBENCH.md`、[ADR-031](031-experiment-manifest-v2-and-replay-workspace.md)、[ADR-033](033-system-semantics-sprint.md)、[ADR-034](034-developer-preview-and-experimental-scenes.md)

## 背景

此前 Manifest v3 的视觉回放只支持将像素 Base64 内联进 JSON 观测事件，受 `max_recorded_frame_bytes` 有界预算限制；`720×540×3` 单帧约 1.17 MB，Base64 还会再膨胀约 33%，既不能支持长时间录制，也让事件日志读写与回放解析耦合到像素载荷。需要把事件记录与真实图像持久化分离，提供可索引、可校验、磁盘占用有界的二进制侧车存储，并让 Replay Workspace 在不破坏旧内联日志兼容的前提下读取侧车。

## 决策

### 1. FGFS v1 侧车格式与读取索引
- 新增 `core/frame_store`：`ExperimentFrameStore`（写入）与 `FrameStoreReader`（严格索引/读取），独立于 `WorldState` 与渲染/算法观测链，只接收已交付 `core::Frame` 的像素与元数据。
- 文件布局（小端显式编码，不直接 memcpy 结构体）：
  - 16 字节文件头：magic `FGFS`、`u32 version=1`、`u32 header_size=16`、保留字节；
  - 逐条记录：88 字节记录头（magic `FREC`、header_size、`record_index`、`frame_id`、`session_generation`、`capture_time_ns`、`delivery_time_ns`、宽高、`pixel_format`、`channels`、`stride`、`payload_crc32`、`payload_bytes`）后接原始像素载荷。
- 使用标准 IEEE CRC-32（`frame_store_crc32`，NIST 常用测试向量 `123456789` → `0xCBF43926`）。`FrameStoreReader` 构造时扫描并校验文件头、记录边界、magic/尺寸、像素格式与通道一致、`payload_bytes == stride*height`、单调递增 `record_index`、记录数/单记录载荷上限；读取载荷时再次校验长度与 CRC-32，损坏或截断抛出 `FrameStoreError`（含文件名/记录号）。
- 引用只包含 `{file, record_index, payload_bytes, crc32}`，不依赖文件偏移；压缩淘汰后存活记录的 `record_index` 不变。

### 2. 有界写入与两种预算策略
- `ExperimentFrameStoreConfig`：`path`（空路径禁用）、`max_bytes`（默认 256 MiB，含头部硬上限，低于最小头部+记录预算时构造抛 `std::invalid_argument`）、`overflow ∈ {kDropNew, kDropOldest}`（默认 `kDropOldest`）。
- 逐帧写入并 flush；IO 失败不向运行时回调节点抛异常，而是将 store 标记为 unhealthy、记录 `error` 与 `frames_dropped_io`，后续写入返回 `kDroppedIo`。单帧自身超过预算返回 `kDroppedBudget`。
- `drop_new`：预算满后保留已有记录，新帧返回 `kDroppedBudget` 并计数。
- `drop_oldest`：预算不足时先淘汰最旧记录直到当前存活文件降到预算一半以下（若新记录过大则继续淘汰直到可容纳），再通过同目录临时文件顺序复制存活记录、保留原 `record_index` 后原子替换原侧车（Windows rename 失败时回退 remove+rename）并重新以追加方式打开；随后写入新帧。这样摊销重写成本，磁盘占用始终不超过 `max_bytes`，持续录制保留最近一段历史。
- 统计 `FrameStoreStats`：enabled/healthy、stored、dropped_budget、dropped_io、evicted、payload_bytes_written、current_bytes、max_bytes、active_records、file、error。

### 3. WorkbenchController 录制与 Manifest v4
- 新增 `WorkbenchFrameStoreConfig { enabled, path, max_bytes, overflow, frame_stride }`；`frame_stride=N` 表示每 N 个交付观测写入一帧（1=全部），用于长时录制降频；stride=0 在构造时拒绝。
- 启用侧车后，`record_observation` 将旧观测的像素预算回收逻辑旁路，按 stride 写入侧车；成功时观测事件写入 `frame_pixels_recorded=true` 与紧凑 `frame_store` 引用，**不再写入** `frame_pixels_base64`。未成功时写入 `frame_pixels_recorded=false` 与明确原因：`frame_store_stride` / `frame_store_budget` / `frame_store_io`。未启用侧车时沿用旧内联 Base64 录制与预算回收，保持兼容。
- Manifest 升级为 `manifest_version=4`；`recording.frame_store` 记录 `enabled/format=FGFS/format_version/file/max_bytes/overflow/frame_stride`。`save_experiment_json()` 先 flush 侧车再写事件 JSON；`WorkbenchController::frame_store_stats()` 暴露实时统计。
- 工作台配置/CLI：`WorkbenchSessionConfig` 增加 `frame_store_enabled/budget_bytes/overflow/stride`，侧车固定写到 `output_dir/experiment.frames.bin`（不把绝对本机路径写入日志）；CLI 新增 `--frame-store=on|off --frame-store-budget-mb=N --frame-store-stride=N --frame-store-overflow=drop_oldest|drop_new`（调参项要求显式 `--frame-store=on`）；`workbench_state.json` 导出 `frame_store` 统计。

### 4. Replay Workspace 与验证脚本
- `ReplayWorkspace` 在加载日志后解析 `recording.frame_store.file`（缺失时回退扫描观测事件的 `frame_store.file`），拒绝包含路径分隔符/`..` 的文件名，只从日志同目录加载侧车；侧车加载失败不使事件日志加载失败，而是设置 `frame_store_file/loaded/records/error` 并在 UI 与预览注记中显式显示。
- 帧预览优先处理 `frame_store` 引用：校验侧车已加载、文件匹配、`record_index` 存在（被淘汰返回明确提示）、记录的 `frame_id/session_generation/width/height` 与事件一致、`payload_bytes/crc32` 与引用一致；读取载荷校验 CRC 后按 rgb8/bgr8/gray8 转为 RGB8 预览。旧 `frame_pixels_base64` 路径保留原行为。`ReplayFramePreview.from_frame_store`、`state_json.frame_store` 与 `frame.from_frame_store` 显式上报来源与状态；GUI Replay 信息面板显示侧车状态、预览标题标注 `[binary sidecar]`。
- `verify_workbench_gui.py` 新增 `--expect-frame-store` 检查状态/侧车文件大小/Manifest v4/引用且无 Base64 重复；`verify_replay_workspace.py` 新增 `--expect-frame-store` 与 `--expect-frame-source store|inline`。
- 文档更新：`README.md`、`docs/DEVELOPER_PREVIEW.md`（`docs/01–09` 需求基线保持冻结不改写）。

## 后果与已知限制

- FGFS 存储的是未压缩原始像素（支持 stride 抽帧和有界淘汰），不是视频编码方案；高帧率长时录制仍消耗较多磁盘，应结合 `--frame-store-stride` 与预算配置。
- `drop_oldest` 周期压缩需要重写存活记录（摊销后每帧约额外一次复制量），并在替换文件瞬间存在平台相关的 rename 回退窗口；损坏/截断会被读取器拒绝而不是静默忽略。
- 被预算淘汰的旧观测引用在回放时无像素，UI/状态会明确提示 `record not found (evicted or missing)`，不会伪造帧；旧日志中被淘汰事件之外的引用仍按原 JSON 事件保留。
- Manifest v4 仍只描述录制身份与配置；实时 stored/evicted/current_bytes 统计在 `workbench_state.json` 与运行时 `frame_store_stats()`，不写回已保存的事件 manifest。
- Replay 仍是离线证据查看器，不支持从任意时刻重建世界状态、重新渲染或分支重仿真；A11/A12 继续 BLOCKED。
