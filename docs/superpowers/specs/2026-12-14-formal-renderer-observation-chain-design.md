# 正式渲染与真实观测链路设计规格

- **日期**：2026-12-14
- **状态**：Accepted（设计已由用户确认）
- **关联**：`docs/03_WORLD.md`、`docs/04_TIME_AND_FIDELITY.md`、`docs/06_WORKBENCH.md`、`docs/08_DELIVERY_AND_TESTS.md`、[ADR-003](../../adr/003-render-poc-raylib.md)、[ADR-016](../../adr/016-world-integration-and-transaction.md)

## 1. 目标与边界

将 `poc/render_poc` 的渲染能力提升为正式可选渲染模块 `FogRescue::Render`，形成“世界快照 → 四类视图 → 虚拟显示屏 → 拍屏相机 → 观测帧”的真实展现与观测链路：

- 渲染器只消费不可变 `WorldSnapshot`（场景与车辆位姿），不推进、不修改世界状态；窗口缩放不改变固定分辨率输出。
- 默认核心构建与 CI 不依赖 raylib、OpenGL 或网络；渲染模块由 `FOGRE_BUILD_RENDERER=ON` 启用，`FOGRE_BUILD_RENDER_POC=ON` 保持兼容并自动启用渲染模块。
- 本轮不实现图形工作台界面；四类视图与观测帧以标准内存图像缓冲暴露，供后续工作台直接复用。
- 相机安装、显示屏刷新、拍屏相机、镜头畸变与雾区光学参数均为**实验/未标定**假设：配置结构显式标记，演示输出打印 `optics_calibrated=0`，不写入正式竞赛事实。
- 不新增训练、数据集、标注、模型转换或量化生产能力；不改变既有公共核心接口语义。

## 2. 模块划分

### 2.1 `fogrescue_core` 纯模型（默认 CI 可单测）

- `include/fogrescue/core/render_model.hpp`、`src/core/render_model.cpp`
  - `ViewKind`：`kDeveloper`、`kReferee`、`kCompetitionDisplay`、`kVehicleCamera`。
  - `entity_visible_in_view(EntityDefinition const&, ViewKind)`：
    - 开发者视图：`visible == true`（允许显示 `observation_visible == false` 的实体与调试叠加）。
    - 裁判视图：`visible == true`，无调试叠加。
    - 比赛显示视图：`vehicle_camera_visible()` 即 `observation_visible == true`。
    - 车辆摄像头观测：同比赛显示视图，无调试叠加、无显示/拍屏退化，供直出模式与对比验证。
  - `RenderedViewMetadata` 仅描述视图类型、世界时间、宽高、是否允许调试叠加、是否可输入算法与未标定标记，不携带真值给算法。
- `include/fogrescue/core/fog.hpp`、`src/core/fog.cpp`
  - `FogOpticalConfig`：`density_per_m`、`fog_color_rgb`（0–255）、`fully_obscured_transmittance`、`max_path_m`（实验参数，默认值标注未标定）。
  - 对轴对齐 `fog_zone` 盒体（按 `Placement`/`extent_m` 构造世界空间 AABB）做射线-盒体求交，返回视线在多段雾区中的累计光程（受 `max_path_m` 限制）。
  - `compute_fog_attenuation(origin_m, target_m, scene, config)` 返回 `optical_path_m`、`transmittance = exp(-density_per_m * optical_path_m)`、`obscured = transmittance < fully_obscured_transmittance`。
  - `apply_fog_to_color(rgb, transmittance, fog_color_rgb)` 将颜色向雾色混合；非有限输入显式拒绝或夹紧。
  - 文档化近似：以相机到实体代表点的中心视线代表实体可见性，不模拟散射/湍流；这是可测试的实验模型而非标定光学。
- `include/fogrescue/core/screen_camera.hpp`、`src/core/screen_camera.cpp`
  - `DisplayConfig`：固定宽高、刷新周期 `refresh_interval_ns`、刷新相位 `refresh_phase_ns`、布局 `fit`（填充背景或居中留边）。
  - `DisplayRefreshSchedule`：给定任意仿真时刻返回最近一次已完成的刷新时刻，避免累计浮点漂移（整数纳秒运算）。
  - `DisplayFrameView`：一次显示刷新的只读视图（刷新时刻、宽高、RGB8 像素、字节跨度），用于 CPU 拍屏合成。
  - `ScreenCaptureCameraConfig`：固定输出宽高、曝光时间 `exposure_ns`、行读出时间 `line_time_ns`、径向畸变 `k1`、`k2`、参考曝光与增益范围（实验参数）。
  - `RowSampleTiming` / `capture_screen_pixels(history, capture_config, exposure_start_ns, output)`：
    - 每行采样时刻为 `exposure_start_ns + row * line_time_ns`；
    - 选取刷新时刻不晚于该行采样时刻的最新显示帧；跨刷新时产生真实行撕裂边界；若无已刷新历史，则使用最早的可用显示帧并在结果中标明 `used_before_first_refresh`；
    - 畸变以归一化像素坐标 `r^2 = x^2 + y^2`、`(x', y') = (1 + k1 r^2 + k2 r^4) * (x, y)` 映射输出像素到显示像素，越界填背景色；
    - 曝光增益按 `exposure_ns / reference_exposure_ns` 夹紧到配置范围，作为实验近似，不冒充传感器物理模型；
    - 所有像素运算使用确定性整数/浮点，固定输入得到固定输出。
  - 结果结构包含 `capture_time_ns`（曝光起始）、`completed_time_ns`、`exposure_start_ns`、`used_before_first_refresh`、撕裂行边界列表（用于测试与遥测），像素缓冲为 RGB8。

