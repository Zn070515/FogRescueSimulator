# ADR-045: 全面审核问题修复冲刺（FRS-39–FRS-52）

- **日期**：2026-12-15
- **状态**：Accepted（扩展 [ADR-010](010-async-algorithm-worker.md)、[ADR-028](028-target-timing-service-model.md)、[ADR-036](036-offline-resimulation-and-branch-execution.md)、[ADR-040](040-offline-resimulation-rerender.md)、[ADR-042](042-frsq-inter-frame-compression.md)、[ADR-043](043-experiment-video-export.md)、[ADR-044](044-system-correctness-sprint.md)）
- **关联**：`docs/04_TIME_AND_FIDELITY.md`、`docs/05_INTEGRATION.md`、`docs/06_WORKBENCH.md`、`docs/DEVELOPER_PREVIEW.md`

## 背景

外部深度审核（`advices/ChatGPT.md`）指出新问题 FRS-44–FRS-52 及遗留问题 FRS-39–FRS-43：

- **FRS-44（P1）**：普通异步 Worker 仍是跨任务类型单 latest-wins 等待槽，可能丢失 Decision/Control/Emergency。
- **FRS-45（P1）**：目标时序服务时间按全局单值建模，且过期结果策略不可配置。
- **FRS-46（P2）**：任务计算完成、结果交付、结果丢弃、任务取消未分离；epoch 切换静默清空容器；缺少跨日志任务 ID。
- **FRS-47（P1）**：Invalid Display 抑制整个 MissionEngine，导致物理碰撞、超时与停留语义缺失。
- **FRS-39（遗留 P1）**：固定录制视觉与新生成传感器/定位混合，算法输入可能来自不同轨迹；缺少明确区分的闭环重仿真路径。
- **FRS-40（遗留）**：算法/模型切换后 Manifest 继承旧资产身份与旧模型 ID。
- **FRS-41（遗留）**：跨 generation 复用初始 Manifest。
- **FRS-42（遗留）**：录制路径同步 CRC/压缩/写盘/淘汰重写阻塞仿真。
- **FRS-43（遗留）**：压缩重命名失败时删除原记录。
- **FRS-48（P1）**：视频导出未按 generation 与实验日志帧引用筛选。
- **FRS-49（P2）**：HTML 抽样播放忽略原始帧时间间隔且无速度控制。
- **FRS-50（P2）**：HTML 嵌入未压缩 PNG。
- **FRS-51（P2）**：帧间编解码模糊测试尺寸仅 1–16，未覆盖多块/边界。
- **FRS-52（P2）**：FFmpeg 异常退出/SIGPIPE/无超时等待/失败清理误删已有 `video.mp4`。

## 决策

### 1. 运行时调度、目标时序与任务生命周期（FRS-44/45/46）
- `SimulationRuntime::Worker` 改为与执行服务一致的策略：Observation/Decision/Control 独立 latest-wins 槽，Emergency 有界 FIFO（64）不被普通任务覆盖；普通槽按 deadline/优先级/release/task_id 确定性选择，加权 credits（1/1/2）。
- `TargetTimingConfig` 增加 `observation_service_time_ns` / `decision_service_time_ns` / `control_service_time_ns` / `emergency_service_time_ns`（0 继承 `service_time_ns`）与 `service_time_for(kind)`；增加 `TargetLateResultPolicy { kApply, kDrop }`；调度器、Runtime realtime miss 与 TimingRecord 均使用任务类型对应服务时间。Manifest/重仿真/工作台 CLI 同步支持。
- `ObservationBundle` 增加 Runtime 分配的唯一 `task_id`（reset 不清零，日志内跨 generation 唯一）；`AlgorithmTimingRecord` 带 `task_id`。
- `AlgorithmTaskStats` 扩展为 `released/started/computed/delivered/completed/dropped/cancelled/result_dropped/deadline_missed`，`completed` 保持为 delivered 兼容别名；Result Latency 被覆盖结果计入 `computed + result_dropped` 而非 `dropped`；epoch 切换逐项统计 cancelled/result_dropped 并触发 `AlgorithmTaskEvent`。
- 新增 `RuntimeEventCallbacks::on_task_event`，工作台写入带 `task_id` 的 `task_event` 日志，`algorithm_timing` 同时带 `task_id`。

### 2. 任务规则有效性（FRS-47）
- `MissionEngine::update(..., bool virtual_pose_valid = true)`：虚拟位姿无效时区域规则冻结并复位进入/离开连续性与停留计时（不把失效间隔计入连续停留），超时规则与碰撞规则（含物理碰撞事件）继续推进。
- Runtime 不再跳过 MissionEngine；无效位姿时传占位 pose 与 `virtual_pose_valid=false`，物理碰撞事件仍传递。

### 3. 异步持久化与安全替换（FRS-42/43）
- `ExperimentFrameStore` 支持 `async_writes`：`store()` 仅复制不可变 `Frame`（共享像素）到有界队列并立即返回预留 `record_index`；后台 writer 线程负责 CRC、FRSQ intra/inter 压缩、预算淘汰、压缩重写（compaction）与 flush。队列超过行数/字节上限返回 `kDroppedQueue`；`drop_new` 在入队前做保守预算拒绝。`flush()/close()` 排空并等待后台任务；工作台默认开启异步写入，保存/析构/关闭时排空。
- 新增 `fogrescue/core/file_replace.hpp` + `replace_file_safely`：先完整写临时文件，再原子替换；Windows `MoveFileExW(MOVEFILE_REPLACE_EXISTING|WRITE_THROUGH)`，失败时以备份-回滚路径保留原文件，绝不在新文件就绪前删除原记录。压缩重写与视频导出最终替换共用该原语。

