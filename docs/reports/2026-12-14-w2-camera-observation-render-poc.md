# 2026-12-14 W2 场景加载、相机/观察帧与渲染 PoC 验证报告

关联：`docs/04_TIME_AND_FIDELITY.md`、`docs/05_INTEGRATION.md`、`docs/07_STACK_AND_ADR.md`、`docs/08_DELIVERY_AND_TESTS.md`（W2、A06/A07）、[ADR-003](../adr/003-render-poc-raylib.md)、[ADR-004](../adr/004-scene-json-and-nlohmann.md)

## 1. 核心新增（TDD）

| 模块 | 文件 | 能力 |
|---|---|---|
| 针孔相机投影 | `include/fogrescue/core/camera.hpp`、`src/core/camera.cpp` | 世界坐标约定 X/Y 地面、Z 向上（m/rad）；`CameraIntrinsics::from_fov` 由输出分辨率与垂直 FOV 生成内参；`CameraPose::look_at` 构造并校验位姿；`PinholeCamera::project` 输出 u/v/depth、in_front、in_bounds、within_depth_range；投影与显示窗口无关；非法内参/位姿抛 `std::invalid_argument` |
| 观测帧与调试隔离 | `include/fogrescue/core/observation.hpp`、`src/core/observation.cpp` | 不可变 `Frame`（schema 版本、frame_id、session_generation、capture/delivery 时间、来源、分辨率、像素格式 RGB8/BGR8/GRAY8、只读像素缓冲）；`ObservationBundle` 仅承载合规观测并按会话 generation 校验；`DebugOutput`/`DebugDetection` 与原始帧分离 |
| 观察帧交付管线 | `include/fogrescue/core/observation_pipeline.hpp`、`src/core/observation_pipeline.cpp` | `ObservationPipeline` 对 `Frame` 施加非负延迟/均匀整数抖动（按 capture_time 排程、不早交付），交付时用 `Frame::with_delivery_time()` 更新交付时间并共享不可变像素缓冲；按 session generation 拒绝旧帧入队并在 poll 时丢弃陈旧帧；有界队列 `RejectNew`/`DropOldest` 计数与 `clear()` |
| 场景加载（schema v1） | `include/fogrescue/core/scene.hpp`、`src/core/scene.cpp`、`third_party/nlohmann/json.hpp` | 版本化场景 JSON 解析与严格校验（未知字段、缺失字段、类型错误、重复 id、非正尺寸、非法枚举、层级冲突、QR 需 label 均抛 `SceneLoadError` 并带字段路径）；`SceneDefinition::entities_in_layer` 分离物理/虚拟/竞赛层；`SessionConfig::scene` 注入后 `WorldState::scene` 在 step/reset 中保持只读共享 |
| 示例场景 | `config/scenes/demo_fog_rescue.json` | `status: experimental_not_official`；arena 3.2×2.4 m；7 个双世界实体（物理层道路/两条边界/QR 牌/圆柱障碍；虚拟层行人实体/雾区） |
| 渲染 PoC 资源/校验脚本 | `tools/poc/generate_qr_asset.py`、`tools/poc/verify_render_poc.py` | 用 uv 可选依赖组 `poc`（`opencv-python`）生成 QR 贴图并从渲染导出帧真实解码、校验尺寸/视角差异/窗口尺寸独立性 |
| 渲染 PoC 程序（可选构建） | `poc/render_poc/render_poc.cpp`、`poc/render_poc/CMakeLists.txt` | 用 `load_scene_from_file` 读取场景 JSON 渲染实体，过滤 `observation_visible=false` 的实体；raylib 5.5 隐藏窗口 + 固定 720×540 离屏 `RenderTexture2D`；前视/高位侧视双相机；读回 RGBA8 后构造 `core::observation::Frame`（RGB8）并导出 PNG；投影标记仅在独立 `front_debug.png` 调试渲染中绘制，不进入观察帧；与 `PinholeCamera` 解析投影交叉校验 |

## 2. 新增测试

| CTest 名称 | 测试文件 | 覆盖验收点 |
|---|---|---|
| `core.camera` | `tests/test_camera.cpp` | A06 支撑：内参/位姿非法输入拒绝；u 向右、v 向下与 X/Y/Z 约定；左右/上下投影方向；后方点不投影；越界/近远裁剪；显示尺寸无关；斜向 `look_at` 一致性 |
| `core.observation` | `tests/test_observation.cpp` | A06/A07 支撑：像素格式通道数；Frame 元数据与只读缓冲（外部 buffer 修改不影响帧）；非法尺寸/缓冲/时间顺序/schema/格式拒绝；generation 校验与陈旧 bundle 拒绝；DebugOutput 与原始帧隔离及源帧匹配 |
| `core.scene` | `tests/test_scene.cpp` | W2/A06 支撑：合法场景解析、默认字段、物理/虚拟层分离、QR 与障碍字段；JSON 语法错误、schema 版本、缺失/未知字段、重复 id、非法层/种类/形状、维度/正性错误、层级冲突拒绝；示例场景加载；场景指针在 session step/reset 中保持同一共享对象 |