### 2.2 `FogRescue::Render` 可选模块（`src/renderer`）

- `include/fogrescue/render/renderer.hpp`、`src/renderer/raylib_backend.cpp`、`src/renderer/world_renderer.cpp`
  - 中性接口隐藏 raylib：`WorldRenderer` 使用 PIMPL，公开接口不包含 raylib 类型。
  - `RendererConfig`：
    - 固定视图分辨率（默认 720×540）；`CameraPose` 配置的开发者/裁判相机；
    - `VehicleCameraMount`；`DisplayConfig`；`ScreenCaptureCameraConfig`；
    - `FogOpticalConfig` 与各雾区密度覆盖（光学参数未标定）；
    - `qr_assets`：`label -> PNG 路径` 映射，支持多 QR；缺失贴图显式报告而不是伪造可解码 QR；
    - `RenderBackendOptions`（隐藏窗口尺寸仅用于初始化，不影响固定分辨率输出）。
  - 初始化/加载资源失败抛出 `RenderInitError`（含原因），不得静默回退为假图。
  - `render_view(WorldSnapshot const&, ViewKind, TimeNs capture_time_ns) -> RenderedImage`：
    - 返回 RGB8 像素缓冲、宽高、视图类型、相机位姿与世界时间；供开发者/裁判/比赛显示/摄像头直出视图使用。
    - 开发者视图绘制真值调试标记、相机视锥与车辆轨迹；其他视图不绘制任何调试叠加。
    - 场景实体应用 `yaw_rad`；box/cylinder/plane/zone 形状正确绘制；`qr_marker` 按标签贴图，平面朝向遵循实体 yaw；图像朝向与现有 top-down PNG 一致。
    - 观察类视图按 `entity_visible_in_view` 过滤，并对实体应用 `FogOpticalConfig` 衰减/全遮挡隐藏；雾区不绘线框或以透明体形式仅在开发者视图显示。
    - 渲染使用独立 `RenderTexture2D`，不依赖窗口尺寸；每帧从纹理读回后翻转并转换为 RGB8。
  - `refresh_display(WorldSnapshot const&, TimeNs refresh_time_ns)`：渲染比赛显示视图到固定分辨率显示缓冲，写入有界显示帧历史（默认最多保留 4 帧，足够覆盖曝光/滚动快门窗口），返回实际刷新时刻。
  - `capture_observation(std::uint64_t frame_id, std::uint64_t generation, TimeNs exposure_start_ns) -> Frame`：
    - 使用显示帧历史与 `capture_screen_pixels` 生成 `Frame(source=kScreenCapture)`，固定输出分辨率，`capture_time_ns = exposure_start_ns`。
    - 不将调试叠加写入观测像素；像素格式转换为 `PixelFormat::kRgb8`。
  - `latest_display_image()`、`latest_view_image(ViewKind)`：供工作台展示的有界缓存，读取不影响权威世界。
  - 所有资源在析构中释放（RenderTexture、Model、Texture、窗口初始化的成对清理），不得泄漏。
- `include/fogrescue/render/observation_source.hpp`、`src/renderer/observation_source.cpp`
  - `RenderObservationSource`：由仿真时间驱动的显示刷新与拍屏调度器，不拥有时钟、不推进世界。
  - 配置：`ObservationChainMode::kVirtualCamera` 或 `kScreenCapture`；采集周期 `capture_period_ns`、采集相位；显示刷新由 `DisplayConfig` 决定；内部帧号自增与 `session_generation` 过滤（reset 时清理调度状态）。
  - `advance(WorldSnapshot const&, TimeNs now_ns)` 返回 `std::vector<Frame>`：在到期时刻先执行显示刷新（刷新时刻 <= now），再执行拍屏或直出采集；帧的 `capture_time_ns` 为曝光起始或直出采样时刻，且不早于世界快照时间。
  - 直出模式生成 `Frame(source=kVirtualCamera)`，完整模式生成 `Frame(source=kScreenCapture)`；两种模式都不含调试叠加。