### 4. 实验资产身份、代际 Manifest 与重仿真模式（FRS-39/40/41）
- `ExperimentRecorder` 支持 `update_metadata` / `set_generation_manifest`，导出顶层 `generation_manifests`；`ExperimentLog` 解析并保留代际 Manifest；加载时拒绝“顶层 metadata 与最新代际 Manifest 不一致”的日志。
- `WorkbenchController` 构造与 reset 时登记当前 generation Manifest，`update_metadata` 更新当前 generation 与后续基线的 Manifest。
- `WorkbenchSession` 切换 Demo/Plugin/Model 或修改 Demo 参数时重算资产 SHA-256（移除旧 `algorithm_plugin/model_*` 资产并按当前实际路径重新计算），更新 `algorithm_id` 类别、`model_id`、`algorithm_config` 与 state 导出模型 ID。
- 重仿真区分 `ResimulationMode::kFixedInput` 与 `kClosedLoop`：
  - 固定输入：录制 observation 事件携带 `sensor_inputs` / `localization_input` 快照；Runtime `observation_input_synthesizer` 对每个算法 bundle 注入录制传感器/定位（缺快照时清空，不泄漏新轨迹合成值），视觉帧保持录制像素。
  - 闭环：`ClosedLoopFrameProvider` 在捕获时刻接收新权威快照生成新视觉帧；Runtime 按 Manifest 从新轨迹生成传感器/定位；事件对比报告明确标记 `mode=closed_loop` 且不把旧事件流当作匹配目标。`fogrescue_resim --mode=fixed|closed-loop` 已解析；无渲染观察器的 core CLI 明确拒绝闭环模式。

### 5. 视频导出正确性、播放器时间轴与编解码（FRS-48/49/50/52）
- 导出支持 `--generation=N`：直接侧车输入按 `session_generation` 过滤（未指定导出整个侧车）；实验 JSON 输入使用日志中目标 generation（默认最新）observation 事件的精确 `frame_store.record_index` 顺序引用并校验 `frame_id`/generation/存在性。
- HTML 播放器按 `times[]` 原始时间轴推进（二分查找帧），支持 0.25×/0.5×/1×/2× 速度与循环，抽样预览保持真实时间间隔；页面显示 generation、原时间轴时长与抽样说明。
- `encode_rgb8_png` 实现标准 zlib DEFLATE 固定 Huffman（LZ77 哈希链）压缩，与存储型块比较取较小者；Python `zlib` 外部校验与 C++ inflate 测试均验证逐字节一致。
- `H264Pipe` 使用后台写线程 + 有界队列（`write_timeout` 防阻塞）；POSIX 直接 `fork/exec` 管道并忽略/恢复 SIGPIPE（写失败返回 false，不再杀死父进程）；Windows/Linux 均对子进程等待设置超时（超时杀子进程并返回 124）。
- 导出所有文件写入 `.tmp` 后原子替换；FFmpeg 失败/超时/空输出只清理临时文件，保留已有 `video.mp4`/`preview.html`/`poster.png`。

### 6. 模糊测试尺寸覆盖（FRS-51）
- `fuzz_parsers.cpp` 尺寸生成覆盖 1–65 像素及 15/16/17/31/32/33 等 16×16 块边界，并增加多块 inter 与边界 intra 种子。

## 理由与替代方案

- 不将普通异步 Worker 直接删除或强制全部走 Execution Service：保留异步壁钟执行模式，同时复用按类型队列语义，避免 GUI 模式切换退化。
- 不引入外部 zlib/turbojpeg 依赖：固定 Huffman + LZ77 在项目基础构建中无额外依赖，对本项目大面积平坦/渐变仿真帧已显著缩小 HTML。
- 不把 FRS-42 实现为多文件分段：本实现把压缩、写盘与淘汰重写全部移出仿真线程，并用有界队列与安全原子替换保证实时路径不被阻塞；多文件分段保留为后续可选优化。
- 闭环重仿真不在 core 中伪造渲染像素：要求调用方显式提供 `ClosedLoopFrameProvider`，保持世界状态与观测真实性边界。

## 后果与已知限制

- 异步帧存储仍使用单一 FGFS 侧车文件，淘汰时在后台线程对存活记录做压缩重写（不再阻塞仿真，但仍有后台重写 IO）；未实现多段文件直接删除整段。
- `--target-*` 服务时间仍为未标定工程假设，不代表 LoongArch 实测性能；`late_result_policy=drop` 仅丢弃迟到结果并保留 TimingRecord/deadline_missed。
- 闭环重仿真核心 API 已与固定输入分支分离并有测试覆盖，但 core-only `fogrescue_resim` 不内置渲染观察器，需渲染工具/调用方提供 `ClosedLoopFrameProvider`。
- H264Pipe POSIX `fork/exec` 路径已在 WSL ASan+UBSan/TSan 测试中实际运行；LoongArch64/QEMU 下用户态模拟器无法直接 exec 目标架构子进程，故 `core.video_export_cli` 以 skip（77）标记、编码器单元测试跳过子进程段，其余 44 项通过。
- 本次验证覆盖 Windows MSVC Debug/Release、GUI 编译、WSL ASan+UBSan/TSan、LoongArch64/QEMU 交叉测试、clang-tidy、lint/docs/baseline/review gates；A11/A12 保持 BLOCKED。