| `core.observation_pipeline` | `tests/test_observation_pipeline.cpp` | W2/W3/A03/A09 支撑：Frame 交付时间更新与像素共享；延迟/抖动不早交付与确定性排序；旧 generation 提交拒绝与排队帧丢弃；有界队列策略与 clear 计数重置 |

## 3. 执行结果

### 核心测试

- Windows MSVC Debug：`pwsh -NoProfile -File tools/build.ps1` → **12/12 tests passed**。
- WSL Linux GCC Debug：`pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-debug` → **12/12 tests passed**（默认构建不含需网络的渲染 PoC）。

### 渲染 PoC（Windows 11 + RTX 4090 + MSVC 19.44 + raylib 5.5 + OpenCV 5.1）

实际输出（路径以相对路径表示）：

```text
=== build\render_poc\run_320 ===
scene id=demo_fog_rescue entities=7 physical=5 virtual=2 window=320x240 output=720x540 window_hidden=1
front path=build\render_poc\run_320\front.png format=7 marker_pixels=0 render_ms=21.11 frame_id=1 frame_bytes=1166400 frame_checksum=8095c3d8823a0051
debug path=build\render_poc\run_320\front_debug.png marker_pixels=1355 centroid=(588.77,322.46) expected=(588.92,322.88) error_px=0.45 render_ms=18.83
side path=build\render_poc\run_320\side.png format=7 marker_pixels=0 render_ms=20.75 frame_id=2 frame_bytes=1166400 frame_checksum=14f0c1d8e64eb34c

=== build\render_poc\run_800 ===
scene id=demo_fog_rescue entities=7 physical=5 virtual=2 window=800x600 output=720x540 window_hidden=1
front ... marker_pixels=0 ... frame_checksum=8095c3d8823a0051
debug ... marker_pixels=1355 ... error_px=0.45 ...
side ... marker_pixels=0 ... frame_checksum=14f0c1d8e64eb34c
```

进程级采样（320×240 隐藏窗口、场景渲染+调试图）：整进程耗时约 278 ms；峰值工作集约 55.5 MB；峰值私有内存约 55.4 MB。

OpenCV 验证脚本输出：

```text
PASS: front.png is 720x540 BGR (got (540, 720, 3))
PASS: side.png is 720x540 BGR (got (540, 720, 3))
PASS: front_debug.png is 720x540 BGR (got (540, 720, 3))
PASS: front/side multi-view images differ (mean_abs_diff=27.73)
PASS: observation front.png contains no debug marker (pixels=0)
PASS: observation side.png contains no debug marker (pixels=0)
PASS: debug-only front_debug.png contains projection marker
INFO: debug marker pixels=1355 centroid=(588.77,322.46)
PASS: QR decoded from rendered front.png = 'ES1-142-B-P4'
PASS: front background pixel is blue-dominant (BGR=190,80,25)
PASS: window-size variant front.png shape
PASS: offscreen front output independent of window size (max_pixel_diff=0)
INFO: front sha256 A= 100482e64c7b7208 B= 100482e64c7b7208
PASS: offscreen side output independent of window size (max_pixel_diff=0)
PASS: offscreen debug pass independent of window size (max_pixel_diff=0)
RESULT: PASS
```

## 4. 已知不足与未完成项

- 场景 schema v1 仅覆盖基础静态实体；`yaw_rad` 已解析但 raylib PoC 渲染未应用旋转（示例场景 yaw 均为 0）；多个 `qr_marker` 复用首个标记的尺寸与纹理；`plane` 与非雾区 `zone` 形状按盒体回退绘制；雾区在 PoC 中仅绘制线框，尚未实现雾效/遮挡。观察渲染已按 `visible && observation_visible` 过滤，调试投影标记只在独立 debug 渲染中绘制。
- 渲染 PoC 为可选构建（默认关闭、需要网络 FetchContent 拉取 raylib）；Linux/WSL 渲染路径未验证。
- 观察帧交付管线（`ObservationPipeline`）已实现但尚未与渲染循环、事件调度器与算法运行时自动接线；尚无场景→渲染实体颜色/材质/纹理的通用资产映射与拍屏相机光学误差模型。
- GPU 显存未采集；投影误差/窗口无关性仅在单一 GPU/驱动/平台实测。
- 尚未接入实际比赛视觉算法或 ONNX Runtime/NCNN 推理后端（W5）。
