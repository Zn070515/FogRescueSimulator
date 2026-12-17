# 架构决策记录（ADR）

## 编写规则

- **只追加**：已接受的 ADR 不改写结论；被新决策取代时，在新 ADR 中写明取代关系，并在旧 ADR 标题标注“（已被 ADR-NNN 取代）”。
- **命名**：`NNN-short-title.md`，从 `000` 连续编号。
- **状态**：`Proposed` / `Accepted` / `Superseded by ADR-NNN` / `Rejected`。
- **内容要求**：背景、决策、理由、替代方案与后果；涉及技术选型的 ADR 应附实际验证命令、实测数据与已知不足，不得捏造 PoC 结果。
- 每条 ADR 头部包含日期、状态与关联文档。

## 索引

| 编号 | 标题 | 状态 | 日期 | 摘要 |
|---|---|---|---|---|
| [000](000-baseline.md) | 工程基线与开发环境 | Accepted | 2026-12-14 | 仓库布局规范化、开发工具链探测、构建基线与待决事项 |
| [001](001-python-and-linux-dev.md) | Python 工具环境与 Linux（WSL）构建基线 | Accepted | 2026-12-14 | 根目录 uv `.venv`；Linux 预设与 WSL 构建脚本（Ubuntu-24.04 / GCC 13.3） |
| [002](002-public-release-sanitization.md) | 公开基线确定与文档整理 | Accepted | 2026-12-14 | 移除不公开分发的内容、文档中性化、`MANIFEST.json` 重建为 15 个公开基线文件 |
| [003](003-render-poc-raylib.md) | 渲染选型 PoC（raylib/OpenGL）与初始渲染路径 | Accepted | 2026-12-14 | raylib 5.5 隐藏窗口离屏渲染：多视角/读回/QR 解码/投影误差/窗口无关性 |
| [004](004-scene-json-and-nlohmann.md) | 版本化场景 JSON 与 nlohmann/json 3.11.3 | Accepted | 2026-12-14 | 场景 schema v1 严格校验、场景绑定世界快照、vendored 单头文件依赖 |
| [005](005-algorithm-isolation-and-sync-mode.md) | 算法观测隔离与同步执行模式 | Accepted | 2026-12-14 | 移除 `IAlgorithm::on_init(scene)` 真值暴露；明确确定性同步执行边界与车辆闭环待定 |
| [006](006-algorithm-c-abi.md) | 算法 C ABI v1 与进程内适配层 | Accepted | 2026-12-14 | 纯 C 头文件 + `CAlgorithmAdapter`：观测视图/命令/调试 sink、无真值暴露、异常隔离 |
| [007](007-dynamic-algorithm-loading.md) | 外部算法动态库加载与热重载 | Accepted | 2026-12-14 | 插件入口 `fogre_algorithm_get_ops_v1`、`DynamicAlgorithm` 跨平台加载、暂停期原子热重载与失败回退 |
| [008](008-onnx-model-backend.md) | ONNX Runtime 动态加载与首版模型推理切片 | Accepted | 2026-12-14 | vendored C API 头文件、`OnnxModel` 动态加载运行库、单输入/输出 float32 真实推理与坏文件拒绝 |
| [009](009-model-profile-and-preprocess.md) | ModelProfile 合同、图像预处理与分类推理适配 | Accepted | 2026-12-14 | schema v1 profile 严格校验、RGB/BGR/nearest/bilinear/归一化预处理、`OnnxModelAlgorithm` 帧绑定分类输出 |
| [010](010-async-algorithm-worker.md) | 异步算法 Worker 模式与耗时记录 | Accepted | 2026-12-14 | 后台 worker 线程、latest-wins 单槽 pending、pause/reset/generation 隔离、wall-clock 耗时记录 |
| [011](011-litert-tflite-backend.md) | LiteRT（TFLite）动态加载后端与复杂 INT8 模型推理 | Accepted | 2026-12-14 | vendored LiteRT v2.4.1 C API 头文件、`TfliteModel` 动态加载运行库与 mybike 5 类 YOLOv3 INT8 模型真实推理对照 |
| [012](012-litert-arbitrary-legal-models.md) | 任意合法 TFLite 模型文件不得因形状/IO 形态被拒绝 | Accepted | 2026-12-14 | 放宽为任意输入输出数量/动态形状/类型元数据；编译/执行限制以 ready/readiness_error 表示；多 IO 动态夹具与 resize |
| [013](013-workbench-core-experiment-log.md) | W4 无头工作台核心与实验记录/回放 | Accepted | 2026-12-14 | 运行/暂停/单步/参数变更事件、遥测、有界实验日志 JSON/CSV、严格加载与顺序重放、reset/generation 隔离 |
| [014](014-model-profile-v2-detection-tflite-algorithm.md) | ModelProfile v2 检测/letterbox 与 TfliteModelAlgorithm | Accepted | 2026-12-14 | v2 检测 Profile、letterbox 映射、YOLO 网格解码/逐类 NMS、int8/float32 TFLite 算法适配与真实推理 |
| [015](015-vehicle-boundary-and-experimental-mission-engine.md) | W6 车辆边界占位与 W7 实验任务事件引擎 | Accepted | 2026-12-14 | IVehicleModel + TestPoseProvider/TestVehicleStub（未标定标记）、运行时位姿集成、版本化实验任务事件规则 |
| [016](016-world-integration-and-transaction.md) | 世界集成冲刺：步进事务因果性、世界语义与有界事件流 | Accepted | 2026-12-14 | 交易式步进顺序、虚拟/物理世界归属与交互属性、任务/位姿驱动渲染相机、有界历史+流式回调、控制/噪声/时间/量化边界与热重载互斥 |
| [029](029-world-observation-fidelity-sprint3.md) | World & Observation Fidelity Sprint III | Accepted | 2026-12-15 | 定位入虚拟相机/显示、传感器缓存与编码器积分、多速率调度与 C ABI v2、统一几何查询、物理雾解耦、算法 epoch/控制权、工作台任务/路径配置 |
| [030](030-gui-usability-and-log-fixes.md) | GUI 实测问题修复 | Accepted | 2026-12-15 | 事件日志环形缓冲与 Reset 保留、遥测布局/碰撞语义、Use Demo 回切、ABI v1/v2 标签、无帧 DebugOutput 代际、演示道路丢失停车 |
| [031](031-experiment-manifest-v2-and-replay-workspace.md) | 实验 Manifest v2 与离线回放工作区 | Accepted | 2026-12-15 | 完整可复现实验元数据、可选像素录制、ReplayWorkspace 与 Replay GUI 页（generation/时间/事件/播放/录制帧解码） |
| [032](032-local-ci-model-runtime-environment.md) | 本地/CI 模型运行库环境自动接入 | Accepted | 2026-12-15 | pip 安装 ONNX Runtime/LiteRT 运行库、环境发射脚本、CI 测试 job 注入、cross 环境隔离与 coverage 排除收敛 |
| [033](033-system-semantics-sprint.md) | System Semantics Sprint | Accepted | 2026-12-15 | Target Execution Service/因果队列、虚实位姿契约、定位失效策略、多速率任务调度、编码器基准、Manifest v3 资产哈希、Replay 排序与像素预算回收 |
| [034](034-developer-preview-and-experimental-scenes.md) | Developer Preview、C SDK 示例、实验场景包与可配置双视角 | Accepted | 2026-12-15 | C ABI v2 示例插件、结构化实验场景/任务库、可配置双视角（默认关闭/非官方协议）、install/export/CPack ZIP 与 Developer Preview 文档 |
| [035](035-binary-frame-store-and-replay.md) | 二进制帧侧车存储（FGFS v1）与回放解析 | Accepted | 2026-12-15 | 独立二进制帧侧车、CRC/索引、stride 抽帧与有界压缩淘汰、Manifest v4 引用、Replay 侧车解析与显式损坏/淘汰提示 |
| [036](036-offline-resimulation-and-branch-execution.md) | 离线确定性重仿真与替换算法分支执行 | Accepted | 2026-12-15 | Manifest 重建、录制帧注入、归一化事件对比、generation reset、demo/plugin/model 重执行 CLI、缺失/不支持输入显式拒绝 |
| [037](037-experimental-kinematic-test-vehicle.md) | 实验性阿克曼/自行车运动学测试车辆模型 | Accepted | 2026-12-15 | 显式未标定参数、前轮/舵机映射/偏航率语义、精确圆弧积分、Manifest 参数、CLI/GUI/重仿真集成与未标定标记 |
| [038](038-c-abi-v3-multirate-task-kinds.md) | C ABI v3 多速率任务类型契约 | Accepted | 2026-12-15 | v3 任务感知入口/视图/ops、accepted_task_kinds 掩码、v3→v2→v1 兼容加载、多速率插件调度与 v3 示例 |
| [039](039-experimental-entity-behaviors.md) | 实验性动态实体行为（停留与让行） | Accepted | 2026-12-15 | EntityBehaviorSpec（dwell_patrol/yield_to_vehicle）、严格 JSON 加载、逐步行为引擎、Runtime/Manifest/重仿真/CLI 集成 |
| [040](040-offline-resimulation-rerender.md) | 基于确定性重仿真的离线任意视角重渲染 | Accepted | 2026-12-15 | ResimulationStepObserver、fogrescue_rerender 工具、Manifest renderer 重建、按时间零阶保持快照渲染多视角 PNG 与验证脚本 |
| [041](041-frsq-lossless-frame-compression.md) | FGFS v2 与 FRSQ 面向仿真帧的无损压缩 | Accepted | 2026-12-15 | QOI 风格 FRSQ 帧编码、FGFS v2 逐记录 codec/stored CRC、v1 兼容读取、自动回退 raw、工作台/Manifest/统计/CLI 集成与实测 44–48x |
| [042](042-frsq-inter-frame-compression.md) | 参考 H.264/H.265 的 FRSQ 帧间预测与 FGFS v3 | Accepted | 2026-12-15 | 16×16 块 SKIP、±8 整数 MV 两阶段运动估计、无损运动补偿、残差 COPY/DIFF/LUMA/INDEX/RAW、INTRA raw 回退、GOP 关键帧与淘汰链完整性、实测 71–208x |
| [043](043-experiment-video-export.md) | 实验录制视频导出（离线 HTML 播放器与 H.264 MP4） | Accepted | 2026-12-15 | `fogrescue_video_export` CLI、内置 PNG/Base64 离线 HTML5 播放器、外部 ffmpeg H.264/yuv420p/faststart MP4、poster/summary、`core.video_export` 与 verify 脚本 |
| [044](044-system-correctness-sprint.md) | 系统正确性冲刺（任务调度/统计、双域实体、定位失效策略） | Accepted | 2026-12-15 | 按任务类型独立调度槽+deadline+公平 credits+Emergency 粘性队列、AlgorithmTaskStats/TimingRecord 元数据、双域实体车辆位姿、LocalizationPosePolicy 启动/失效一致回退 |
| [045](045-audit-fixes-sprint.md) | 全面审核问题修复冲刺（FRS-39–FRS-52） | Accepted | 2026-12-15 | 异步 Worker 按类型队列、按类型目标服务时间与过期策略、任务生命周期/唯一 ID、任务规则有效性、异步帧存储与安全替换、代际 Manifest/固定与闭环重仿真、视频导出 generation/时间轴/PNG 压缩/FFmpeg 生命周期、模糊测试多块边界 |
| [046](046-experiment-integrity-sprint.md) | 端到端实验完整性与观测因果性冲刺 | Accepted | 2026-12-16 | Observation Tape 多速率观测与 time-causal 重仿真、闭环正式 Renderer/光学入口、异步帧 receipt 与导出完整性、JSON/CSV 原子替换、Host/Sim/目标时间域与交付超期、可配置区域恢复语义、不可变代际 Manifest/epoch、重仿真资产身份、RA-015 历史审核回归门禁 |
| [047](047-feature-surface-sprint.md) | 文档功能面补齐冲刺（ONNX 检测、场景参数编辑、回放增强） | Accepted | 2026-12-16 | `OnnxModelAlgorithm` yolo_grid 检测与夹具/Profile、`core/scene_editor` 与 Scene Workspace 离线参数编辑/校验/原子保存、Replay 倍速/录制帧步进/事件过滤搜索与验证脚本 |
| [048](048-sensor-stochastic-fidelity-sprint.md) | 传感器与随机过程真实性补齐（共享源扰动、突发丢失、随机游走、周期项） | Accepted | 2026-12-17 | `PeriodicTerm`/`RandomWalkProcess`/`BurstFaultModel`、`SensorSuite` 8 通道共享源 PSD 扰动与 IMU/编码器/距离突发丢失、定位随机游走/周期误差/突发故障及 Manifest/重仿真重建 |
| [049](049-world-interactions-sprint.md) | 世界交互补齐（实体-实体重叠事件与实验性实体避让行为） | Accepted | 2026-12-17 | `entity_vs_entity_xy`（OBB SAT/圆柱）、`CollisionConfig.detect_entity_pairs` 沿触发事件与 Runtime/Workbench/Manifest/重仿真集成、`avoid_entities` 离散避让行为与示例 JSON |
| [050](050-localization-fusion-sprint.md) | 场外定位融合实验模型 | Accepted | 2026-12-17 | `LocalizationFusion`（单轮车编码器/IMU 航位推算 + 延迟源时刻历史插值互补增益校正、超时失效）、Runtime 访问器/复位、Workbench 状态导出、Manifest/重仿真重建与 CLI 选项 |
| [051](051-loongson-target-chip-profile.md) | 龙芯 2K0300/2K0301 目标芯片参考画像与目标时序频率缩放 | Accepted | 2026-12-17 | 公开厂商资料画像（LA264 单核 1GHz/缓存/DDR4/合封 RAM/外设/无 NPU/GPU/MIPI-CSI）、资源与能力检查、`TargetTimingConfig` 芯片字段与 `ceil(service*ref/eff)` 频率缩放、CLI/Workbench/Manifest/重仿真集成 |
| [052](052-mission-cross-line-and-imu-error-model.md) | 任务跨线规则与 IMU 比例误差/加计偏置实验模型 | Accepted | 2026-12-17 | `MissionRuleType::kCrossLine` 线段穿越（相邻有效位姿相交、端点/线上/线段外/恢复语义）、Workbench/Manifest/重仿真集成；`ImuSensorConfig` 比例误差与加速度计固定偏置及校验/序列化 |
| [053](053-scene-entity-editing-and-map.md) | 场景实体增删复制与俯视地图（Scene Workspace 二期） | Accepted | 2026-12-17 | `SceneEditor` `add_entity/remove_entity/duplicate_entity`、`SceneWorkspace` 复制/新增示例障碍/删除、Scene 页俯视地图预览与点选、`Dup/Del/AddObs` 按钮、`--scene-auto-ops=entities` 与验证脚本断言 |
| [054](054-feature-sprint-review-fixes.md) | 近期功能冲刺审核修复（R-01–R-09） | Accepted | 2026-12-17 | 代际起始 manifest epoch 生效、回放录制帧时间排序、固定 tape 零 sample_id 稳定 ID 与距离传感器顺序、旧版重仿真重载身份保留、rerender 代际起点对齐与 ONNX 检测、workbench 状态导出完整性同步、LocalizationFusion 禁用 no-op |
| [055](055-scene-workspace-undo-and-map-interaction.md) | Scene Workspace 三期：撤销/重做与地图缩放/平移/拖拽移动 | Accepted | 2026-12-17 | `SceneEditor` 有界 undo/redo 历史、`SceneWorkspace` undo/redo/move_selected_to 与状态导出、纯逻辑 `workbench_ui/scene_map`（缩放/平移/命中）、Scene 页滚轮缩放/右键平移/实体拖拽/Undo/Redo 按钮、自动模式往返与验证脚本断言 |
| [056](056-scene-reflectivity-and-layout-diagnostics.md) | 场景实体距离反射率与布局诊断 | Accepted | 2026-12-17 | `EntityDefinition.range_reflectivity`（JSON 可选 [0,1]，默认 1）与 `SensorSuite` 返回概率、SceneEditor/Workspace/GUI 编辑导出、`SceneEditor::layout_warnings`（越界/物理障碍重叠）与状态导出/验证脚本 |
