# 2026-12-14 正式渲染与真实观测链路验证报告

关联：`docs/03_WORLD.md`、`docs/04_TIME_AND_FIDELITY.md`、`docs/06_WORKBENCH.md`、`docs/08_DELIVERY_AND_TESTS.md`、[ADR-017](../adr/017-formal-renderer-observation-chain.md)、设计规格 `docs/superpowers/specs/2026-12-14-formal-renderer-observation-chain-design.md`

## 1. 实现范围

- `include/fogrescue/core/render_model.hpp`、`src/core/render_model.cpp`：四类视图可见性/调试叠加/算法输入/雾光学标记规则。
- `include/fogrescue/core/fog.hpp`、`src/core/fog.cpp`：雾区盒体射线求交、累计光程/光深、透射率与遮挡阈值、颜色混合、逐雾区密度覆盖。
- `include/fogrescue/core/screen_camera.hpp`、`src/core/screen_camera.cpp`：显示刷新整数时刻表、固定分辨率显示合成（contain/fill）、拍屏相机滚动快门行采样、径向畸变、曝光增益与撕裂行记录。
- `include/fogrescue/render/renderer.hpp`、`src/renderer/world_renderer.cpp`：PIMPL `WorldRenderer`，四类视图、车辆位姿驱动相机、yaw/多 QR、雾光学应用、显示刷新历史与拍屏帧生成、PNG 导出。
- `include/fogrescue/render/observation_source.hpp`、`src/renderer/observation_source.cpp`：时间驱动刷新/采集调度（`kVirtualCamera` / `kScreenCapture`）。
- `poc/render_poc/closed_loop_demo.cpp`：迁移至正式渲染模块与完整拍屏链路；`poc/render_poc/render_stage_demo.cpp`、`tools/poc/verify_render_stage.py`：展示程序与校验脚本。
- 构建：`CMakeLists.txt` 新增 `FOGRE_BUILD_RENDERER`（默认 OFF，`FOGRE_BUILD_RENDER_POC=ON` 自动启用）；`src/renderer/CMakeLists.txt` 统一 FetchContent raylib 5.5；默认核心构建/CI 不启用。

## 2. 验收结果

| 项目 | 状态 | 证据 |
|---|---|---|
| A01 默认 Windows MSVC Debug 构建与 CTest | PASS | `pwsh -NoProfile -File tools/build.ps1`：30/30 tests passed（新增 `core.render_model`、`core.fog`、`core.screen_camera`） |
| A01 Linux/WSL ASan+UBSan+LSan + warnings-as-errors | PASS（4 项因本机运行库缺失 Skipped） | `pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize`：26 passed，4 skipped（ONNX×2、LiteRT×2），无 sanitizer 报告 |
| C++ 安全 lint / clang-format | PASS | `uv run python tools/lint_cpp.py`：106 文件，0 未处理激进写法，格式化通过 |
| 文档门禁 / 审阅架构门禁 / 基线校验 | PASS | `check_docs.py` 63 个 Markdown / 15 必需文件；`check_review_rules.py` 11 条规则 0 豁免；`verify_baseline.py` 15 文件 0 失败 |
| 正式渲染可选构建（Windows Release） | PASS | `cmake -S . -B build/render-poc -G Ninja -DCMAKE_BUILD_TYPE=Release -DFOGRE_BUILD_RENDER_POC=ON` 构建 `fogrescue_closed_loop_demo`、`fogrescue_render_stage_demo`、`fogrescue_render_poc` 成功 |
| 四类视图固定分辨率与差异 | PASS | `verify_render_stage.py`：developer/referee/vehicle_camera/capture_camera 720×540，competition_display 960×720；5 视图像素互不相同；元数据 flags 正确 |
| 观测与调试隔离 | PASS | 元数据 `debug_overlay` 仅 developer=true；`algorithm_input_allowed` developer/referee=false、vehicle_camera/competition_display=true；`core.render_model` 单测覆盖 |
| 车辆位姿驱动渲染相机 | PASS | `--pose=0.45,1.0,0.0`：developer/vehicle_camera/capture_camera 与基准不同，固定裁判相机 referee 像素一致；vehicle_camera 平均绝对差 27.153 |
| 场景 yaw 生效 | PASS | `qr_sign_1 yaw_rad=0.6`：四类视图相对基准均变化；vehicle_camera 平均绝对差 2.457 |
| 单 QR 真实解码（直出 + 拍屏） | PASS | OpenCV 从 `vehicle_camera.png` 与 `capture_camera.png` 均解码 `ES1-142-B-P4` |
| 多 QR 各自贴图真实解码 | PASS | 临时场景增加 `ES1-SECOND-01` 第二 QR：OpenCV 从 direct/capture 均解码出两个标签 |
| 雾区遮挡（观察视图） | PASS | `--fog-density=20.0`：OpenCV 在 `vehicle_camera.png` / `capture_camera.png` 均无法解码 QR（`verify_render_stage.py --expect-qr-obscured` PASS）；`core.fog` 单测覆盖光程/透射率/颜色混合 |
| 滚动快门跨显示刷新撕裂 | PASS | `core.screen_camera` 单测验证撕裂行与像素来源；`--tear-demo` 真实渲染中 row 500 边界行差 28.80（全图相邻行中位数 0.22），QR 仍可解码 |
| 窗口尺寸独立性（固定分辨率） | PASS | 隐藏窗口 64×64 / 320×240 / 800×600 下 stage 五张 PNG SHA-256 全部一致；closed_loop 两种窗口（320×240、800×600）10 帧 SHA-256 全部一致 |
| 闭环演示迁移兼容 | PASS | `closed_loop scene=demo_fog_rescue window=320x240 frames_rendered=10 submit_rejected=0 observations_delivered=10 debug_outputs=10 commands_submitted=10 commands_effective=10 errors=0 healthy=1 vehicle_model=TestVehicleStub calibrated=0 optics_calibrated=0 final_pose=(0.2705,1.2000,0.0000)`；`verify_closed_loop.py` PASS（两种窗口） |
| 渲染器 Linux/WSL 验证 | NOT RUN | 仅 Windows MSVC + NVIDIA OpenGL 实测；WSL 图形依赖未配置 |
| 图形化工作台/模型工作区界面 | NOT RUN | 本轮范围外；四类视图与观测帧已提供内存图像缓冲供后续复用 |
| 真实光学/屏幕/雾区标定、A11/A12 | BLOCKED | 参数均为实验/未标定（`optics_calibrated=0`、`calibrated=0`）；车辆动力学仍为 `TestVehicleStub` |

