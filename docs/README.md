# 文档索引

## 需求与设计规范

| 文档 | 内容 |
|---|---|
| [`01_SCOPE.md`](01_SCOPE.md) | 项目范围、已确认需求 R01–R09、交付优先级、非目标与时间边界 |
| [`02_EVIDENCE.md`](02_EVIDENCE.md) | 证据等级、公开规则资料索引、公开演示视频观察与尚缺资料 |
| [`03_WORLD.md`](03_WORLD.md) | 世界唯一权威、坐标约定、实体交互、四类视图、车辆接口边界 |
| [`04_TIME_AND_FIDELITY.md`](04_TIME_AND_FIDELITY.md) | 仿真时钟、端到端链路、随机过程、观测误差传播、真实性标定 |
| [`05_INTEGRATION.md`](05_INTEGRATION.md) | 算法/模型/硬件接口草案、真实模型导入、时序与 HIL |
| [`06_WORKBENCH.md`](06_WORKBENCH.md) | 工作台布局、实验工作流、可见遥测 |
| [`07_STACK_AND_ADR.md`](07_STACK_AND_ADR.md) | 技术栈候选、PoC Gate、模块依赖结构、ADR 状态 |
| [`08_DELIVERY_AND_TESTS.md`](08_DELIVERY_AND_TESTS.md) | 工作包 W0–W7、验收矩阵 A01–A14、示例实验场景 S01–S06 |
| [`09_OPEN_QUESTIONS.md`](09_OPEN_QUESTIONS.md) | 待决事项与规则变更管理 |
| [`REVIEW_ARCHITECTURE.md`](REVIEW_ARCHITECTURE.md) | 问题审阅架构：审阅类别、自动规则、受控豁免与 CI/工作流接入 |

## 架构决策记录（ADR）

