# 2026-12-14 W2 相机/观察帧核心与渲染 PoC 验证报告

关联：`docs/04_TIME_AND_FIDELITY.md`、`docs/05_INTEGRATION.md`、`docs/07_STACK_AND_ADR.md`、`docs/08_DELIVERY_AND_TESTS.md`（W2、A06/A07）、[ADR-003](../adr/003-render-poc-raylib.md)

## 1. 核心新增（TDD）

| 模块 | 文件 | 能力 |
|---|---|---|
| 针孔相机投影 | `include/fogrescue/core/camera.hpp`、`src/core/camera.cpp` | 世界坐标约定 X/Y 地面、Z 向上（m/rad）；`CameraIntrinsics::from_fov` 由输出分辨率与垂直 FOV 生成内参；`CameraPose::look_at` 构造并校验位姿；`PinholeCamera::project` 输出 u/v/depth、in_front、in_bounds、within_depth_range；投影仅依赖相机自身内参/位姿，与显示窗口无关；非法内参/位姿抛 `std::invalid_argument` |
| 观测帧与调试隔离 | `include/fogrescue/core/observation.hpp`、`src/core/observation.cpp` | 不可变 `Frame`（schema 版本、frame_id、session_generation、capture/delivery 时间、来源、分辨率、像素格式 RGB8/BGR8/GRAY8、只读像素缓冲）；`ObservationBundle` 仅承载合规观测并按会话 generation 校验；`DebugOutput`/`DebugDetection` 与原始帧分离，不修改帧像素 |
| 渲染 PoC 资源/校验脚本 | `tools/poc/generate_qr_asset.py`、`tools/poc/verify_render_poc.py` | 用 uv 可选依赖组 `poc`（`opencv-python`）生成 QR 贴图并从渲染导出帧真实解码、校验尺寸/视角差异/窗口尺寸独立性 |
| 渲染 PoC 程序（可选构建） | `poc/render_poc/render_poc.cpp`、`poc/render_poc/CMakeLists.txt` | raylib 5.5 隐藏窗口 + 固定 720×540 离屏 `RenderTexture2D`；前视/高位侧视两路相机；真实物理圆柱障碍、虚拟红色立方体、带 QR 贴图的 3D 平面标牌、已知世界坐标洋红标记球；读回 RGBA8 并导出 PNG；与 `PinholeCamera` 解析投影交叉校验 |

## 2. 新增测试

| CTest 名称 | 测试文件 | 覆盖验收点 |
|---|---|---|
| `core.camera` | `tests/test_camera.cpp` | A06 支撑：内参/位姿非法输入拒绝；u 向右、v 向下与 X/Y/Z 世界约定；左右/上下投影方向；相机后方点不投影；越界/近远裁剪；同一相机投影与显示尺寸无关；斜向 `look_at` 一致性 |
| `core.observation` | `tests/test_observation.cpp` | A06/A07 支撑：像素格式通道数；Frame 元数据与只读缓冲（外部 buffer 修改不影响帧）；非法尺寸/缓冲大小/时间顺序/schema/格式拒绝；generation 校验与陈旧 bundle 拒绝；DebugOutput 与原始帧隔离及源帧匹配 |

## 3. 执行结果

### 核心测试

- Windows MSVC Debug：`pwsh -NoProfile -File tools/build.ps1` → **10/10 tests passed**（含既有 8 项与新增 `core.camera`、`core.observation`）。
- WSL Linux GCC Debug：`pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-debug` → **10/10 tests passed**（默认构建不含需网络的渲染 PoC）。

### 渲染 PoC（Windows 11 + RTX 4090 + MSVC 19.44 + raylib 5.5 + OpenCV 5.1）

关键实际输出（相对路径与脱敏后数据）：

```text
=== build\render_poc\run_320 ===
window=320x240 output=720x540 window_hidden=1
front path=build\render_poc\run_320\front.png format=7 marker_pixels=670 centroid=(422.08,294.95) expected=(422.57,295.37) error_px=0.64 render_ms=16.67
side path=build\render_poc\run_320\side.png format=7 render_ms=15.99

=== build\render_poc\run_800 ===
window=800x600 output=720x540 window_hidden=1
front ... centroid=(422.08,294.95) expected=(422.57,295.37) error_px=0.64 ...
side ... render_ms=15.87
```

进程级采样：整进程耗时约 225–236 ms；峰值工作集约 55.1 MB；峰值私有内存约 56.2 MB。

OpenCV 验证脚本输出：

```text
PASS: front.png is 720x540 BGR (got (540, 720, 3))
PASS: side.png is 720x540 BGR (got (540, 720, 3))
PASS: front/side multi-view images differ (mean_abs_diff=44.73)
PASS: QR decoded from rendered front.png = 'ES1-142-B-P4'
PASS: front background pixel is blue-dominant (BGR=190,80,25)
INFO: magenta marker pixels=670 centroid=(422.08,294.95)
PASS: window-size variant front.png shape
PASS: offscreen front output independent of window size (max_pixel_diff=0)
INFO: front sha256 A= 3b998ab035f5d135 B= 3b998ab035f5d135
PASS: offscreen side output independent of window size (max_pixel_diff=0)
RESULT: PASS
```

## 4. 已知不足与未完成项

- 场景加载器与双世界完整实体模型尚未实现；当前 PoC 场景在渲染程序内以实验性示例几何搭建。
- 渲染 PoC 仅为可选构建目标（默认关闭、需要网络 FetchContent 拉取 raylib）；Linux/WSL 渲染路径未验证。
- 观测帧 ABI 到渲染读回的完整适配、遮挡/深度/雾区配置、拍屏相机光学误差模型尚未实现。
- GPU 显存未采集；窗口尺寸独立性与投影误差仅在单一 GPU/驱动/平台上实测。
- 尚未接入实际比赛视觉算法或 ONNX Runtime/NCNN 推理后端（W5）。