### 2.3 场景与渲染修复

- `yaw_rad` 应用于所有实体绘制（围绕实体世界 Z 轴旋转），包括 QR 平面与圆柱/盒体。
- 每个 `qr_marker` 按其 `label` 查找 `qr_assets`；同一标签可共享贴图；无贴图时初始化或渲染前显式报错（错误信息含实体 id 与 label）。
- `plane` 与 `zone` 按语义绘制（例如雾区在开发者视图用线框/半透明体，道路等平面正确朝向），避免所有非盒体统一退化为盒体。
- 观察帧严格不包含 `observation_visible == false` 的实体、不包含开发者调试标记。

## 3. 数据流

```text
WorldSnapshot (scene + vehicle_pose + mission state)
        │
        ├─► Developer view (debug overlays allowed, NOT algorithm input)
        ├─► Referee view (virtual scene, no debug overlays)
        └─► Competition display view (vehicle camera mount)
                  │ fixed-resolution virtual display refresh schedule
                  ▼
          Display frame history (bounded)
                  │ rolling shutter line timing + radial distortion + exposure model
                  ▼
          ScreenCapture Frame (kScreenCapture) ──► SimulationRuntime::submit_frame
        (optional direct path: VirtualCamera Frame (kVirtualCamera) → submit_frame)
```

车辆位姿来自 `WorldSnapshot.physical.vehicle_pose`，经 `camera_pose_from_vehicle_pose` 与 `VehicleCameraMount` 映射；渲染器/调度器不写回世界状态。

## 4. 集成与演示程序

- 现有 `fogrescue_closed_loop_demo` 迁移为使用 `WorldRenderer` + `RenderObservationSource`（完整 `kScreenCapture` 链路）；保持既有输出文件名与 `tools/poc/verify_closed_loop.py` 兼容，继续输出 `pose_trace.csv`、指令溯源、`debug.txt`，并打印 `vehicle_model=TestVehicleStub calibrated=0 optics_calibrated=0`。
- 新增可选演示目标 `fogrescue_render_stage_demo`：加载场景，输出 `developer.png`、`referee.png`、`competition_display.png`、`vehicle_camera.png`、`capture_camera.png` 与 `render_metadata.json`（视图类型、分辨率、世界时间、刷新/曝光参数、`calibrated=false`、`source`）。不把该演示画面用于算法输入之外的目的。
- 构建：
  - 顶层新增 `option(FOGRE_BUILD_RENDERER "Build formal optional renderer module (requires raylib via FetchContent)" OFF)`；
  - `FOGRE_BUILD_RENDER_POC=ON` 时自动启用 `FOGRE_BUILD_RENDERER` 并保留现有目标名；
  - raylib 的 FetchContent 统一放在 `src/renderer/CMakeLists.txt`，避免重复拉取；
  - 默认构建与 CI 不启用渲染器，仍可离线构建与运行全部核心测试。

## 5. 测试与验收

默认 CI（不依赖 GPU/网络）新增 core 单测：

- `core.render_model`：四类视图实体可见性规则，确保开发者视图与算法观测隔离。
- `core.fog`：射线-盒体累计光程、透射率指数关系、全遮挡阈值、颜色衰减边界、非有限/退化输入处理、无雾区恒等。
- `core.screen_camera`：刷新周期/相位整数时刻表；滚动快门跨刷新产生确定撕裂行；无刷新历史标志；畸变 k=0 恒等、非零确定性映射与越界背景填充；曝光增益夹紧与时间戳记录。
- 与现有 `core.vehicle`/`core.camera` 结合：车辆位姿变化驱动相机位姿与投影一致。

可选渲染构建验证（本地 Windows，记录为实测）：

- 四视图固定分辨率且像素互不相同；窗口尺寸 320×240 与 800×600 输出一致；
- 车辆位姿变化驱动车辆相机视图变化；
- 多 QR 标记各自贴图可被 OpenCV 真实解码；
- 雾区遮挡后目标实体在观察帧中不可见/衰减；
- 拍屏帧与直出帧来源标记正确，跨刷新撕裂行为可观测。

文档与报告：

- 新增 ADR-017 记录正式渲染模块边界、未标定光学假设与构建开关；
- 新增验证报告，逐项使用 PASS / FAIL / BLOCKED / NOT RUN，明确区分真实推理/真实渲染/测试替身/未标定仿真；
- 更新 `README.md` 当前状态与运行方式；不修改 `MANIFEST.json` 覆盖的基线文档。