- 目录与编写规则：[`adr/README.md`](adr/README.md)
- [`adr/000-baseline.md`](adr/000-baseline.md) — 工程基线与开发环境工具链探测
- [`adr/001-python-and-linux-dev.md`](adr/001-python-and-linux-dev.md) — Python 工具环境（uv）与 Linux/WSL 构建基线
- [`adr/002-public-release-sanitization.md`](adr/002-public-release-sanitization.md) — 公开基线确定与文档整理
- [`adr/003-render-poc-raylib.md`](adr/003-render-poc-raylib.md) — 渲染选型 PoC（raylib/OpenGL）与初始渲染路径
- [`adr/004-scene-json-and-nlohmann.md`](adr/004-scene-json-and-nlohmann.md) — 版本化场景 JSON schema v1 与 nlohmann/json 3.11.3
- [`adr/005-algorithm-isolation-and-sync-mode.md`](adr/005-algorithm-isolation-and-sync-mode.md) — 算法观测隔离（`on_init()` 不接收场景真值）与同步执行模式边界
- [`adr/006-algorithm-c-abi.md`](adr/006-algorithm-c-abi.md) — 算法 C ABI v1 纯 C 头文件与 `CAlgorithmAdapter` 进程内适配层
- [`adr/007-dynamic-algorithm-loading.md`](adr/007-dynamic-algorithm-loading.md) — 外部算法动态库加载（Windows/Linux）与暂停期原子热重载
- [`adr/008-onnx-model-backend.md`](adr/008-onnx-model-backend.md) — ONNX Runtime 动态加载与首版真实模型推理切片
- [`adr/009-model-profile-and-preprocess.md`](adr/009-model-profile-and-preprocess.md) — ModelProfile 合同、图像预处理与分类推理适配
- [`adr/010-async-algorithm-worker.md`](adr/010-async-algorithm-worker.md) — 异步算法 Worker 模式、latest-wins 队列、生命周期隔离与耗时记录
- [`adr/011-litert-tflite-backend.md`](adr/011-litert-tflite-backend.md) — LiteRT（TFLite）动态加载后端与复杂 INT8 检测模型原始推理
- [`adr/012-litert-arbitrary-legal-models.md`](adr/012-litert-arbitrary-legal-models.md) — 任意合法 TFLite 模型不因形状/IO 形态被拒绝；多 IO、动态 shape resize 与就绪状态
- [`adr/013-workbench-core-experiment-log.md`](adr/013-workbench-core-experiment-log.md) — W4 无头工作台核心、遥测、实验记录与回放
- [`adr/014-model-profile-v2-detection-tflite-algorithm.md`](adr/014-model-profile-v2-detection-tflite-algorithm.md) — ModelProfile v2 检测/letterbox 与 TfliteModelAlgorithm
- [`adr/015-vehicle-boundary-and-experimental-mission-engine.md`](adr/015-vehicle-boundary-and-experimental-mission-engine.md) — W6 车辆边界占位（TestPoseProvider/TestVehicleStub）与 W7 实验任务事件引擎
- [`adr/016-world-integration-and-transaction.md`](adr/016-world-integration-and-transaction.md) — 世界集成冲刺：步进事务因果性、双世界语义、任务/相机集成、有界事件流与安全边界
- [`adr/017-formal-renderer-observation-chain.md`](adr/017-formal-renderer-observation-chain.md) — 正式渲染模块、四类视图、虚拟显示屏/拍屏相机观测链路与实验雾光学
- [`adr/018-graphical-workbench-main-workspace.md`](adr/018-graphical-workbench-main-workspace.md) — 图形化工作台主界面（共享窗口、会话编排、五视图/观测/遥测/时间线/曲线与自动验证）
- [`adr/019-model-workspace.md`](adr/019-model-workspace.md) — 图形化模型工作区（ONNX/TFLite 真实模型导入、推理结果/耗时/预处理预览与错误状态）
- [`adr/020-algorithm-workspace.md`](adr/020-algorithm-workspace.md) — 图形化算法工作区（C ABI v1 插件加载、失败安全热重载、真实指令/DebugOutput 展示）
- [`adr/021-observation-causality-and-fidelity-sprint2.md`](adr/021-observation-causality-and-fidelity-sprint2.md) — 观测因果链与渲染调度修正（快照历史、曝光/滚动快门完成时间、跨刷新拍屏、观测防乱序、雾区 yaw、字节预算、GUI CI 构建）
- [`adr/022-active-algorithm-and-world-sensor-slice.md`](adr/022-active-algorithm-and-world-sensor-slice.md) — Active Algorithm Selection、异步主算法执行、动态实体运行时状态与 IMU/编码器/距离传感器切片
- [`adr/023-unified-async-workspace-service.md`](adr/023-unified-async-workspace-service.md) — 统一异步工作台推理服务（latest-wins worker、UI 结果订阅、页面无关 Auto-run）
- [`adr/024-offboard-localization-chain.md`](adr/024-offboard-localization-chain.md) — 独立场外定位链路（历史真值位姿延迟测量、噪声/漂移与独立写通道）
- [`adr/025-entity-paths-and-collision-events.md`](adr/025-entity-paths-and-collision-events.md) — 动态实体路径行为、碰撞交互事件与任务碰撞规则
- [`adr/026-fog-attenuated-range-sensors.md`](adr/026-fog-attenuated-range-sensors.md) — 雾区衰减的距离传感器观测模型（ToF/雷达实验切片）
- [`adr/027-loongarch-cross-build-and-behavior-probe.md`](adr/027-loongarch-cross-build-and-behavior-probe.md) — LoongArch64 交叉编译测试与跨架构行为差异探针
- [`adr/028-target-timing-service-model.md`](adr/028-target-timing-service-model.md) — 目标芯片算法服务时序模型（Target Timing 队列）
- [`adr/029-world-observation-fidelity-sprint3.md`](adr/029-world-observation-fidelity-sprint3.md) — World & Observation Fidelity Sprint III（定位入画面、传感器缓存/积分、多速率与 C ABI v2、几何一致性、物理雾解耦、控制权 epoch）
- [`adr/030-gui-usability-and-log-fixes.md`](adr/030-gui-usability-and-log-fixes.md) — GUI 实测问题修复（事件日志环形缓冲、遥测布局与碰撞语义、Use Demo 回切、ABI v1/v2 标签、无帧 DebugOutput 代际、道路丢失停车）
- [`adr/031-experiment-manifest-v2-and-replay-workspace.md`](adr/031-experiment-manifest-v2-and-replay-workspace.md) — 实验 Manifest v2（完整可复现配置元数据）与离线回放工作区（generation/时间/事件/播放/录制帧解码）
- [`adr/032-local-ci-model-runtime-environment.md`](adr/032-local-ci-model-runtime-environment.md) — 本地/CI 模型运行库环境自动接入（pip 安装 ONNX Runtime/LiteRT、环境发射脚本、CI 注入与 cross 隔离）
- [`adr/033-system-semantics-sprint.md`](adr/033-system-semantics-sprint.md) — System Semantics Sprint（Target Execution Service 与因果队列、三态位姿契约、定位失效策略、多速率任务、编码器基准、Manifest v3 哈希与回放排序）
- [`adr/034-developer-preview-and-experimental-scenes.md`](adr/034-developer-preview-and-experimental-scenes.md) — Developer Preview、C SDK 示例、实验场景包与可配置双视角（默认关闭/非官方协议、install/export/CPack）
- [`adr/035-binary-frame-store-and-replay.md`](adr/035-binary-frame-store-and-replay.md) — 二进制帧侧车存储 FGFS v1（CRC/索引/stride/有界压缩淘汰、Manifest v4、Replay 解析）
- [`adr/036-offline-resimulation-and-branch-execution.md`](adr/036-offline-resimulation-and-branch-execution.md) — 离线确定性重仿真与替换算法分支执行（Manifest 重建、录制帧注入、事件对比、`fogrescue_resim` CLI）
- [`adr/037-experimental-kinematic-test-vehicle.md`](adr/037-experimental-kinematic-test-vehicle.md) — 实验性阿克曼/自行车运动学测试车辆（显式未标定参数、CLI/Manifest/重仿真集成）
- [`adr/038-c-abi-v3-multirate-task-kinds.md`](adr/038-c-abi-v3-multirate-task-kinds.md) — C ABI v3 多速率任务类型契约（任务感知视图/ops、位掩码能力、兼容加载、多速率插件与示例）
- [`adr/039-experimental-entity-behaviors.md`](adr/039-experimental-entity-behaviors.md) — 实验性动态实体行为（dwell_patrol/yield_to_vehicle、逐步行为引擎、Manifest/重仿真集成）
- [`adr/040-offline-resimulation-rerender.md`](adr/040-offline-resimulation-rerender.md) — 基于确定性重仿真的离线任意视角重渲染（观察者快照回调、`fogrescue_rerender`）
- [`adr/041-frsq-lossless-frame-compression.md`](adr/041-frsq-lossless-frame-compression.md) — FGFS v2 与 FRSQ 面向仿真帧的无损压缩（QOI 风格帧编码、逐记录 codec、v1 兼容、实测 44–48x）
- [`adr/042-frsq-inter-frame-compression.md`](adr/042-frsq-inter-frame-compression.md) — 参考 H.264/H.265 的 FRSQ 帧间预测（I/P 帧、块跳过、整数运动补偿、残差）与 FGFS v3（实测总压缩 71–208x）
- [`adr/043-experiment-video-export.md`](adr/043-experiment-video-export.md) — 实验录制视频导出（离线单文件 HTML 浏览器播放器、外部 ffmpeg H.264 MP4、poster 与验证脚本）
- [`adr/044-system-correctness-sprint.md`](adr/044-system-correctness-sprint.md) — 系统正确性冲刺（按任务类型目标时序调度、任务生命周期统计与 TimingRecord、双域实体行为、定位缺失/失效策略）
- [`adr/045-audit-fixes-sprint.md`](adr/045-audit-fixes-sprint.md) — 全面审核问题修复（FRS-39–FRS-52：异步队列/目标时序/任务生命周期、任务规则有效性、异步帧存储与安全替换、代际 Manifest 与固定/闭环重仿真、视频导出时间轴/压缩/FFmpeg 生命周期、模糊测试边界）
- [`adr/046-experiment-integrity-sprint.md`](adr/046-experiment-integrity-sprint.md) — 端到端实验完整性与观测因果性冲刺（FRS-53–FRS-61 与 FRS-40/41 残余：Observation Tape、闭环因果快照与正式 Renderer 入口、异步提交回执/导出完整性、原子日志、时间域分离、恢复语义、不可变代际 Manifest 与资产身份、RA-015 审核回归门禁）
- [`adr/047-feature-surface-sprint.md`](adr/047-feature-surface-sprint.md) — 文档功能面补齐冲刺（ONNX `yolo_grid` 检测后处理与夹具/Profile、`core/scene_editor` 与 Scene Workspace 离线场景参数编辑/严格校验/原子保存、Replay 倍速/录制帧步进/事件过滤搜索与验证脚本）
- [`adr/048-sensor-stochastic-fidelity-sprint.md`](adr/048-sensor-stochastic-fidelity-sprint.md) — 传感器与随机过程真实性补齐（`PeriodicTerm`/`RandomWalkProcess`/`BurstFaultModel`、`SensorSuite` 共享源 PSD 设备扰动与突发丢失、定位随机游走/周期误差/突发故障、Manifest/重仿真重建）
- [`adr/049-world-interactions-sprint.md`](adr/049-world-interactions-sprint.md) — 世界交互补齐（实体足迹重叠几何、实体-实体重叠沿触发事件、Runtime/Workbench/Manifest/重仿真集成、`avoid_entities` 离散避让行为）
- [`adr/050-localization-fusion-sprint.md`](adr/050-localization-fusion-sprint.md) — 场外定位融合实验模型（`LocalizationFusion` 延迟互补校正 + 编码器/IMU 航位推算、Runtime/Workbench/Manifest/重仿真集成）
- [`adr/051-loongson-target-chip-profile.md`](adr/051-loongson-target-chip-profile.md) — 龙芯 2K0300/2K0301 目标芯片参考画像、资源/能力检查与目标时序频率缩放（`core/target_chip`、`TargetTimingConfig` 芯片字段、CLI/Workbench/Manifest/重仿真）
- [`adr/052-mission-cross-line-and-imu-error-model.md`](adr/052-mission-cross-line-and-imu-error-model.md) — 任务跨线规则（`cross_line` 无方向线段穿越、重复/恢复语义、Manifest/重仿真重建）与 IMU 比例误差/加速度计固定偏置实验模型
- [`adr/053-scene-entity-editing-and-map.md`](adr/053-scene-entity-editing-and-map.md) — 场景实体增删复制与俯视地图（Scene Workspace 二期：`SceneEditor` 生命周期 API、工作区实体操作、GUI 地图预览/点选与按钮、`--scene-auto-ops=entities`）
- [`adr/054-feature-sprint-review-fixes.md`](adr/054-feature-sprint-review-fixes.md) — 近期功能冲刺审核修复（R-01–R-09：代际起始 manifest epoch、回放帧时间排序、固定 tape 零 sample_id 与距离传感器顺序、便利重载身份保留、rerender 代际起点对齐/ONNX 检测、状态导出完整性同步、LocalizationFusion enabled 语义）
- [`adr/055-scene-workspace-undo-and-map-interaction.md`](adr/055-scene-workspace-undo-and-map-interaction.md) — Scene Workspace 三期（`SceneEditor` 有界撤销/重做、`SceneWorkspace` undo/redo/绝对坐标移动、纯逻辑 `scene_map` 缩放/平移/足迹命中、GUI 地图缩放/平移/实体拖拽与 Undo/Redo）
- [`adr/056-scene-reflectivity-and-layout-diagnostics.md`](adr/056-scene-reflectivity-and-layout-diagnostics.md) — 场景实体距离反射率（`range_reflectivity` 返回概率）与 Scene Workspace 非阻塞布局诊断（越界/物理障碍重叠）

