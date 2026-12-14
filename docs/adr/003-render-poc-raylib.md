# ADR-003: 渲染选型 PoC（raylib/OpenGL）结果与 W2 初始渲染适配

- **日期**：2026-12-14
- **状态**：Accepted（仅针对 W2 初始渲染路径与项目内渲染 PoC；不代表工作台/物理/推理后端选型完成）
- **关联**：`docs/07_STACK_AND_ADR.md` PoC Gate、`docs/08_DELIVERY_AND_TESTS.md` W2/A06、`docs/adr/001-python-and-linux-dev.md`

## 背景

`docs/07_STACK_AND_ADR.md` 的 PoC Gate 要求先用最小 C++ 场景完成"可重复的多视角离屏投影 + 读回 + 真实视觉算法验证"，并记录实际运行方式、数据与已知不足；建议初始路线为 raylib/OpenGL，但不得直接当作最终选型。

## 决策

1. 采用 **raylib 5.5（OpenGL 3.3，Desktop 平台）+ CMake FetchContent** 实现可选 PoC 目标 `fogrescue_render_poc`（`poc/render_poc/`），默认构建关闭（`FOGRE_BUILD_RENDER_POC=OFF`），不影响 Windows/Linux 核心测试与离线构建。
2. W2 首个“场景→离屏渲染→读回帧→真实视觉算法”的垂直切片以该 PoC 路径为参照实现；最终引擎/工作台/物理仍待后续 ADR。
3. Python 研究/PoC 依赖通过 `uv` 可选依赖组 `poc` 管理（`opencv-python`），不进入 C++ 核心运行依赖。
4. 核心侧新增独立于显示窗口的 `PinholeCamera` 投影模型（`core/camera`）与不可变观测帧/调试隔离类型（`core/observation`），用于与渲染结果交叉校验及 A06/A07 约束。

## PoC 实测记录（2026-12-14，Windows 11 工作站）

- 构建：MSVC 19.44（VS 2022 BuildTools）+ CMake 4.4 + Ninja，`Release`，raylib 5.5 由 FetchContent 拉取。
- 平台：NVIDIA RTX 4090；隐藏窗口 320×240 与 800×600 各运行一次；离屏 `RenderTexture2D` 固定 720×540。
- 读回：`LoadImageFromTexture` 返回 `format=7`（RGBA8），OpenGL 读回上下翻转后 `ImageFlipVertical`，导出 PNG 为 top-down 720×540；OpenCV 读取为 BGR 3 通道 `(540, 720, 3)`。
- 多视角：front（车载前视）与 side（高位侧视）导出图像平均绝对差 44.73（0–255），确认视图独立。
- 投影误差（front）：洋红标记球质心 `(422.08, 294.95)`，`PinholeCamera` 解析投影 `(422.57, 295.37)`，误差 **0.64 px**（像素中心/光栅化取整量级）。
- 真实视觉算法：OpenCV 5.1 `QRCodeDetector` 从渲染导出的 `front.png` 解码得到 `ES1-142-B-P4`（与生成资源一致）。
- 窗口尺寸独立性：320×240 与 800×600 两种隐藏窗口下，front/side 输出最大像素差均为 **0**（SHA-256 相同）。
- 运行开销（单次进程）：整进程耗时约 225–236 ms（其中每视角渲染+读回+PNG 导出约 16–17 ms，其余为 GL 上下文/窗口初始化）；峰值工作集约 55.1 MB，峰值私有内存约 56.2 MB（Windows 进程采样）；未采集 GPU 显存占用。
- 复现命令（仓库根目录，相对路径）：
  - `uv run --extra poc python tools/poc/generate_qr_asset.py build/render_poc/qr.png ES1-142-B-P4`
  - `cmake -S . -B build/render-poc -G Ninja -DCMAKE_BUILD_TYPE=Release -DFOGRE_BUILD_RENDER_POC=ON && cmake --build build/render-poc --target fogrescue_render_poc`（需 MSVC 开发者环境）
  - `build/render-poc/poc/render_poc/fogrescue_render_poc.exe config/scenes/demo_fog_rescue.json build/render_poc/qr.png build/render_poc/run_320 320 240`
  - `uv run --extra poc python tools/poc/verify_render_poc.py build/render_poc/run_320 build/render_poc/run_800`

## 已知不足与限制

- 仅在 Windows + NVIDIA OpenGL 驱动上实测；Linux/WSL 下 raylib 渲染路径 **NOT RUN**（需要 X11/GL 开发依赖，当前未安装）。
- PoC 仅验证投影、离屏读回、多视图、窗口尺寸无关与 QR 真实解码；尚未验证遮挡/深度排序系统场景、光照/雾效/拍屏相机模型、像素格式/方向回归到完整观测 ABI、性能随场景规模变化、GPU 显存占用与长时间稳定性。
- QR 贴图资源由 Python OpenCV 生成；该脚本仅用于 PoC 资源准备，不是核心数据生产子系统。
- raylib 通过 FetchContent 构建需要网络；默认构建不启用该 PoC，核心 CTest 不依赖它。

## 后续

- 若 W2 继续采用 raylib/OpenGL：补充观测帧从渲染读回到 `core/observation::Frame` 的适配、双世界场景加载与遮挡/雾区实验配置，并记录 Linux/WSL 渲染验证或明确其阻塞。
- 若后续工作台/物理/推理 PoC 证明其他方案更合适，另立 ADR 取代本 ADR 中渲染路径部分。

## 后续更新

- 2026-12-14：PoC 已改为通过 `load_scene_from_file` 读取 `config/scenes/demo_fog_rescue.json`（ADR-004）驱动场景，并在读回后构造 `core::observation::Frame`（RGB8，720×540）。上文中 44.73 / 0.64 px 等为初始硬编码场景数据的 pre-scene 基线，已被后续实测取代：最新投影误差 0.45 px、多视角 mean_abs_diff 27.73；投影标记仅在独立 `front_debug.png` 调试图中绘制，front/side 观察帧不含调试像素。最新数据与输出见 `docs/reports/2026-12-14-w2-camera-observation-render-poc.md`。
- 已知 PoC 限制：`observation_visible=false` 的实体不进入观察帧（与 `visible` 分开过滤）；`yaw_rad` 仍未应用于渲染；多个 `qr_marker` 会复用首个标记的尺寸与 QR 纹理；`plane`/非雾区 `zone` 形状按盒体回退绘制。这些均需在 W2 后续渲染适配中补齐。