## 3. 复现命令（仓库根目录，相对路径）

```powershell
# 默认构建与测试
pwsh -NoProfile -File tools/build.ps1
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize
uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/review/check_review_rules.py
uv run python tools/verify_baseline.py

# 可选正式渲染构建（Windows MSVC Release + Ninja）
cmake -S . -B build/render-poc -G Ninja -DCMAKE_BUILD_TYPE=Release -DFOGRE_BUILD_RENDER_POC=ON
cmake --build build/render-poc --target fogrescue_closed_loop_demo fogrescue_render_stage_demo fogrescue_render_poc

# 生成 QR 资产并运行闭环演示
uv run --extra poc python tools/poc/generate_qr_asset.py build/render_poc/verify_final/qr.png ES1-142-B-P4
build/render-poc/poc/render_poc/fogrescue_closed_loop_demo.exe config/scenes/demo_fog_rescue.json build/render_poc/verify_final/qr.png build/render_poc/verify_final/closed_320 320 240
uv run --extra poc python tools/poc/verify_closed_loop.py build/render_poc/verify_final/closed_320

# 运行四视图 + 拍屏阶段演示与校验
build/render-poc/src/renderer/fogrescue_render_stage_demo.exe config/scenes/demo_fog_rescue.json build/render_poc/verify_final/stage "ES1-142-B-P4=build/render_poc/verify_final/qr.png"
uv run --extra poc python tools/poc/verify_render_stage.py build/render_poc/verify_final/stage
build/render-poc/src/renderer/fogrescue_render_stage_demo.exe config/scenes/demo_fog_rescue.json build/render_poc/verify_final/stage_fog "ES1-142-B-P4=build/render_poc/verify_final/qr.png" --fog-density=20.0
uv run --extra poc python tools/poc/verify_render_stage.py build/render_poc/verify_final/stage_fog --expect-qr-obscured
build/render-poc/src/renderer/fogrescue_render_stage_demo.exe config/scenes/demo_fog_rescue.json build/render_poc/verify_final/stage_tear "ES1-142-B-P4=build/render_poc/verify_final/qr.png" --tear-demo
uv run --extra poc python tools/poc/verify_render_stage.py build/render_poc/verify_final/stage_tear --expect-tear
```

## 4. 已知不足与后续

- 渲染器仅在 Windows + NVIDIA OpenGL 实测；Linux/WSL 尚未验证 raylib 路径。
- 雾光学为中心视线 + 轴对齐盒体近似，忽略盒体 yaw、散射与空间非均匀密度；拍屏畸变/曝光增益为实验图像域近似，未实现镜头标定、摩尔纹、像素结构等。
- 显示刷新/采集调度使用调用时刻快照，未建立独立渲染线程与硬件显示刷新时序；`RenderObservationSource` 完整模式要求显示至少完成一次刷新，否则显式报错。
- 四类视图与观测帧已提供标准 RGB8 缓冲和元数据，但图形化工作台界面、场景/模型工作区、真实车辆运动与标定（A11/A12）仍未完成。
- ONNX/LiteRT 推理测试在 WSL 因本机缺少 Linux 运行库/模型而 Skipped，未在公共 CI 中强制真实模型运行库。
