# FogRescue Simulator

[![CI](https://github.com/Zn070515/FogRescueSimulator/actions/workflows/ci.yml/badge.svg)](https://github.com/Zn070515/FogRescueSimulator/actions/workflows/ci.yml)

面向第二十二届全国大学生智能汽车竞赛「雾镜驰援（龙芯）/ 雾境驰援」组的高保真虚实融合智能驾驶仿真平台。项目以世界状态、因果关系、观测与扰动真实性为核心，支持真实比赛代码接入、闭环验证与可重复实验。

## 当前状态

项目处于 **W1–W5 核心垂直切片与 W4/W6 边界/W7 实验切片阶段**，已具备可运行、可测试的核心功能：

- 仿真时钟、事件调度、延迟队列、命名随机流、高斯/OU 相关噪声、共享源协方差、指令扰动通道与会话快照/复位；
- 版本化场景 JSON 加载（schema v1 严格校验与双世界示例场景）、针孔相机投影、不可变观察帧与调试隔离、观察帧延迟/抖动交付管线；
- 运行时闭环（`IAlgorithm` 生命周期、帧→观察延迟→算法→指令扰动→生效指令、reset/generation 过滤与异常隔离；支持确定性同步模式与后台异步 worker 模式，后者含 latest-wins pending、暂停/重置隔离与 wall-clock 耗时记录）；
- 算法 C ABI v1 适配层（纯 C 头文件 `fogrescue_algorithm.h` + `CAlgorithmAdapter`，外部 C/C++ 算法仅通过观测视图/调试 sink/命令结构接入，不暴露场景真值）与跨平台动态库加载/暂停期热重载（`DynamicAlgorithm`）；
- 首版 ONNX 模型推理切片（`OnnxModel` 动态加载 ONNX Runtime C API 执行真实推理，`ModelProfile` schema v1/v2 严格配置、`preprocess_frame` 图像预处理、`OnnxModelAlgorithm` 分类与 `yolo_grid` 检测推理（与 TFLite 路径共用 letterbox/YOLO 网格解码/逐类 NMS 语义与源帧绑定 `DebugOutput`；模型工作区/活动模型/`fogrescue_resim --algorithm=model` 均支持 ONNX 检测 Profile）；未配置运行库时推理测试标记 `Skipped`）；
- 复杂 TFLite 模型推理切片（`TfliteModel` 动态加载 LiteRT C API；任意合法模型文件不因输入输出数量、形状（含动态维度）、数据类型或量化种类被拒绝，暴露多 IO 张量元数据，支持 `resize_input` 动态形状解析与多 IO 原始字节推理；已用仓库内动态多 IO 夹具与本地 160×160 INT8 5 类 YOLOv3 模型对照验证；无运行库时测试标记 `Skipped`）；
- 场景驱动的 raylib/OpenGL 离屏渲染 PoC，以及演示级真实像素算法 `DemoVisionAlgorithm` 与闭环演示程序（真实渲染观察帧→像素检测→延迟/抖动/噪声指令记录）；观测链路具备因果时序：快照时间历史零阶保持、拍屏 CaptureStart→DisplayRefresh→CaptureComplete 事件调度、曝光/滚动快门完成时间驱动 Frame 可交付时刻与观测延迟、默认按 frame_id 丢弃迟到旧观测；
- 正式可选渲染模块 `FogRescue::Render` 与真实观测链路（`FOGRE_BUILD_RENDERER=ON`，默认构建/CI 不依赖 raylib/GPU）：消费不可变 `WorldSnapshot`，实现开发者/裁判/比赛显示/车辆摄像头四类固定分辨率视图、车辆位姿驱动相机、场景 yaw 与多 QR 贴图、实验性雾区光程遮挡、虚拟显示屏刷新→滚动快门/径向畸变/曝光实验拍屏相机→`kScreenCapture` 观测帧链路；`RenderObservationSource` 按仿真时间驱动刷新与采集，实验光学参数统一标记未标定（`optics_calibrated=0`）；
- W4 无头工作台核心（`WorkbenchController` 运行/暂停/单步/重置/参数变更事件、可见遥测、有界运行时历史与流式事件回调、有界实验日志 JSON/CSV 导出、严格加载、基于 `session_generation` 的跨会话重放过滤、帧像素预算缓存；`poc/workbench_demo` 无头演示程序）；
- 图形化工作台主界面 `fogrescue_workbench_gui`（`FOGRE_BUILD_WORKBENCH_GUI=ON`，raylib 自绘多面板，不新增 GUI 依赖）：五类视图标签（Developer/Referee/Competition Display/Vehicle Camera/Capture Camera）、真实已交付观测帧与匹配源帧的 DebugOutput 检测框叠加、遥测/指令溯源/事件时间线/同时间轴速度与时延曲线、运行/暂停/单步/重置/倍率/保存实验快捷键与按钮、经校验的算法实时调参；顶部与元数据醒目标识 `SYNTHETIC`、车辆/光学未标定；提供离屏自动截图/状态/实验校验模式；支持 `--active-algorithm=demo|plugin|model` 或 Model/Algorithm Workspace `Use Active` 切换 Runtime 主算法，`--algorithm-mode=sync|async` 选择同步确定性或异步 worker 执行；
- 动态世界与实验传感器切片：`WorldState` 物理/虚拟实体运行时状态（`EntityDynamicsEngine` 常速度脚本运动与 `EntityPathSpec` 闭合/往返路点路径行为、快照原子提交/Reset 复位、渲染消费运行时位置/yaw/active）；`ObservationBundle` 扩展 IMU/编码器/ToF/雷达传感器契约与 `SensorSuite` 实验模型（位姿轨迹差分、白噪声/固定偏置/OU 陀螺偏置、编码器量化、`sensor_visible` 多波束射线距离与 dropout、雾区几何路径的 ToF/雷达回波衰减 `--range-fog=<1/m>`，实验/未标定），Runtime 将采样附加到算法观测 bundle；命令行 `--sensors=on`、`--range-fog=<1/m>` 与 `--entity-velocity=<id>=<vx>,<vy>` 可在工作台启用；
- 碰撞交互与任务碰撞规则（实验/未标定）：`CollisionDetector` 基于运行时实体状态以未标定包围圆检测车辆/实体重叠沿触发事件，区分物理障碍碰撞（`kPhysical`）与虚拟任务交互（`kVirtualTask`，不阻挡车辆、无物理响应）；事件进入Runtime 有界历史/回调并驱动 `MissionRuleType::kCollision`（`target_entity_id`）实验任务事件；Workbench `collision` 实验日志/遥测/状态导出 `--collisions=on|off`；新增实验性实体-实体重叠检测（`CollisionConfig::detect_entity_pairs`，`--entity-collisions=on|off`）：按 2D 定向盒/圆柱足迹（SAT/圆-盒）与垂直跨度判定同层可碰撞实体对，至少一方偏离静态位置才触发沿事件，物理/虚拟同层分别产生 `kPhysical`/`kVirtualTask` 事件，写入 Runtime `entity_pair_collision_events()` 有界历史/回调、Workbench `entity_pair_collision` 实验日志与遥测/状态导出及 Manifest `collisions.entity_pairs_enabled`，`fogrescue_resim` 重建并归一化对比；仅记录客观事件，不施加物理碰撞响应或官方判罚；详见 ADR-049；
- 独立场外定位链路（实验/未标定）：`LocalizationPipeline` 用权威历史位姿与采样延迟生成测量位姿（历史插值、位置/航向白噪声、固定偏置、OU 时间相关漂移、丢包），`LocalizationSample` 仅通过 `ObservationBundle.localization` / `latest_localization()` 暴露，独立于真值写通道不回写 `WorldState`；`--localization=on` 在工作台启用并在状态 JSON/遥测显示（`localization_calibrated=false`）；
- 图形化模型工作区（Model Workspace 页面，`M` 切换）：通过命令行导入已有 `ModelProfile` 与 ONNX/TFLite 模型及运行库，对最新已交付观测帧执行真实推理，展示真实源帧与匹配检测框、由实际输入 tensor 反演的预处理预览、Profile/tensor/runtime 元数据、真实 PC 墙钟耗时、ONNX 完整 softmax 概率/TFLite classification 或 yolo_grid detection 结果；缺失模型、坏 Profile、不支持任务与未配置均显式显示状态/错误，错误状态不残留成功结果；不替换运行时主算法、不修改仿真状态；运行库路径仅通过参数/环境变量提供；手动 Run/F7 与 Auto-run 均通过后台 latest-wins worker 执行，UI 每帧订阅合并结果（状态导出 `execution=async_worker`、`async_busy`、`replaced_count`），Auto-run 不再依赖当前页面；
- 图形化算法工作区（Algorithm Workspace 页面，`A` 切换）：通过 `--algorithm-plugin=<shared-library>` 加载 C ABI v1 外部算法动态库，展示插件状态/加载错误、失败安全热重载（保留旧插件并显示重载错误）、对最新已交付观测帧的真实插件执行耗时、命令意图（速度/转向语义与数值）、DebugOutput 文本/检测框及匹配帧叠加/stale 提示；未配置/坏 ABI/缺失库显式报错不伪造结果；同样为独立观察面板，不替换运行时主算法；插件 `on_step` 在后台 latest-wins worker 执行，热重载前等待在途任务以保持失败安全；
- W5 检测模型切片（`ModelProfile` schema v2 支持 letterbox 与 `yolo_grid` 检测 Profile、YOLO 网格解码/逐类 NMS、`TfliteModelAlgorithm` 支持 float32/int8/uint8 量化转换与真实 TFLite 推理，分类/检测结果绑定源帧 `DebugOutput`；`config/models/yolo_grid_detection.example.json` 示例）；
- W6/W7 边界与实验切片（`IVehicleModel` 中性边界、脚本位姿 `TestPoseProvider`、非物理指令链替身 `TestVehicleStub` 并在遥测/元数据中醒目标记未标定；`MissionEngine` 已接入运行时世界事务并更新 `VirtualState.mission_events_recorded`；`VehicleCameraMount` 将权威车辆位姿映射到渲染相机，闭环演示输出 `pose_trace.csv`；示例 `config/missions/demo_fog_rescue_experimental.json`）；
- 世界语义与安全基线（示例场景虚拟道路/边界/QR 归入 Virtual World，实体交互属性显式化；交易式步进保证控制指令不影响过去物理区间；指令乱序/NaN 拒绝、转向噪声按语义分单位、时间与任务超时溢出检查、量化转换限幅顺序、动态库热重载并发互斥）。

- **LoongArch64 架构验证**：新增 `linux-loongarch64-cross` CMake preset 与 CI `loongarch64-cross` job，使用 LoongArch64 交叉工具链编译 core/algorithms、C ABI 插件与测试，并在 `qemu-loongarch64-static` 下运行全部测试；`fogre_behavior_probe` 输出固定 JSON，由 `tools/check_arch_behavior.py` 比较原生 x86_64 与 LoongArch64 的离散/浮点行为差异（当前 232 字段/68 浮点全部等价）；图形工作台仍仅在 PC 开发环境运行，不纳入 LoongArch 交叉构建。

- **目标芯片算法服务时序（Target Timing，实验/未标定）**：新增 `TargetTimingScheduler` 与 Runtime 集成，模拟单服务台串行目标处理时间；执行服务模式按任务类型独立调度（Observation latest-wins；Decision/Control 独立等待槽、绝对 deadline、加权公平 credits；Emergency 有界粘性 FIFO 不被普通任务覆盖），每类任务分离 `released/started/completed/dropped/deadline_missed` 统计并在 `AlgorithmTimingRecord` 记录 `task_kind/release_time_ns/start_time_ns`；结果在真实计算完成且目标完成时间到达后才应用，`--target-service-ms=<ms>` / `--target-realtime` 配置，实验日志/遥测/状态导出分别记录 PC 墙钟耗时、目标开始/完成时间与 deadline miss，不宣称仿真真实龙芯微架构；详见 ADR-044；
- **Developer Preview、C SDK 与实验场景包**：`examples/algorithms/` 提供无依赖 C ABI v2 示例插件（传统 CV 道路质心转向 + IMU/编码器/距离限速、无帧传感器融合限速）与 C ABI v3 多速率任务示例（`multirate_task_controller`：OBSERVATION/DECISION/CONTROL/EMERGENCY 位掩码与任务分派）；C ABI v3 新增任务感知入口/视图/ops 与 `accepted_task_kinds` 掩码，`DynamicAlgorithm` 按 v3→v2→v1 兼容加载并将 decision/control/emergency 任务转发给声明接受的插件，v1/v2 保持 observation-only；CMake install/export（`find_package(FogRescue CONFIG REQUIRED)` 链接 `FogRescue::Core` / `FogRescue::Algorithms`）与 CPack ZIP 包（含头文件、静态库、示例 DLL/SO、配置与文档）；新增 `config/scenes/exp_intersection_signs.json`（交叉口/斑马线/停止线/标牌/QR/雾区/物理桶/虚拟行人）与 `config/scenes/exp_fog_corridor.json`（雾区走廊/路肩/双雾区/标牌/路障/虚拟行人）及配套实验任务；实验性可配置双视角显示（`DualViewDisplayConfig`、`--display-layout=dual --dual-view-corner=tr|tl|br|bl --dual-view-fraction=F --dual-view-margin=F --dual-view-border-px=N`，默认关闭，非官方协议），主视角 + 可配置副视角画中画经核心合成进入比赛显示/拍屏链路，状态与 Manifest 显式记录 `experimental_not_official`；详见 [`docs/DEVELOPER_PREVIEW.md`](docs/DEVELOPER_PREVIEW.md)；
- **二进制帧旁路存储与回放（FGFS v3 + FRSQ 帧内/帧间无损压缩）**：`ExperimentFrameStore` / `FrameStoreReader` 将观测帧像素写入独立侧车文件 `experiment.frames.bin`（逐帧 CRC-32、按 `record_index` 索引、`frame_stride` 抽帧、`max_bytes` 硬上限，支持 `drop_new` 与 `drop_oldest` 原地压缩淘汰），观测事件只保留紧凑 `frame_store` 引用，不再用 Base64 膨胀 JSON；FGFS v2 记录头包含 per-record codec/stored 校验字段，FGFS v3 新增参考 H.264/H.265 的帧间 P 帧编码 `kFrsqInter`：16×16 块 SKIP 游程、整数 MV 运动估计/无损运动补偿、残差 COPY/DIFF/LUMA/INDEX/RAW 与块级 INTRA raw 回退；默认 `auto_frsq_inter` 同时评估帧内 FRSQ 与帧间预测并选择更小且严格小于原始大小者，兼容 `auto_frsq`（仅帧内）与 `raw`；GOP 关键帧间隔 `max_inter_frames` 默认 30，尺寸/格式变化、参考不可用、预算淘汰到关键帧边界或参考将被淘汰时自动退化独立关键帧，保证链式侧车始终可解码；`drop_oldest` 压缩淘汰在独立关键帧边界截断存活链；读取器兼容 v1/v2/v3，实测真实录制渲染帧总压缩约 71–208x（相对仅帧内再缩小 1.6–4.4x），逐比特往返一致；Manifest 升级为 v4 并记录 frame_store 身份/压缩策略/GOP；工作台 CLI `--frame-store=on|off --frame-store-budget-mb=N --frame-store-stride=N --frame-store-overflow=drop_oldest|drop_new --frame-store-compression=auto_frsq_inter|auto_frsq|raw --frame-store-gop=N`，状态 JSON 导出存储/压缩/帧间统计；Replay Workspace 与重仿真自动加载链式侧车并按引用校验/解码，显式报告缺失、损坏 CRC、无效文件名与已淘汰记录，同时兼容旧 Base64 日志；详见 ADR-041、ADR-042；
- **离线确定性重仿真与算法替换分支**：新增 `core/resimulation` 与 `fogrescue_resim` CLI（默认构建并安装到 Developer Preview `bin/`）：从 Manifest 重建场景/运行时/传感器/定位/碰撞/任务/多速率/目标时序/`TestVehicleStub` 或 `ExperimentalKinematicVehicleModel` 参数与初始位姿等配置，按原始提交时间注入录制帧（FGFS 侧车或旧内联 Base64，不合成像素），在全新确定性同步运行时上重执行并归一化对比事件（剔除挂钟耗时/代际/像素存储字段），支持同算法复现验证（`--require-match`）以及替换为 Demo/C ABI 插件/ONNX/TFLite 模型的分支实验；日志不完整/异步/中途参数变更或算法切换/已交付帧缺像素/非尾随缺帧均显式拒绝，末尾未观测 pending 帧后缀跳过并告警；详见 [`docs/DEVELOPER_PREVIEW.md`](docs/DEVELOPER_PREVIEW.md) 与 `docs/adr/036-offline-resimulation-and-branch-execution.md`；
- **实验性阿克曼/自行车运动学测试车辆（显式未标定参数）**：新增 `ExperimentalKinematicVehicleModel`（精确圆弧积分、前轮角/舵机显式映射/偏航率三种 `SteeringKind` 语义、速度与前轮角限幅、采样保持、NaN 安全、reset；`model_id=ExperimentalKinematicVehicleModel` 且 `UNCALIBRATED_EXPERIMENTAL_KINEMATIC_TEST_MODEL`），无任何实车假设默认值，必须显式提供 `--wheelbase-m --max-front-wheel-rad --max-speed-mps [--servo-to-wheel-rad]` 并 opt-in `--vehicle-model=kinematic_test`；默认仍为 `TestVehicleStub`；参数写入 Manifest `vehicle.parameters` 并可由 `fogrescue_resim` 重建；该模型仅用于转向/轨迹/任务交互测试，不代表实车动力学预测或 A12 标定；详见 ADR-037；
- **场景参数编辑工作区（Scene Workspace，`--page=scene` / 交互 `C` 键）**：首期离线场景编辑，数据文件保持权威：严格加载 schema v1 场景后可按实体调整位置/朝向/尺寸/可见性/传感器可见性与物理/虚拟碰撞标志、竞技场尺寸；每次修改经 `load_scene_from_json` 严格往返校验，非法修改（非有限数、非正尺寸、虚拟实体开启物理碰撞、QR 空标签等）被拒绝且不改变原值；`--scene-save=<path>` 以临时文件 + 原子替换保存新场景 JSON（不隐式覆盖源文件），状态导出 `scene_state.json`（实体列表、选中参数、dirty/edit_count/validation/save 状态）；修改在下次场景加载/运行生效，不私下改动运行中的世界状态；无头自动模式可生成截图与校验脚本 `tools/poc/verify_scene_workspace.py`；详见 ADR-047；
- **回放工作区增强**：支持离线回放倍速（`--replay-rate=<F>` ∈ [0.25, 8]，交互 `[` `]`）、按录制帧步进（`Frame<`/`Frame>` 按钮或 `,` `.`，`step_frame` 在带像素的 observation 事件间跳转并记录 `recorded_frame_events`/`frame_step_index`）、事件类型过滤与大小写不敏感搜索（`--replay-filter-kind=<kind>`、`--replay-search=<text>`、`F`/按钮循环类型、`Match<`/`Match>` 调用 `step_matching_event`），`replay_state.json` 导出 `playback_rate/event_kind_filter/event_search/matching_event_count/event_kinds/recorded_frame_events/frame_step_index`；详见 ADR-047；
- **随机过程与传感器故障/共享源扰动（实验/未标定）**：新增 `PeriodicTerm`（确定性周期项）、`RandomWalkProcess`（`increment = q * sqrt(dt) * xi` 随机游走）、`BurstFaultModel`（Healthy → Fault → Recovering → Healthy，概率/故障持续/恢复冷却状态机）；`SensorSuite` 支持按 `SensorDisturbanceChannel` 排序的 8×8 对称半正定协方差共享源设备扰动（IMU 三轴加速度/陀螺、编码器左右速度、距离偏移/方位；按固定周期采样保持、独立于物理步长，独立噪声仍走各自随机流）以及 IMU/编码器/各距离传感器的突发丢失（丢失样本 `valid=false`，距离无检测，持续期后自动恢复并进入恢复冷却）；`LocalizationPipeline` 增加随机游走漂移、确定性周期误差与突发丢失状态机；全部新配置写入 Manifest v4 `run_config` 并可由 `fogrescue_resim` 重建；详见 ADR-048；
- **龙芯 2K0300/2K0301 目标芯片参考画像（实验/非周期精确）**：依据公开厂商产品页/数据手册整理 `loongson_2k0300`/`loongson_2k0301` 画像（公开问答显示本届雾境驰援组可用 K300/K301，正式细则仍以官方最新规则为准）：LA264 单核最高 1.0 GHz、L1I/L1D 各 32 KiB、共享 L2 512 KiB、16 位 DDR4-1600（硬件 ECC）、2K0301 合封 4Gb=512 MiB RAM（2K0300 外置内存）、4×PWM/3 组 TIMER/8 通道 12 位 ADC/2×USB2.0/1×LCD/DVO/2×GMAC/4×CAN-FD/4×SPI/4×I²C/10×UART/106×GPIO、无 NPU/GPU/MIPI-CSI；`check_chip_resources` 校验外设/能力/RAM 约束；`TargetTimingConfig` 新增 `target_chip/effective_frequency_hz/reference_frequency_hz`，对显式服务时间做单核频率缩放 `ceil(service*ref/eff)`（未知芯片/超频/孤立频率/溢出显式拒绝），不模拟微架构周期；Workbench CLI `--target-chip` / `--target-chip-freq-hz` / `--target-service-reference-hz`，遥测/`workbench_state.json` 导出芯片频率字段，Manifest `run_config.target_timing.chip_profile` 记录完整画像摘要并由 `fogrescue_resim` 重建；详见 ADR-051；
- **场外定位融合实验模型（实验/未标定）**：新增 `LocalizationFusion`：仅消费测量输入（延迟场外定位样本 + 编码器平均速度 + IMU 偏航角速度），以单轮车运动学进行航位推算，并在有效定位到达时按 `position_gain`/`yaw_gain` 对“定位 `source_time_ns` 时刻的历史融合位姿”计算延迟创新并校正当前位姿（互补增益延迟校正；有界历史插值、偏航最短角包裹）；支持 `max_extrapolation_ns` 超时失效标记、无效定位忽略、reset/初始位姿种子与严格配置校验；不读取世界真值、不回写 `WorldState`，也不经 `ObservationBundle` 暴露给算法；Runtime 提供 `latest_fused_localization()`，Workbench 状态导出 `fused_localization`（`valid/dead_reckoning_only/localization_applied/校正量/speed/yaw_rate/uncalibrated`），CLI `--localization-fusion=on|off`（自动启用定位输入），Manifest `run_config.localization.fusion` 记录并由 `fogrescue_resim` 重建；详见 ADR-050；
- **实验性动态实体行为（停留巡逻/遇车让行/实体避让）**：`EntityBehaviorSpec` 支持 `dwell_patrol`（起始延迟、逐路点停留与 loop/pingpong 路径）、`yield_to_vehicle`（车辆进入配置半径时暂停，离开并延迟后恢复）与 `avoid_entities`（显式 `avoid_entity_ids` 目标实体进入 `avoid_distance_m` 时暂停，离开后经 `resume_delay_s` 冷却恢复；离散步进使用目标实体当前步位姿，非完整意图规划/社交行为机）；严格 JSON 加载器与示例 `config/behaviors/exp_intersection_pedestrians.json`、`config/behaviors/exp_crossing_avoidance.json`；`EntityDynamicsEngine::update_step(time, dt, physical_vehicle_pose, virtual_vehicle_pose)` 按实体所属世界选择 Physical Ground Truth 或虚拟任务位姿（旧单姿态重载保留；旧纯函数 `update(time)` 保持原 motion/path 语义），Runtime 将行为实体状态原子提交快照供碰撞/任务判定；VirtualObservedPose 在无有效定位样本时按 `localization_pose_policy`（Hold Last/Initial Pose/Invalid Display/显式 GroundTruthFallback）处理，不隐式回退真值；Manifest 记录并由 `fogrescue_resim` 重建；CLI `--entity-behaviors=<json>`；详见 ADR-039、ADR-044、ADR-049；
- **离线任意视角重渲染**：`run_resimulation()` 新增 `ResimulationStepObserver(time, WorldSnapshot const&)` 回调（初始状态与每物理步后），新增 `fogrescue_rerender` 工具（`FOGRE_BUILD_RENDERER=ON` 时构建/安装）：从 Manifest 重建 renderer 视图/显示/双视角/车辆相机/雾参数，按请求 `--time-ms` 选取不晚于请求的最近重仿真快照（零阶保持），对 developer/referee/competition/vehicle 任意视图输出 PNG 与 `rerender_report.json`（标注 `pose_source=virtual_ground_truth`、`optics_calibrated=false`、`vehicle_calibrated=false`）；缺 QR 资源/不可重仿真日志显式报错；新增 `tools/poc/verify_rerender.py`；详见 ADR-040；
- **实验录制视频导出（离线浏览器 HTML 预览 + H.264 MP4）**：新增默认构建/安装的 `fogrescue_video_export` CLI（仅依赖 Core，输入 `experiment.json` 或直接 FGFS v1/v2/v3 侧车），解码帧内/帧间链后输出单文件离线 `preview.html`（内置 PNG/Base64 播放器，支持播放/暂停/逐帧/滑块/循环/键盘控制，无网络/服务器依赖，Edge/Chrome/Firefox/Safari 直接打开）、`video.mp4`（PATH 或 `--ffmpeg` 发现外部 ffmpeg，libx264 High/yuv420p/CRF18/faststart，可被浏览器/常见播放器/视频平台接受；无 ffmpeg 时跳过并保留 HTML）、`poster.png` 与 `video_export.json`；支持 `--fps --stride --title --html-max-frames --crf --no-mp4`；新增 `core.video_export` 单元测试与 `tools/poc/verify_video_export.py`；详见 ADR-043；
- **任务跨线规则与 IMU 误差模型（实验/未标定）**：`MissionRuleType::kCrossLine`（`cross_line`）按世界平面线段 `line_start_m/line_end_m` 以无方向相邻有效位姿穿越判定（含端点、线段外不触发、线上点保持侧别、`repeat`/`event_label` 沿用、定位失效间隙默认 suppress / 可配置 `on_recovery: "trigger"` 仅在重构线段确实穿越时触发）；Workbench 任务事件/Manifest 与 `fogrescue_resim` 重建同步。`ImuSensorConfig` 新增 `accel_scale_error/gyro_scale_error`（`measured = ideal*(1+scale_error)+bias+...`，要求 > -1）与 `accel_bias_forward/left/up_mps2` 固定偏置，Manifest/重仿真重建；详见 ADR-052；
- **场景实体增删复制与俯视地图（Scene Workspace 二期，实验）**：`SceneEditor` 新增 `add_entity/remove_entity/duplicate_entity`（严格 JSON 往返校验、唯一/非空/有限校验，失败保留原文档）；`SceneWorkspace` 新增 `duplicate_selected`（`_copy` 唯一 id、x+0.1 m 偏移并选中）、`add_obstacle`（竞技场中心未标定示例现实障碍 `obstacle_added_N`，0.4×0.4×0.5 m）与 `remove_selected`；图形工作台 Scene 页左栏新增俯视地图面板（竞技场适配、网格、按 kind 着色与 yaw 旋转的实体足迹、选中强调、点击足迹选中实体），右栏新增 `Dup`/`Del`/`AddObs` 按钮；自动模式新增 `--scene-auto-ops=entities`（默认旧流程不变）；`verify_scene_workspace.py` 新增实体存在/缺失断言；详见 ADR-053；
- **Scene Workspace 三期：撤销/重做与地图交互（实验）**：`SceneEditor` 新增有界（128）撤销/重做历史（commit 快照前一文档与 edit_count，新编辑清空 redo，save/validate 不入历史，reset 清栈）；`SceneWorkspace` 新增 `undo/redo/move_selected_to` 与状态导出 `undo_depth/redo_depth`；新增无 GL 的 `workbench_ui/scene_map`（等比适配、光标锚定 zoom ∈ [0.5, 8]、平移中心限制、旋转矩形/圆柱足迹命中）；Scene 页支持滚轮缩放、右键/中键平移、左键拖拽实体实时预览并在释放时提交一次编辑、scissor 裁剪、`Undo`/`Redo` 按钮与 `Ctrl+Z`/`Ctrl+Y`；自动模式 `--scene-auto-ops=entities` 追加 undo/redo 往返，`verify_scene_workspace.py` 新增 `--expect-undo-depth/--expect-redo-depth`；详见 ADR-055；
- **场景反射率与布局诊断（实验/未标定）**：`EntityDefinition.range_reflectivity`（场景 JSON 可选 `"range_reflectivity"`，有限且 ∈ [0,1]，默认 1.0 保持旧行为）接入 `SensorSuite` 距离传感器返回概率 `reflectivity * exp(-extinction·range)`（0 确定性不返回、1 与旧随机序列一致、其余概率丢弃），`SceneEditor::set_entity_range_reflectivity` 与 Scene 页 `range_reflectivity` ±0.1 编辑；`SceneEditor::layout_warnings()` 提供非阻塞布局诊断（实体足迹越出竞技场 `out_of_arena`、物理可碰撞障碍重叠 `physical_overlap`），`scene_state.json` 导出 `layout_warning_count/layout_warnings`，Scene 页黄色提示，`verify_scene_workspace.py` 新增 `--expect-layout-warning-count`；详见 ADR-056；

**尚未完成**：完整动态虚拟行人行为机（意图规划/信号灯规则）、物理碰撞响应与虚实坐标同步（当前已补齐三类脚本化实验行为含 `avoid_entities` 离散避让与实体-实体重叠事件检测，但无意图规划/完整行为机、无物理碰撞动力学响应/推挤，且避让仅使用显式目标与当前步位姿）；场外定位融合/通信协议与实测标定（已补齐未标定互补增益延迟校正+编码器/IMU 航位推算的 `LocalizationFusion` 实验模型并接入 Runtime/Manifest/重仿真，仍缺官方场外定位协议、通信传输与实测标定）；完整传感器真实性/标定（已补齐随机游走、周期项、突发丢失状态机、传感器共享源协方差设备扰动与逐实体距离反射率实验模型，仍缺实测标定、入射角/材质频率响应/多径等真实效应）；C ABI 场外定位传输与长度化字符串/沙箱隔离；图形化场景拓扑/旋转缩放编辑（当前 Scene Workspace 支持离线参数修改、实体增删复制、撤销/重做、严格校验保存、非阻塞布局诊断（越界/物理障碍重叠提示，不阻止保存且不检查虚拟层重叠/路网拓扑）与俯视地图缩放/平移/拖拽移动实体，不含路径/拓扑编辑、拖拽旋转缩放或实体类型选择器，修改于下次加载生效）、完整 H.264/H.265 级视频编码（亚像素/变换/CABAC/B 帧等）、帧存储分段文件/多段直接删除（当前异步写队列与后台重写已实现，仍为单侧车文件）、非确定性/异步实验的任意时刻状态重建与分支状态保存（离线重渲染当前仅基于确定性重仿真 + Virtual GT 位姿，不重放定位噪声/拍屏曝光/滚动快门，异步/中途变更不支持）；官方双视角布局/协议与判罚位姿确认（当前仅为可配置实验契约）；经实测标定的屏幕/拍屏相机与真实雾区光学模型（当前为实验/未标定模型）；真实车辆动力学/轮胎/转向机构参数与闭环标定（A11/A12 保持 BLOCKED/未标定；运动学测试模型未使用实车测量参数，不可作为实车预测）；正式官方任务规则/评分/HIL 适配。

## 快速开始

### Windows（MSVC）

前置：Visual Studio 2022（或 Build Tools）含 MSVC v143 x64 工具链、CMake ≥ 3.25、Ninja。

```powershell
# configure + build + ctest（自动通过 vswhere / vcvars64 定位 MSVC）
pwsh -NoProfile -File tools/build.ps1
pwsh -NoProfile -File tools/build.ps1 -Preset windows-msvc-release -Clean

# 也可在 Visual Studio Developer PowerShell 中直接使用 CMake preset
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug
ctest --preset windows-msvc-debug
```

### Linux / WSL

```powershell
pwsh -NoProfile -File tools/build-wsl.ps1                                   # linux-gcc-debug（默认 WSL 发行版 Ubuntu-24.04）
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-release -Clean
```

在 Linux 环境中也可直接运行：

```bash
cmake --preset linux-gcc-debug
cmake --build --preset linux-gcc-debug
ctest --preset linux-gcc-debug
```

### 无头工作台演示（W4）

默认构建会生成无头工作台演示程序（使用确定性合成测试帧，非世界渲染器替代）：

```powershell
build/windows-msvc-debug/poc/workbench_demo/fogrescue_workbench_demo.exe config/scenes/demo_fog_rescue.json build/workbench_demo_out
# 输出 build/workbench_demo_out/experiment.json 与 experiment.csv
```

### Developer Preview 打包与示例插件（C SDK）

默认构建同时生成三个 C ABI 示例插件（两个 v2 + 一个 v3 多速率）；可生成可分发 ZIP 包并查看 [`docs/DEVELOPER_PREVIEW.md`](docs/DEVELOPER_PREVIEW.md) 中的 C SDK、实验场景库与实验双视角说明：

```powershell
cmake --preset windows-msvc-release
cmake --build --preset windows-msvc-release
cmake --build build/windows-msvc-release --target package
# 产物：build/windows-msvc-release/FogRescueSimulator-DeveloperPreview-*.zip

# 在图形工作台中以插件模式运行实验路口场景（需先生成 QR 占位贴图并构建 GUI）
uv run --extra poc python tools/poc/generate_qr_asset.py build/qr_exp_int.png EXP-INT-0001
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/exp_intersection_signs.json build/preview_int "EXP-INT-0001=build/qr_exp_int.png" --active-algorithm=plugin --algorithm-plugin=build/render-poc/examples/fogrescue_example_cv_road_centering.dll --sensors=on --mission=config/missions/exp_intersection_signs_experimental.json --auto-steps=160 --screenshot=build/preview_int/workbench.png --hidden

# 实验性双视角显示（默认关闭，非官方协议）
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/preview_dual "ES1-142-B-P4=build/render_poc/qr.png" --display-layout=dual --dual-view-corner=tr --dual-view-fraction=0.30 --auto-steps=120 --screenshot=build/preview_dual/workbench.png --hidden
uv run --extra poc python tools/poc/verify_workbench_gui.py build/preview_dual --screenshot build/preview_dual/workbench.png --expect-dual-view --expect-dual-view-corner tr

# 二进制帧侧车录制（输出 experiment.json + experiment.frames.bin）与离线回放
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/frame_store_out "ES1-142-B-P4=build/render_poc/qr.png" --frame-store=on --frame-store-budget-mb=64 --frame-store-stride=2 --auto-steps=160 --screenshot=build/frame_store_out/workbench.png --hidden
uv run --extra poc python tools/poc/verify_workbench_gui.py build/frame_store_out --screenshot build/frame_store_out/workbench.png --expect-frame-store
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/frame_store_replay "ES1-142-B-P4=build/render_poc/qr.png" --replay-log=build/frame_store_out/experiment.json --page=replay --auto-steps=1 --screenshot=build/frame_store_replay/workbench.png --hidden
uv run --extra poc python tools/poc/verify_replay_workspace.py build/frame_store_replay --screenshot build/frame_store_replay/workbench.png --expect-status loaded --expect-frame --expect-frame-store --expect-frame-source store

# 离线确定性重仿真：同算法复现验证 / 替换 C ABI 插件分支
build/windows-msvc-debug/poc/resim/fogrescue_resim.exe build/frame_store_out/experiment.json --algorithm=demo --out=build/resim_out.json --report=build/resim_report.json --require-match
build/windows-msvc-debug/poc/resim/fogrescue_resim.exe build/frame_store_out/experiment.json --algorithm=plugin --plugin=build/render-poc/examples/fogrescue_example_cv_road_centering.dll --out=build/resim_branch.json --report=build/resim_branch_report.json

# 离线任意视角重渲染（需构建渲染器；QR 资源按场景提供）
cmake --build build/render-poc --target fogrescue_rerender
build/render-poc/src/renderer/fogrescue_rerender.exe build/frame_store_out/experiment.json --out-dir=build/rerender_out --time-ms=100,250 --view=referee,vehicle,competition --algorithm=demo "ES1-142-B-P4=build/render_poc/qr.png"
uv run --extra poc python tools/poc/verify_rerender.py build/rerender_out --expect-view referee --expect-view vehicle --expect-view competition --expect-min-renders 6

# 导出可浏览视频（离线 HTML 播放器 + H.264 MP4；MP4 需 PATH 中或 --ffmpeg 指定 ffmpeg）
build/windows-msvc-debug/poc/video_export/fogrescue_video_export.exe build/frame_store_out/experiment.json --out-dir=build/video_export_out
uv run --extra poc python tools/poc/verify_video_export.py build/video_export_out --require-mp4
start build/video_export_out/preview.html
start build/video_export_out/video.mp4

# 实验性运动学测试车辆（未标定；参数必须显式提供）
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/kinematic_run "ES1-142-B-P4=build/render_poc/qr.png" --vehicle-model=kinematic_test --wheelbase-m=0.4 --max-front-wheel-rad=0.5 --max-speed-mps=1.2 --frame-store=on --frame-store-stride=1 --auto-steps=120 --hidden --screenshot=build/kinematic_run/workbench.png
uv run --extra poc python tools/poc/verify_workbench_gui.py build/kinematic_run --screenshot build/kinematic_run/workbench.png --expect-frame-store --expect-vehicle-model ExperimentalKinematicVehicleModel
```

### Python 工具环境（uv）

Python 工具脚本使用仓库根目录的 uv 管理环境（`.venv/` 仅在本地生成，不提交；`pyproject.toml` 与 `uv.lock` 纳入版本控制）：

```powershell
uv sync
uv run python tools/verify_baseline.py
uv run --extra poc python tools/poc/generate_qr_asset.py build/render_poc/qr.png   # 渲染/闭环演示需要 OpenCV
```

### 可选：正式渲染模块、渲染 PoC 与闭环演示

渲染目标默认关闭，需要网络拉取 raylib 5.5（FetchContent）与可用的 OpenGL 环境。仅需正式渲染器/阶段演示时使用 `-DFOGRE_BUILD_RENDERER=ON`；构建渲染 PoC 时使用 `-DFOGRE_BUILD_RENDER_POC=ON`（会自动启用正式渲染器）：

```powershell
cmake -S . -B build/render-poc -G Ninja -DCMAKE_BUILD_TYPE=Release -DFOGRE_BUILD_RENDER_POC=ON
cmake --build build/render-poc --target fogrescue_render_poc fogrescue_closed_loop_demo fogrescue_render_stage_demo
# 生成 QR 贴图后运行（示例，路径为相对路径）
uv run --extra poc python tools/poc/generate_qr_asset.py build/render_poc/qr.png ES1-142-B-P4
build/render-poc/poc/render_poc/fogrescue_closed_loop_demo.exe config/scenes/demo_fog_rescue.json build/render_poc/qr.png build/render_poc/closed_loop 320 240
uv run --extra poc python tools/poc/verify_closed_loop.py build/render_poc/closed_loop

# 四类视图 + 拍屏观测阶段演示（输出 developer/referee/competition_display/vehicle_camera/capture_camera 与元数据）
build/render-poc/src/renderer/fogrescue_render_stage_demo.exe config/scenes/demo_fog_rescue.json build/render_poc/stage "ES1-142-B-P4=build/render_poc/qr.png"
uv run --extra poc python tools/poc/verify_render_stage.py build/render_poc/stage
```

### 可选：图形化工作台主界面

图形工作台复用同一 raylib/OpenGL 构建（`FOGRE_BUILD_WORKBENCH_GUI=ON` 会自动启用渲染器）；界面为 ASCII 英文标签，所有光学/车辆参数显式未标定。默认自动尝试系统 UI 字体（Windows: Segoe UI / Consolas / Arial；Linux: DejaVu Sans / Liberation Sans），可用 `--font=<path>` 覆盖，加载失败回退 raylib 默认字体：

```powershell
cmake -S . -B build/render-poc -G Ninja -DCMAKE_BUILD_TYPE=Release -DFOGRE_BUILD_WORKBENCH_GUI=ON
cmake --build build/render-poc --target fogrescue_workbench_gui
uv run --extra poc python tools/poc/generate_qr_asset.py build/render_poc/qr.png ES1-142-B-P4
# 交互式窗口（Space 运行/暂停，S 单步，R 重置，1-5/Tab 切换视图，F5/F6 保存实验）
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/workbench_gui_out "ES1-142-B-P4=build/render_poc/qr.png"

# 离屏自动验证（隐藏窗口，输出真实 UI 截图、状态 JSON 与实验 JSON/CSV）
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/workbench_gui_out "ES1-142-B-P4=build/render_poc/qr.png" --auto-steps=200 --auto-param=demo_vision.slowed_speed_mps=0.35 --screenshot=build/workbench_gui_out/workbench.png --hidden
uv run --extra poc python tools/poc/verify_workbench_gui.py build/workbench_gui_out --screenshot build/workbench_gui_out/workbench.png --expect-param-name demo_vision.slowed_speed_mps --expect-speed 0.35

# 模型工作区真实推理（运行库路径通过 --ort-library/--litert-library 或环境变量 FOGRE_ORT_LIBRARY/FOGRE_LITERT_LIBRARY 提供）
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/model_ws_onnx "ES1-142-B-P4=build/render_poc/qr.png" --auto-steps=80 --page=model --model-backend=onnx --model-profile=config/models/tiny_color_classifier.json --model-path=tests/models/tiny_color_classifier.onnx --ort-library="<path-to-onnxruntime.dll-or-so>" --screenshot=build/model_ws_onnx/workbench.png --hidden
uv run python tools/poc/verify_model_workspace.py build/model_ws_onnx --screenshot build/model_ws_onnx/workbench.png --expect-status ready --expect-backend onnx

# 算法工作区 C ABI v1 插件（插件路径为共享库；测试目标会构建 test plugin）
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/algorithm_ws_ready "ES1-142-B-P4=build/render_poc/qr.png" --auto-steps=80 --page=algorithm --algorithm-plugin="<path-to-plugin-shared-library>" --screenshot=build/algorithm_ws_ready/workbench.png --hidden
uv run python tools/poc/verify_algorithm_workspace.py build/algorithm_ws_ready --screenshot build/algorithm_ws_ready/workbench.png --expect-status ready --expect-plugin-text "plugin_a step=1 gen=1" --expect-speed 0.4 --expect-steering-kind front_wheel_rad --expect-steering-value 0.1

# ONNX 检测模型工作区（schema v2 yolo_grid Profile；仓库内 8x8 检测夹具）
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/model_ws_onnx_det "ES1-142-B-P4=build/render_poc/qr.png" --auto-steps=160 --page=model --model-backend=onnx --model-profile=config/models/yolo_grid_detection_onnx_tiny.example.json --model-path=tests/models/tiny_yolo_detection.onnx --ort-library="<path-to-onnxruntime.dll-or-so>" --screenshot=build/model_ws_onnx_det/workbench.png --hidden
uv run --extra poc python tools/poc/verify_model_workspace.py build/model_ws_onnx_det --screenshot build/model_ws_onnx_det/workbench.png --expect-status ready --expect-backend onnx --expect-task detection

# 场景参数编辑工作区（离线校验保存；不覆盖源场景）
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/scene_ws_out "ES1-142-B-P4=build/render_poc/qr.png" --page=scene --scene-save=build/scene_ws_out/edited_scene.json --auto-steps=40 --screenshot=build/scene_ws_out/workbench.png --hidden
uv run --extra poc python tools/poc/verify_scene_workspace.py build/scene_ws_out --screenshot build/scene_ws_out/workbench.png --expect-status loaded --expect-dirty --expect-saved --expect-entity-count 7 --expect-save-count 1 --expect-selected-id obstacle_barrel_1 --saved-scene build/scene_ws_out/edited_scene.json

# 回放工作区倍速/过滤/录制帧步进选项
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/replay_ws_out "ES1-142-B-P4=build/render_poc/qr.png" --page=replay --replay-log=build/frame_store_out/experiment.json --replay-rate=2.5 --replay-filter-kind=observation --replay-search=frame_id --auto-steps=1 --screenshot=build/replay_ws_out/workbench.png --hidden
uv run --extra poc python tools/poc/verify_replay_workspace.py build/replay_ws_out --screenshot build/replay_ws_out/workbench.png --expect-status loaded --expect-frame --expect-frame-store --expect-frame-source store --expect-playback-rate 2.5 --expect-filter-kind observation --expect-min-matching-events 1
```

ONNX 模型推理测试需要本机可用的 ONNX Runtime 共享库（Windows `onnxruntime.dll` / Linux `libonnxruntime.so`），通过 `-DFOGRE_ORT_LIBRARY=<path>` 或环境变量 `FOGRE_ORT_LIBRARY` 提供；未提供时 `core.onnx_model` 标记为 `Skipped`。测试模型可由 `python tools/poc/generate_tiny_onnx_model.py tests/models/tiny_add.onnx` 与 `python tools/poc/generate_tiny_yolo_detection_onnx.py tests/models/tiny_yolo_detection.onnx` 生成（后者为无依赖手写 protobuf 的 8×8 → 2×2 YOLO 网格检测夹具，供 ONNX 检测后处理测试使用）。

TFLite/LiteRT 模型测试通过 `-DFOGRE_LITERT_LIBRARY=<path>` 或环境变量 `FOGRE_LITERT_LIBRARY` 提供 LiteRT 运行库；未提供时 `core.litert_model` 标记为 `Skipped`。设置 `-DFOGRE_TFLITE_MODEL=<path>` 或环境变量 `FOGRE_TFLITE_MODEL` 时额外验证本地复杂模型（如 mybike 5 类 INT8 模型），设置 `FOGRE_TFLITE_CUSTOM_OP_MODEL` 时额外验证含自定义算子的合法模型可导入。仓库内自带动态多 IO 夹具 `tests/models/tiny_dynamic_multi_io.tflite`（生成脚本 `tools/poc/generate_dynamic_tflite_model.py`）与 TFLite 分类夹具 `tests/models/tiny_tflite_classifier.tflite`（生成脚本 `tools/poc/generate_tiny_tflite_classifier.py`）；`core.tflite_model_algorithm` 使用该分类夹具并可选验证本地 mybike 检测模型。

## 持续集成（GitHub Actions）

`.github/workflows/` 包含三组工作流（Actions 均锁定到 commit SHA，所有任务设置 `timeout-minutes`）：

- **`ci.yml`**（push/PR 到 `main`、手动、可被发布工作流复用 `workflow_call`）
  - Windows MSVC Debug 构建与全部 CTest（warnings-as-errors）；
  - Ubuntu Linux GCC Debug 构建与全部 CTest（warnings-as-errors）；
  - **ASan + UBSan（含 LeakSanitizer）** 构建与全部 CTest（`linux-gcc-sanitize` preset，`halt_on_error=1`）；
  - **C++ 安全 lint 与 clang-format 检查**（`tools/lint_cpp.py`，固定 clang-format 22.1.8）：不禁止底层/激进写法（原始 `new/delete`、手动分配、C 字符串/输入函数等），但要求在同一行或上一行用 `// fogre-lint: handled <rule>: <处理方式>` 显式说明所有权/边界/释放等后果处理；
  - 公开基线清单校验（`uv sync --locked`）、文档完整性/链接门禁（`tools/check_docs.py`，含 ADR 元数据与报告索引校验）、问题审阅架构门禁（`tools/review/check_review_rules.py`：8 类 13 条规则覆盖时间因果、双世界语义、有界历史、热重载、指令安全、数值边界、算法隔离、工作流策略/安全加固与 CI 测试/覆盖率门禁，支持 `// fogre-review: allow <rule>: <原因>` 受控豁免）及其自测，以及 Python 工具语法检查；
  - **Linux GCC Release** 构建与全部 CTest；**gcov 行覆盖率门禁**（`linux-gcc-coverage` preset + `tools/check_coverage.py`，公开 CI 阈值 80%，排除依赖外部 ONNX Runtime/LiteRT 的模型运行库文件并在日志中列出）；所有 CTest 统一超时/标签并使用 `--output-on-failure --no-tests=error`；
  - **Windows Renderer/GUI Release 构建**（`FOGRE_BUILD_RENDERER=ON` + `FOGRE_BUILD_WORKBENCH_GUI=ON` + `FOGRE_BUILD_RENDER_POC=ON`）：编译正式渲染器、三页工作台与演示程序，并运行排除需要 OpenGL 隐藏窗口的 `core.render_observation_source` 之外的全部 CTest（含 `core.workbench_logic`）。
- **`workflow-lint.yml`**：固定 `ubuntu-24.04`，安装 shellcheck，先运行问题审阅架构的 `--category ci` 工作流策略门禁（Actions SHA/版本注释、permissions、concurrency、job timeout、review gate 接入、`persist-credentials: false`、禁止未受信任表达式直接进入 `run:`、只读权限检查），再由固定版本 `actionlint` v1.7.7 + shellcheck 校验 GitHub Actions 工作流语法与表达式。
- **`security.yml`**（push/PR 到 `main`、每周定时、手动）
  - **CodeQL C/C++ 分析**：CMake Debug 构建后生成 SARIF，并在任务内按 inline `codeql[rule]` 注释与文件级白名单评估，存在未豁免发现时失败；
  - **Gitleaks 密钥扫描**：固定版本 8.30.1 与 SHA-256 校验，按 `.gitleaks.toml` 扫描工作树。

本地复现：

```powershell
# C++ 安全模式 lint + 格式化检查（需要 clang-format 在 PATH）
uv run python tools/lint_cpp.py

# 文档链接与必需文件检查
uv run python tools/check_docs.py

# Linux ASan/UBSan + warnings-as-errors
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize
```

渲染、闭环演示与图形工作台需要网络与图形环境，不包含在默认 CI 中；复现方式见 `docs/adr/003-render-poc-raylib.md`、`docs/adr/017-formal-renderer-observation-chain.md`、`docs/adr/018-graphical-workbench-main-workspace.md`、`docs/adr/019-model-workspace.md`、`docs/adr/020-algorithm-workspace.md` 与 `docs/reports/`。

## 仓库结构

```text
FogRescueSimulator/
├── .github/               # GitHub Actions CI、PR/Issue 模板、CODEOWNERS、Dependabot
├── AGENTS.md              # 面向贡献者与自动化编码代理的开发约定
├── MANIFEST.json          # 公开需求基线文件清单与 SHA-256
├── CMakeLists.txt         # 顶层构建入口（C++20）
├── CMakePresets.json      # Windows MSVC / Linux GCC 的 Debug/Release (Ninja) presets
├── pyproject.toml / uv.lock  # uv 管理的 Python 工具环境
├── docs/                  # 需求基线、ADR、验证报告（见 docs/README.md）
│   ├── 01_SCOPE.md … 09_OPEN_QUESTIONS.md   # 需求与设计规范
│   ├── adr/               # 架构决策记录
│   └── reports/           # 工具链探测与构建/测试验证记录
├── spec/                  # 机器可读需求索引与样例配置草案（未标定）
├── cmake/                 # find_package(FogRescue) 导出配置模板
├── examples/              # C SDK 示例算法源码与 CMake（C ABI v2/v3，默认构建）
├── poc/resim/             # 离线确定性重仿真/分支执行 CLI（fogrescue_resim）
├── include/fogrescue/     # 公共头文件（c_api / core / algorithms / render）
├── src/core/              # 核心仿真库（时钟、事件、延迟、噪声、相机、观察帧、场景、运行时、C ABI 适配）
├── src/algorithms/        # 算法实现（DemoVisionAlgorithm、OnnxModelAlgorithm；独立库 FogRescue::Algorithms）
├── tests/                 # CTest 测试套件（52 项；ONNX/LiteRT 运行库相关推理项在无运行库配置时 Skipped）
├── third_party/           # vendored 依赖（nlohmann/json 3.11.3、ONNX Runtime C API、LiteRT C API 头文件）
├── tools/                 # 构建、校验与 PoC 验证脚本
├── poc/                   # 可选的渲染 PoC 与闭环演示（raylib 5.5）
└── config/                # 运行时配置（示例场景 config/scenes、模型 Profile config/models、实验任务规则 config/missions、实体行为 config/behaviors）
```

## 文档入口

- 需求与设计规范：`docs/01_SCOPE.md` 至 `docs/09_OPEN_QUESTIONS.md`
- 文档总索引：[`docs/README.md`](docs/README.md)
- 架构决策记录：[`docs/adr/`](docs/adr/README.md)
- 验证报告：[`docs/reports/`](docs/reports/)
- Developer Preview / C SDK 说明：[`docs/DEVELOPER_PREVIEW.md`](docs/DEVELOPER_PREVIEW.md)、[`docs/PLUGIN_CONTRACT.md`](docs/PLUGIN_CONTRACT.md)
- 开发与验收约定：[`AGENTS.md`](AGENTS.md)、[`docs/08_DELIVERY_AND_TESTS.md`](docs/08_DELIVERY_AND_TESTS.md)
- 机器可读草案：[`spec/README.md`](spec/README.md)

## 范围与边界

- 不集成数据集管理、标注、训练、模型转换或量化生产工具。
- YOLO 及其他模型均为可替换的算法组件，不作为系统中心依赖。
- 车辆动力学参数、轴距、舵机映射与正式竞赛规则尚未确认；相关配置必须显式标注为实验假设或未标定，不得作为官方事实使用。
- 真实模型推理、测试替身与未标定仿真必须明确区分，报告中逐项使用 PASS / FAIL / BLOCKED / NOT RUN。
- 仓库仅包含公开可分发的文档与代码，不包含未公开的内部资料、个人信息或凭据；公开演示视频仅通过 `docs/02_EVIDENCE.md` 中的链接引用。

## 第三方组件

- `third_party/nlohmann/json.hpp`：nlohmann/json 3.11.3，MIT License（见 `third_party/nlohmann/LICENSE.MIT`）。
- 渲染 PoC 通过 CMake FetchContent 拉取 raylib 5.5（MIT License），未直接提交进本仓库。