## 验证报告

- [`reports/toolchain-probe.txt`](reports/toolchain-probe.txt) — 开发工具链探测原始输出（`tools/probe_toolchain.ps1` 生成）
- [`reports/2026-12-14-baseline-build.md`](reports/2026-12-14-baseline-build.md) — 工程基线整理与 Windows 构建链验证
- [`reports/2026-12-14-wsl-linux-build.md`](reports/2026-12-14-wsl-linux-build.md) — uv 环境与 WSL Ubuntu-24.04 下 Linux 构建验证
- [`reports/2026-12-14-w1-core.md`](reports/2026-12-14-w1-core.md) — W1 核心：时钟、事件调度、延迟队列、随机流、噪声与会话复位
- [`reports/2026-12-14-w1-perturbance-channel.md`](reports/2026-12-14-w1-perturbance-channel.md) — OU 相关噪声、共享源协方差与指令扰动通道
- [`reports/2026-12-14-w2-camera-observation-render-poc.md`](reports/2026-12-14-w2-camera-observation-render-poc.md) — 场景加载、相机投影、观察帧与 raylib 离屏渲染 PoC
- [`reports/2026-12-14-w2-w3-runtime-loop.md`](reports/2026-12-14-w2-w3-runtime-loop.md) — 运行时闭环、算法生命周期与 generation/异常隔离
- [`reports/2026-12-14-w2-w3-closed-loop-demo.md`](reports/2026-12-14-w2-w3-closed-loop-demo.md) — 真实渲染→像素视觉算法→指令记录闭环演示
- [`reports/2026-12-14-w3-c-abi-adapter.md`](reports/2026-12-14-w3-c-abi-adapter.md) — 算法 C ABI v1 与进程内适配层验证
- [`reports/2026-12-14-w3-dynamic-algorithm.md`](reports/2026-12-14-w3-dynamic-algorithm.md) — 外部算法动态库加载与热重载验证
- [`reports/2026-12-14-w5-onnx-model-slice.md`](reports/2026-12-14-w5-onnx-model-slice.md) — ONNX Runtime 动态加载与首版真实模型推理切片验证
- [`reports/2026-12-14-w5-model-profile-inference.md`](reports/2026-12-14-w5-model-profile-inference.md) — ModelProfile、图像预处理与分类模型推理适配验证
- [`reports/2026-12-14-cpp-memory-safety-review.md`](reports/2026-12-14-cpp-memory-safety-review.md) — C++ 内存安全（野指针/泄漏/UB/资源释放）审查与 Sanitizer 结果
- [`reports/2026-12-14-w2-w3-async-algorithm-mode.md`](reports/2026-12-14-w2-w3-async-algorithm-mode.md) — 异步算法 Worker 模式与耗时记录验证
- [`reports/2026-12-14-w5-litert-tflite-model.md`](reports/2026-12-14-w5-litert-tflite-model.md) — 复杂 INT8 TFLite 模型（mybike 5 类）LiteRT 后端导入与推理验证
- [`reports/2026-12-14-w5-litert-arbitrary-models.md`](reports/2026-12-14-w5-litert-arbitrary-models.md) — 任意合法 TFLite 模型导入、多输入多输出与动态形状推理验证
- [`reports/2026-12-14-w4-workbench-core.md`](reports/2026-12-14-w4-workbench-core.md) — W4 无头工作台核心、遥测、实验记录/回放与无头演示验证
- [`reports/2026-12-14-w5-detection-tflite-algorithm.md`](reports/2026-12-14-w5-detection-tflite-algorithm.md) — ModelProfile v2 检测/letterbox、YOLO 解码/NMS 与 TfliteModelAlgorithm 验证
- [`reports/2026-12-14-w6-w7-vehicle-mission-slice.md`](reports/2026-12-14-w6-w7-vehicle-mission-slice.md) — W6 车辆边界/未标定替身与 W7 实验任务事件规则验证（A11/A12 仍 BLOCKED）
- [`reports/2026-12-14-world-integration-fidelity-sprint.md`](reports/2026-12-14-world-integration-fidelity-sprint.md) — 世界集成冲刺：因果步进、场景语义、任务/相机集成、历史有界化与安全修复验证
- [`reports/2026-12-14-review-architecture-ci-gate.md`](reports/2026-12-14-review-architecture-ci-gate.md) — 问题审阅架构（RA 规则）、CI/workflow lint 接入与模板加固验证
- [`reports/2026-12-14-ci-workflow-review.md`](reports/2026-12-14-ci-workflow-review.md) — 对照 ArtFlow 的 CI / Workflow / Lint 审查与加固记录
- [`reports/2026-12-14-formal-renderer-observation-chain.md`](reports/2026-12-14-formal-renderer-observation-chain.md) — 正式渲染模块与真实观测链路（四视图/拍屏/雾光学/多QR/撕裂）验证报告
- [`reports/2026-12-14-graphical-workbench-main-workspace.md`](reports/2026-12-14-graphical-workbench-main-workspace.md) — 图形化工作台主界面（共享窗口、观测/遥测/时间线/曲线、实时调参、Reset 代际）验证报告
- [`reports/2026-12-14-model-workspace.md`](reports/2026-12-14-model-workspace.md) — 图形化模型工作区（ONNX/TFLite 真实推理、预处理预览、错误/未配置路径）验证报告
- [`reports/2026-12-14-algorithm-workspace.md`](reports/2026-12-14-algorithm-workspace.md) — 模型工作区两轮自审修复与算法工作区（C ABI 插件加载/重载/指令/DebugOutput）验证报告
- [`reports/2026-12-14-test-ci-workflow-hardening.md`](reports/2026-12-14-test-ci-workflow-hardening.md) — 测试体系、覆盖率门禁、CI Release/Sanitizer 与 Workflow 安全 lint 加强验证报告
- [`reports/2026-12-14-world-observation-fidelity-sprint2.md`](reports/2026-12-14-world-observation-fidelity-sprint2.md) — World & Observation Fidelity Sprint II（P1 因果链、雾几何、历史预算与 GUI CI 构建）验证报告
- [`reports/2026-12-14-active-algorithm-world-sensor-slice.md`](reports/2026-12-14-active-algorithm-world-sensor-slice.md) — 优先级 1/2 验证报告（活动插件/异步执行、动态实体与 IMU/编码器/ToF/雷达传感器切片）
- [`reports/2026-12-15-unified-async-workspace-service.md`](reports/2026-12-15-unified-async-workspace-service.md) — 统一异步工作台推理服务（Model/Algorithm Workspace 后台 latest-wins 执行与 UI 订阅）验证报告
- [`reports/2026-12-15-offboard-localization-chain.md`](reports/2026-12-15-offboard-localization-chain.md) — 独立场外定位链路（历史位姿延迟测量、噪声/OU 漂移、Runtime 观测附加与独立写通道）验证报告
- [`reports/2026-12-15-ci-test-workflow-hardening.md`](reports/2026-12-15-ci-test-workflow-hardening.md) — CI / Test / Workflow Lint 加强（跨平台工作区测试、覆盖率三重门禁、RA-014 最小权限卫生）验证报告
- [`reports/2026-12-15-entity-paths-collision-events.md`](reports/2026-12-15-entity-paths-collision-events.md) — 动态实体路径行为、碰撞交互事件与任务碰撞规则验证报告
- [`reports/2026-12-15-cpp-safety-compiler-ub-review.md`](reports/2026-12-15-cpp-safety-compiler-ub-review.md) — C++ 内存安全、异常安全与编译器优化系统性 Review（生命周期/RAII/C ABI/UB/溢出修复记录）
- [`reports/2026-12-15-research-audit-followup.md`](reports/2026-12-15-research-audit-followup.md) — Web 调研结果落地审查（TSan/Release+UBSan/加固编译、clang-tidy、fuzzing、插件契约、checked 像素预算）
- [`reports/2026-12-15-fog-attenuated-range-sensors.md`](reports/2026-12-15-fog-attenuated-range-sensors.md) — 雾区衰减距离传感器（ToF/雷达实验衰减与几何光程）验证报告
- [`reports/2026-12-15-loongarch-cross-build-behavior-diff.md`](reports/2026-12-15-loongarch-cross-build-behavior-diff.md) — LoongArch64 交叉编译、QEMU 测试与跨架构行为差异验证报告
- [`reports/2026-12-15-target-timing-service-model.md`](reports/2026-12-15-target-timing-service-model.md) — Target Timing 目标芯片算法服务时序模型验证报告
- [`reports/2026-12-15-sprint3-world-observation-fidelity.md`](reports/2026-12-15-sprint3-world-observation-fidelity.md) — World & Observation Fidelity Sprint III（虚实定位显示链路、多速率传感器/ABI v2、几何与雾语义、控制权隔离）验证报告
- [`reports/2026-12-15-gui-usability-and-log-fixes.md`](reports/2026-12-15-gui-usability-and-log-fixes.md) — GUI 实测问题修复验证报告（事件日志环形缓冲/Reset、遥测面板、Use Demo、ABI v1/v2、DebugOutput 代际、演示道路丢失停车）
- [`reports/2026-12-15-experiment-replay-and-manifest.md`](reports/2026-12-15-experiment-replay-and-manifest.md) — Experiment Manifest v2 与 Replay Workspace（离线回放页、generation/时间/事件/播放、录制帧解码）验证报告
- [`reports/2026-12-15-local-ci-model-runtime-environment.md`](reports/2026-12-15-local-ci-model-runtime-environment.md) — 本地 CI 环境补全（WSL/Windows 运行库、工具链安装、全预设无跳过与 LoongArch/QEMU 验证）报告
- [`reports/2026-12-15-system-semantics-sprint.md`](reports/2026-12-15-system-semantics-sprint.md) — System Semantics Sprint 验证报告（Target Timing、虚实位姿契约、定位策略、多速率调度、Manifest v3/回放/录制预算）
- [`reports/2026-12-15-developer-preview-sprint.md`](reports/2026-12-15-developer-preview-sprint.md) — Developer Preview / 实验场景库 / C SDK 示例 / 可配置双视角 / CPack ZIP 验证报告
- [`reports/2026-12-15-binary-frame-store.md`](reports/2026-12-15-binary-frame-store.md) — 二进制帧侧车存储（FGFS v1）与回放验证报告
- [`reports/2026-12-15-code-review-hardening.md`](reports/2026-12-15-code-review-hardening.md) — 业务逻辑 / 生命周期 / RAII / 异常输入与崩溃隐患审阅加固报告
- [`reports/2026-12-15-offline-resimulation.md`](reports/2026-12-15-offline-resimulation.md) — 离线确定性重仿真与替换算法分支验证报告
- [`reports/2026-12-15-experimental-kinematic-test-vehicle.md`](reports/2026-12-15-experimental-kinematic-test-vehicle.md) — 实验性运动学测试车辆与重仿真重建验证报告
- [`reports/2026-12-15-c-abi-v3-multirate-tasks.md`](reports/2026-12-15-c-abi-v3-multirate-tasks.md) — C ABI v3 多速率任务类型与示例插件验证报告
- [`reports/2026-12-15-entity-behaviors.md`](reports/2026-12-15-entity-behaviors.md) — 实验性动态实体行为（停留/让行）验证报告
- [`reports/2026-12-15-review-entity-abi-resimulation.md`](reports/2026-12-15-review-entity-abi-resimulation.md) — 实体行为 / C ABI v3 / 重仿真 / 生命周期审阅补充报告
- [`reports/2026-12-15-offline-rerender.md`](reports/2026-12-15-offline-rerender.md) — 离线确定性重仿真观察者与任意视角重渲染验证报告
- [`reports/2026-12-15-frsq-frame-compression.md`](reports/2026-12-15-frsq-frame-compression.md) — FRSQ 无损帧编码与 FGFS v2 侧车验证报告
- [`reports/2026-12-15-frsq-inter-frame-compression.md`](reports/2026-12-15-frsq-inter-frame-compression.md) — FRSQ 帧间预测（I/P 帧）与 FGFS v3 验证报告
- [`reports/2026-12-15-experiment-video-export.md`](reports/2026-12-15-experiment-video-export.md) — 实验录制视频导出（HTML 浏览器预览 + H.264 MP4）验证报告
- [`reports/2026-12-15-system-correctness-sprint.md`](reports/2026-12-15-system-correctness-sprint.md) — 系统正确性冲刺（FRS-35/36/37/38）验证报告
- [`reports/2026-12-15-audit-fixes-sprint.md`](reports/2026-12-15-audit-fixes-sprint.md) — 全面审核问题修复冲刺（FRS-39–FRS-52）验证报告
- [`reports/2026-12-16-experiment-integrity-sprint.md`](reports/2026-12-16-experiment-integrity-sprint.md) — 端到端实验完整性与观测因果性冲刺（FRS-53–FRS-61 与 FRS-40/41 残余）验证报告
- [`reports/2026-12-16-feature-surface-sprint.md`](reports/2026-12-16-feature-surface-sprint.md) — 文档功能面补齐冲刺（ONNX 检测 / 场景参数编辑 / 回放增强）验证报告
- [`reports/2026-12-17-sensor-stochastic-fidelity-sprint.md`](reports/2026-12-17-sensor-stochastic-fidelity-sprint.md) — 传感器与随机过程真实性补齐冲刺验证报告
- [`reports/2026-12-17-world-interactions-sprint.md`](reports/2026-12-17-world-interactions-sprint.md) — 世界交互补齐冲刺（实体-实体重叠事件与实体避让）验证报告
- [`reports/2026-12-17-localization-fusion-sprint.md`](reports/2026-12-17-localization-fusion-sprint.md) — 场外定位融合实验模型验证报告
- [`reports/2026-12-17-loongson-chip-profile-sprint.md`](reports/2026-12-17-loongson-chip-profile-sprint.md) — 龙芯目标芯片画像与目标时序频率缩放冲刺验证报告
- [`reports/2026-12-17-scene-mission-sensor-sprint.md`](reports/2026-12-17-scene-mission-sensor-sprint.md) — 任务跨线规则与 IMU 比例误差/加计偏置补齐验证报告
- [`reports/2026-12-17-scene-entity-edit-sprint.md`](reports/2026-12-17-scene-entity-edit-sprint.md) — Scene Workspace 二期（实体增删复制与俯视地图）验证报告
- [`reports/2026-12-17-review-fixes-sprint.md`](reports/2026-12-17-review-fixes-sprint.md) — 近期功能冲刺代码审核修复验证报告
- [`reports/2026-12-17-scene-workspace-undo-map-sprint.md`](reports/2026-12-17-scene-workspace-undo-map-sprint.md) — Scene Workspace 三期（撤销/重做与地图交互）验证报告
- [`reports/2026-12-17-scene-reflectivity-layout-sprint.md`](reports/2026-12-17-scene-reflectivity-layout-sprint.md) — 场景反射率与布局诊断验证报告

## 其他文档

- [`DEVELOPER_PREVIEW.md`](DEVELOPER_PREVIEW.md) — Developer Preview 运行与打包说明、C SDK 示例、实验场景库、双视角实验 CLI 与已知限制
- [`PLUGIN_CONTRACT.md`](PLUGIN_CONTRACT.md) — 外部算法插件 C ABI v1/v2 契约与示例插件说明
- [`REVIEW_ARCHITECTURE.md`](REVIEW_ARCHITECTURE.md) — 问题审阅架构规则

## 基线与配置

- [`../MANIFEST.json`](../MANIFEST.json) — 公开需求基线 15 个文件（`AGENTS.md`、`docs/01–09`、`spec/*`）的字节数与 SHA-256，可用 `uv run python tools/verify_baseline.py` 校验
- [`../spec/`](../spec/README.md) — 机器可读需求索引与样例配置草案（未标定，非正式 schema）
- [`../config/`](../config/README.md) — 运行时配置与示例场景目录
- [`../AGENTS.md`](../AGENTS.md) — 面向贡献者与自动化编码代理的开发约定
