# ADR-034: Developer Preview、C SDK 示例、实验场景包与可配置双视角

- **日期**：2026-12-15
- **状态**：Accepted
- **关联**：`docs/03_WORLD.md`、`docs/05_INTEGRATION.md`、`docs/06_WORKBENCH.md`、`docs/08_DELIVERY_AND_TESTS.md`、[ADR-017](017-formal-renderer-observation-chain.md)、[ADR-018](018-graphical-workbench-main-workspace.md)、[ADR-029](029-world-observation-fidelity-sprint3.md)、[ADR-033](033-system-semantics-sprint.md)

## 背景

System Semantics Sprint 之后，核心语义、回放与实验身份已具备，但面向队友实际开发与交付仍缺三块产品功能面：

- 场景库仅有单一演示场景，缺少道路/交叉口/交通标牌/多行人/多雾区等公开演示风格的结构化实验场景；
- 官方双视角显示协议尚未发布/确认，需要先提供可配置实验契约，而不是自行假定官方布局；
- 缺少可分发的 Developer Preview/C SDK 示例、`find_package` 导出与安装包，队友无法直接以 C ABI 开发传统 CV、小型神经网络与传感器融合算法。

## 决策

### 1. 实验性可配置双视角显示（默认关闭，非官方协议）
- `screen_camera.hpp` 新增 `DualViewCorner`、`DualViewDisplayConfig`，并作为 `DisplayConfig::dual_view` 字段（默认 `enabled=false`，`inset_fraction ∈ (0,0.8]`，`margin_fraction ∈ [0,0.25)`，`border_px ∈ [0,32]`）；`DisplayRefreshSchedule` 构造时校验布局配置。
- 新增纯函数 `compose_dual_view_image(main, inset, display)`：关闭时与 `compose_display_image` 逐像素等价；开启时主视角占满显示缓冲、副视角按目标宽高比适配到带边框角部画中画（超过可用高度时等比缩小）；所有非法尺寸/像素缓冲/布局抛 `std::invalid_argument`。
- Rendering：`RendererConfig::dual_view_camera` 可选（未指定时使用 `referee_camera`）；`kCompetitionDisplay` 且双视角开启、主视角定位有效时，用同一视图可见性规则渲染副视角并合成。`RenderedImage::dual_view_applied` 标记实际合成；`LocalizationPosePolicy::kInvalidDisplay` 的失效帧不叠加副视角，保持明确失效输出。
- Workbench：`WorkbenchSessionConfig::display_dual_view` 透传；默认副视角使用可配置的裁判俯视相机；CLI 新增 `--display-layout=single|dual --dual-view-corner=tr|tl|br|bl --dual-view-fraction=F --dual-view-margin=F --dual-view-border-px=N`（调参项需显式 `dual`）；状态 JSON、Manifest renderer meta 显式标记 `experimental_not_official`、角位置/比例/边框与 `dual_view_applied`；顶部徽标显示 `DISPLAY DUAL-VIEW EXP <corner>`。
- 开启双视角后画中画属于比赛显示缓冲，拍屏观测会看到副视角；这正是未来官方规则确认后的接入点，但当前明确不视为合规官方协议。

### 2. 结构化实验场景库（versioned, experimental_not_official）
- 新增 `config/scenes/exp_intersection_signs.json`（十字交叉道路、斑马线、停止线、STOP/SPEED_30/FOG_ZONE_AHEAD 标牌、QR `EXP-INT-0001`、雾区、物理桶、两名虚拟行人）与 `config/scenes/exp_fog_corridor.json`（雾区走廊、路肩、近/深双雾区、FOG_AHEAD/PEDESTRIAN_CROSSING 标牌、QR `EXP-COR-0002`、物理路障/锥桶、两名虚拟行人）。
- 配套实验任务规则 `config/missions/exp_intersection_signs_experimental.json` 与 `config/missions/exp_fog_corridor_experimental.json`（雾区进入/停留/离开、虚拟行人碰撞事件、超时）；动态实体路径继续通过已有 `--entity-path` 配置，不引入未确认的官方规则语义。
- 新增 `core.config_pack` 严格加载全部场景/任务/模型 Profile，并构造 `MissionEngine` 校验规则目标；场景状态必须为 `experimental_not_official`。

### 3. C SDK 示例算法（C ABI v2，纯 C、无第三方依赖）
- `examples/algorithms/cv_road_centering.c`：基于合规帧亮度/低饱和道路质心的比例转向，可选编码器差速/IMU 角速度阻尼/前置距离限速；无帧或无道路时减速不伪造检测。导出 `fogre_algorithm_get_ops_v2`。
- `examples/algorithms/sensor_fusion_speed_guard.c`：不要求相机帧，融合编码器速度、IMU 偏航角速度与前置距离传感器做限速/阻尼转向，验证传感器触发/realtime 无帧任务。
- 所有阈值/增益/限速在源码与文档中显式标为未标定占位参数，默认构建为共享库；`core.sdk_examples` 通过 `DynamicAlgorithm` 真实加载并验证有帧/无帧/限速/复位/调试输出。

### 4. 可安装/可分发 Developer Preview
- 顶层 CMake 增加 `GNUInstallDirs`、package config 模板 `cmake/FogRescueConfig.cmake.in`、导出集 `FogRescueTargets`（`FogRescue::Core`、`FogRescue::Algorithms`，通过 `EXPORT_NAME` 与项目内别名一致）与 CPack ZIP 配置（默认安装前缀目录 `FogRescueSimulator-DeveloperPreview-<version>`）。
- 安装内容：`fogrescue_core`/`fogrescue_algorithms` 静态库与头文件（排除未打包渲染库的 `include/fogrescue/render`）、示例插件动态库到 `bin/`、`config/`（场景/任务/模型 Profile）、`examples/` 源码与 `README.md`/`PLUGIN_CONTRACT.md`/`DEVELOPER_PREVIEW.md`。
- `docs/DEVELOPER_PREVIEW.md` 给出构建、打包、`find_package`、示例插件运行、场景库命令、双视角实验选项与已知限制；示例插件可执行目标名为 `fogrescue_example_cv_road_centering` / `fogrescue_example_sensor_fusion_speed_guard`。

## 后果与已知限制

- 双视角不是已确认官方协议；布局、角位置、是否作为算法输入、副视角相机均需在规则发布后重新确认；当前开启时副视角进入拍屏观测属于实验行为。
- 新增场景几何/标牌文本/任务规则仅为版本化实验数据，不宣称官方赛题；行人仍为脚本路径实体，无完整行为机/避让/实体-实体物理碰撞。
- 示例算法为目标接口演示与集成验证，不是竞赛成绩算法；其阈值/增益未标定，不能作为实车预测。
- 安装包仅包含核心 C/C++ SDK 与示例，不含图形工作台及模型运行库；Windows Debug 构建生成的包须由同配置消费者链接（CMake 导出的配置后缀），发布包应使用 Release 预设生成。
- A11/A12 继续 BLOCKED；长时二进制帧存储、场景编辑器、官方双视角/判罚协议仍未实现。
