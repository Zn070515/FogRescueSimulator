# ADR-003: 渲染选型 PoC（raylib/OpenGL）与初始渲染路径

- **日期**：2026-12-14
- **状态**：Accepted（仅针对初始渲染路径与项目内渲染 PoC，不代表工作台/物理/推理后端最终选型）
- **关联**：`docs/07_STACK_AND_ADR.md` PoC Gate；`docs/08_DELIVERY_AND_TESTS.md` W2/A06；`docs/adr/001-python-and-linux-dev.md`

## 背景

`docs/07_STACK_AND_ADR.md` 的 PoC Gate 要求先用最小 C++ 场景完成可重复的多视角离屏投影、图像读回与真实视觉算法验证，并记录实际运行方式、数据与已知不足。初始路线建议为 raylib/OpenGL，但不直接等同于最终选型。

## 决策

1. 采用 **raylib 5.5（OpenGL 3.3，Desktop 平台）+ CMake FetchContent** 实现可选 PoC 目标 `fogrescue_render_poc`（`poc/render_poc/`），默认构建关闭（`FOGRE_BUILD_RENDER_POC=OFF`），不影响 Windows/Linux 核心测试与离线构建。
2. 初始“场景→离屏渲染→读回帧→真实视觉算法”垂直切片以该 PoC 路径为参照实现；最终引擎/工作台/物理选型仍待后续 ADR。
3. Python 研究/PoC 依赖通过 `uv` 可选依赖组 `poc`（`opencv-python`）管理，不进入 C++ 核心运行依赖。
4. 核心侧提供独立于显示窗口的 `PinholeCamera` 投影模型（`core/camera`）与不可变观测帧/调试隔离类型（`core/observation`），用于与渲染结果交叉校验及满足 A06/A07 约束。

## PoC 实测记录（2026-12-14，Windows 11）

### 初始 PoC 基线（场景渲染改造前）

- 构建：MSVC 19.44（VS 2022 BuildTools）+ CMake 4.4 + Ninja，`Release`，raylib 5.5 由 FetchContent 拉取。
- 平台：NVIDIA RTX 4090；隐藏窗口 320×240 与 800×600 各运行一次；离屏 `RenderTexture2D` 固定 720×540。
- 读回：`LoadImageFromTexture` 返回 `format=7`（RGBA8）；OpenGL 读回上下翻转后经 `ImageFlipVertical` 导出为 top-down 720×540 PNG，OpenCV 读取为 BGR 3 通道 `(540, 720, 3)`。
- 初始硬编码场景下：front/side 图像平均绝对差 44.73，投影误差 0.64 px；窗口尺寸独立性最大像素差为 0；OpenCV QR 解码为 `ES1-142-B-P4`。

### 当前场景驱动 PoC 实测

PoC 已改为通过 `load_scene_from_file` 读取 `config/scenes/demo_fog_rescue.json`（ADR-004）驱动实体渲染，并在读回后构造 `core::observation::Frame`（RGB8，720×540）。观察帧不包含调试叠加；投影标记仅在独立 `front_debug.png` 调试渲染中绘制。`observation_visible=false` 的实体不进入观察帧。

- 投影误差：洋红标记球质心 `(588.77, 322.46)`，解析投影 `(588.92, 322.88)`，误差 **0.45 px**（像素中心/光栅化取整量级）。
- 多视角：front/side 平均绝对差 **27.73**，确认视图独立。
- 真实视觉算法：OpenCV 5.1 `QRCodeDetector` 从渲染出的 `front.png` 解码得到 `ES1-142-B-P4`。
- 窗口尺寸独立性：320×240 与 800×600 两种隐藏窗口下，front/side/debug 输出最大像素差均为 **0**（SHA-256 相同）。
- 运行开销（单次进程采样）：整进程耗时约 278 ms（每视角渲染+读回+PNG 导出约 19–21 ms，其余为 GL 上下文初始化）；峰值工作集约 55.5 MB，峰值私有内存约 55.4 MB；未采集 GPU 显存占用。

### 复现命令（仓库根目录，相对路径）

```powershell
uv run --extra poc python tools/poc/generate_qr_asset.py build/render_poc/qr.png ES1-142-B-P4
cmake -S . -B build/render-poc -G Ninja -DCMAKE_BUILD_TYPE=Release -DFOGRE_BUILD_RENDER_POC=ON
cmake --build build/render-poc --target fogrescue_render_poc
build/render-poc/poc/render_poc/fogrescue_render_poc.exe config/scenes/demo_fog_rescue.json build/render_poc/qr.png build/render_poc/run_320 320 240
build/render-poc/poc/render_poc/fogrescue_render_poc.exe config/scenes/demo_fog_rescue.json build/render_poc/qr.png build/render_poc/run_800 800 600
uv run --extra poc python tools/poc/verify_render_poc.py build/render_poc/run_320 build/render_poc/run_800
```

## 已知不足与限制

- 仅在 Windows + NVIDIA OpenGL 驱动上实测；Linux/WSL 下 raylib 渲染路径为 NOT RUN（需要 X11/GL 开发依赖）。
- 尚未验证复杂遮挡/深度排序场景、光照/雾效/拍屏相机模型、像素格式/方向到完整观测 ABI 的回归、性能随场景规模变化、GPU 显存占用与长时间稳定性。
- 已记录的具体限制：`observation_visible=false` 实体不进入观察帧；`yaw_rad` 仍未应用于渲染；多个 `qr_marker` 复用首个标记的尺寸与 QR 纹理；`plane`/非雾区 `zone` 形状按盒体回退绘制。
- QR 贴图资源由 Python OpenCV 脚本生成，仅用于 PoC 资源准备，不构成核心数据生产子系统。
- raylib 通过 FetchContent 构建需要网络；默认构建不启用该 PoC，核心 CTest 不依赖它。

## 后续工作

- 在 W2/W3 中继续补齐观测帧到渲染读回的适配、场景旋转/多标记支持、雾效与拍屏模型，并记录 Linux/WSL 渲染验证或明确其阻塞。
- 若后续工作台/物理/推理 PoC 表明其他方案更合适，另立 ADR 取代本 ADR 中的渲染路径部分。
