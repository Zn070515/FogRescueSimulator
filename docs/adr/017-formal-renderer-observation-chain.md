# ADR-017: 正式渲染模块与真实观测链路

- **日期**：2026-12-14
- **状态**：Accepted（实验/未标定光学模型；图形工作台与实车标定仍待后续）
- **关联**：`docs/03_WORLD.md`、`docs/04_TIME_AND_FIDELITY.md`、`docs/06_WORKBENCH.md`、`docs/08_DELIVERY_AND_TESTS.md`、[ADR-003](003-render-poc-raylib.md)、[ADR-016](016-world-integration-and-transaction.md)

## 背景

此前 raylib 渲染仅存在于可选 PoC `poc/render_poc`，缺少正式模块边界：视图规则没有代码化、窗口与固定分辨率耦合、场景 `yaw_rad` 未应用、多个 QR 标记无法区分贴图、雾区只绘制线框、没有“虚拟摄像机→比赛显示屏→拍屏相机”观测链路，也没有可供后续工作台复用的标准图像缓冲接口。与此同时核心/CI 测试体系已经较完善，系统“真实展现”能力相对滞后。

## 决策

1. **可选正式渲染模块 `FogRescue::Render`**：
   - 新增 `src/renderer` 与 `include/fogrescue/render/` 公共接口，`WorldRenderer` 使用 PIMPL 隐藏 raylib/OpenGL 类型。
   - 新增构建选项 `FOGRE_BUILD_RENDERER`（默认 OFF）；`FOGRE_BUILD_RENDER_POC=ON` 时自动启用。raylib 5.5 仍通过 CMake FetchContent 拉取，默认核心构建与 CI 不依赖网络、raylib 或 GPU。
   - 渲染器只消费不可变 `WorldSnapshot`（场景与车辆位姿），不推进、不修改世界状态；每帧使用独立固定分辨率 `RenderTexture2D`，窗口尺寸不影响输出（实测评测 64/320/800 像素级一致）。
2. **核心纯模型先于后端**：
   - `core/render_model` 将四类视图（开发者/裁判/比赛显示/车辆摄像头）的实体可见性与能力标记代码化：开发者视图允许调试叠加；只有比赛显示/车辆摄像头属于算法输入视图；开发者/裁判视图永远不得作为算法输入。
   - `core/fog` 实现实验性雾区光学：以相机到实体中心视线与 `fog_zone` 轴对齐盒体求交，累计光程与光深，`T = exp(-optical_depth)`；低于阈值时实体在观察视图被完全遮挡，部分透射时颜色向雾色混合。
   - `core/screen_camera` 实现整数纳秒显示刷新时刻表、固定分辨率显示合成（contain/fill）、拍屏相机行采样（滚动快门）、径向畸变 `(1 + k1 r² + k2 r⁴)`、曝光增益夹紧与跨刷新撕裂行记录。模型均为确定性 CPU 实现，可在默认 CI 中无 GPU 单测。
3. **真实观测链路**：
   - 车辆相机位姿由快照车辆位姿经 `VehicleCameraMount` 映射。
   - 比赛显示视图按固定显示分辨率合成到有界显示刷新历史（最多 4 帧）；拍屏相机按 `exposure_start_ns + row * line_time_ns` 选取各行活跃的显示刷新帧，产生真实跨刷新行撕裂；观测帧 `source` 标记为 `kScreenCapture`。
   - `RenderObservationSource` 按仿真时间驱动刷新与采集调度，不拥有/推进时钟，不泄露未来信息；同刻刷新先于采集；支持 `kVirtualCamera` 直出模式与 `kScreenCapture` 完整模式。
   - 观测帧与调试叠加严格隔离：开发者视图的真值标记/相机视锥/隐藏实体高亮只存在于开发者视图。
4. **场景渲染修复与资源**：
   - 所有实体应用 `yaw_rad`；box/cylinder/plane/zone 分别按语义绘制；`qr_marker` 按 `label` 映射 `qr_assets` 贴图，支持多 QR；缺少贴图时显式抛出 `RenderInitError`，不伪造可解码二维码。
5. **演示与验证**：
   - `fogrescue_closed_loop_demo` 迁移为使用正式渲染器与完整拍屏链路，保持原有输出文件与 `verify_closed_loop.py` 兼容，并输出 `vehicle_model=TestVehicleStub calibrated=0 optics_calibrated=0`。
   - 新增 `fogrescue_render_stage_demo` 与 `tools/poc/verify_render_stage.py`，导出 `developer.png`、`referee.png`、`competition_display.png`、`vehicle_camera.png`、`capture_camera.png`、`render_metadata.json`，支持 `--window`、`--pose`、`--fog-density`、`--tear-demo` 验证选项。
6. **未标定声明**：所有相机安装、显示刷新、拍屏曝光/读出/畸变与雾区光学参数均为实验假设，配置和元数据显式标记 `optics_calibrated=false`，不得表述为真实屏幕/相机/雾区标定结果。

## 后果与限制

- 新增默认 CI 单测 `core.render_model`、`core.fog`、`core.screen_camera`；Windows 30/30 tests passed，WSL ASan/UBSan/LSan 26 passed + 4 skipped（ONNX/LiteRT 本地运行库缺失）。
- Windows 本地完成真实 raylib 渲染验证：单/多 QR 经 OpenCV 真实解码、雾区高密度遮挡后不可解码、滚动快门行撕裂可见、车辆位姿驱动相机且固定相机裁判视图不变、yaw 生效、窗口尺寸无关。
- 已知限制（如实保留）：
  - Linux/WSL 下 raylib 渲染未运行（NOT RUN），需要图形依赖；
  - 雾区模型为中心视线 + 轴对齐盒体近似，忽略盒体 yaw、散射、湍流与空间非均匀密度；
  - 拍屏径向畸变与曝光增益是实验图像域近似，尚未实现真实镜头标定、摩尔纹、像素结构与屏幕偏振/视角效应；
  - 显示刷新与采集使用调用时刻传入的快照，未建立独立渲染线程与显示刷新硬件时序模型；
  - 图形化工作台界面、场景/模型工作区未实现；A11/A12（真实车辆闭环/标定）仍 BLOCKED。
