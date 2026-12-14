# 2026-12-14 图形化工作台主界面验证报告

关联：`docs/06_WORKBENCH.md`、`docs/08_DELIVERY_AND_TESTS.md`、[ADR-018](../adr/018-graphical-workbench-main-workspace.md)、设计规格 `docs/superpowers/specs/2026-12-14-graphical-workbench-main-workspace-design.md`

## 1. 交付内容

| 模块 | 文件 | 说明 |
|---|---|---|
| 渲染器共享窗口 | `include/fogrescue/render/renderer.hpp`、`src/renderer/world_renderer.cpp` | 新增 `use_existing_window`，共享调用方 raylib 窗口/GL 上下文，不持有窗口时不关闭窗口 |
| 算法实时调参 | `include/fogrescue/algorithms/demo_vision.hpp`、`src/algorithms/demo_vision.cpp`、`tests/test_demo_vision.cpp` | `set_config` 与构造共用校验，失败保留旧配置，`on_reset()` 保留配置 |
| 工作台会话 | `src/workbench_ui/workbench_session.hpp/.cpp` | 场景/车辆/算法/`WorkbenchController`/`WorldRenderer`/`RenderObservationSource` 编排；逐物理步刷新与拍屏、代际/DebugOutput 匹配、实验导出与状态 JSON |
| 界面绘制 | `src/workbench_ui/ui_canvas.hpp/.cpp` | ASCII 文本/字体、面板、按钮、纹理缓存（同尺寸 `UpdateTexture`）、图像适配、检测框叠加、带单位/图例曲线 |
| 主程序 | `src/workbench_ui/main.cpp`、`src/workbench_ui/CMakeLists.txt` | CLI、共享窗口主循环、五视图标签、观测/遥测/指令/时间线/曲线/控件/参数按钮、静态/离屏自动验证模式 |
| 校验脚本 | `tools/poc/verify_workbench_gui.py` | 校验截图、状态 JSON、实验 JSON/CSV、参数变更与 Reset 代际语义 |
| 构建 | `CMakeLists.txt` | 新增 `FOGRE_BUILD_WORKBENCH_GUI`（默认 OFF，启用渲染器） |

## 2. 验收结果

| 项目 | 状态 | 证据 |
|---|---|---|
| 默认 Windows MSVC Debug 构建与 CTest | PASS | `pwsh -NoProfile -File tools/build.ps1`：30/30 tests passed（`core.demo_vision` 新增 `set_config` 校验/生效/重置保留断言） |
| WSL Linux GCC Sanitizer（ASan+UBSan+LSan + warnings-as-errors） | PASS（4 项因本机缺运行库 Skipped） | `pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize`：26 passed，4 skipped（ONNX×2、LiteRT×2），无 sanitizer 报告 |
| C++ 安全 lint / clang-format | PASS | `uv run python tools/lint_cpp.py`：111 C/C++ 文件，0 未处理激进写法，格式化通过 |
| 文档门禁 / 审阅架构门禁 / 基线校验 | PASS | `tools/check_docs.py` PASS（全部链接/必需文件）、`check_review_rules.py` 11 规则 0 豁免、`verify_baseline.py` 15 文件 0 失败 |
| 图形工作台可选构建（Windows Release） | PASS | `cmake -S . -B build/render-poc -G Ninja -DCMAKE_BUILD_TYPE=Release -DFOGRE_BUILD_RENDER_POC=ON -DFOGRE_BUILD_WORKBENCH_GUI=ON`；构建 `fogrescue_workbench_gui` 及渲染演示目标成功，无编译警告 |
| 自动模式主流程（1600×900） | PASS | `--auto-steps=200 --auto-param=demo_vision.slowed_speed_mps=0.35 --hidden`：`sim_time_ms=500 observations=23 commands=22 events=119 calibrated=0 optics_calibrated=0`；截图 1600×900、mean=52.00、std=59.22、1885 色；`verify_workbench_gui.py` 49 项检查 PASS |
| 自动模式参数变更端到端 | PASS | 事件 `parameter_change` 记录 `demo_vision.slowed_speed_mps=0.35 applied=true`；参数变更后最新生效指令 `original_speed_mps=0.35`、`effective = original + noise delta`，指令时序 `issued <= target <= actual` |
| 自动模式 Reset/新 generation | PASS | `--auto-reset`：Reset 后重新推进 100 步（`sim_time_ms=250 observations=11 commands=10 events=115`）；`session_reset` 事件 `new_generation=2` 与状态 generation 一致；最新观测/调试输出/指令均属于 generation 2；`verify_workbench_gui.py --expect-reset` 56 项检查 PASS |
| 自动模式小窗口布局 | PASS | `--window=1280x720 --auto-steps=120`：截图 1280×720，紧凑顶部徽标、控件与曲线无越界/重叠，校验脚本 PASS |
| 五视图标签与观测隔离 | PASS | `--tab=0..4` 五次自动运行：`developer/referee/competition_display/vehicle_camera/capture_camera` 均成功渲染且 UI 截图 SHA-256 两两不同；Competition Display 使用 960×720 虚拟显示，Capture Camera 使用最新 `kScreenCapture` 帧，观测面板仅叠加与 `source_frame_id` 匹配的算法 `DebugOutput` |
| 观测/状态一致性 | PASS | 状态 JSON：最新观测 source=`screen_capture`、720×540、RGB8 字节数 1166400、generation 与状态一致、age/latency 非负；最新 DebugOutput `matched=true` 且 `source_frame_id` 等于观测 frame_id，包含真实 `red_entity` 检测框与 `road_center_x` 文本；实验包含 `session_start/frame_submit/observation/debug_output/algorithm_timing/effective_command/parameter_change/session_reset` |
| 未标定标识 | PASS | 界面顶部与状态/元数据均显示 `SYNTHETIC`、`TestVehicleStub UNCALIBRATED`、`OPTICS UNCALIBRATED`、`calibrated=0/optics_calibrated=0`；实验元数据 vehicles.calibrated=false |
| 渲染器回归（共享窗口改动后） | PASS | 重新构建并运行 `verify_closed_loop.py`（320×240 与 800×600 PASS）、`verify_render_stage.py`（默认/雾遮挡/撕裂/多 QR 均 PASS）；闭环摘要 `frames_rendered=10 observations_delivered=10 commands_effective=10 errors=0` |
| 交互式窗口启动烟测 | PASS（仅启动） | 可见窗口模式下进程正常启动并保持运行 3 秒、stderr 为空，随后被测试脚本终止；未做人工键鼠操作自动化 |
| 交互式鼠标/键盘自动点击测试 | NOT RUN | 未引入 GUI 自动化驱动；按钮动作与快捷键处理调用同一 `WorkbenchSession` API，其行为由自动模式的参数变更/单步/重置路径覆盖 |
| Linux/WSL 图形工作台渲染 | NOT RUN | 仅 Windows 11 + NVIDIA OpenGL 3.3 实测；WSL 缺图形依赖未启用 GUI |
| 模型工作区/内置编辑器/场景编辑/回放界面 | NOT RUN | 本轮范围外，后续工作包 |
| 真实光学/车辆标定、A11/A12 | BLOCKED | 参数保持实验/未标定；车辆仍为 `TestVehicleStub` 非物理替身 |

## 3. 复现命令（仓库根目录，相对路径）

```powershell
# 默认构建与测试
pwsh -NoProfile -File tools/build.ps1
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize
uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/review/check_review_rules.py
uv run python tools/verify_baseline.py

# 构建渲染器与图形工作台（Windows MSVC Release + Ninja）
cmake -S . -B build/render-poc -G Ninja -DCMAKE_BUILD_TYPE=Release -DFOGRE_BUILD_RENDER_POC=ON -DFOGRE_BUILD_WORKBENCH_GUI=ON
cmake --build build/render-poc --target fogrescue_workbench_gui fogrescue_closed_loop_demo fogrescue_render_stage_demo fogrescue_render_poc

# 生成 QR 资产
uv run --extra poc python tools/poc/generate_qr_asset.py build/render_poc/verify_final/qr.png ES1-142-B-P4

# 图形工作台主自动验证（1600x900，含实时参数变更）
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/workbench_gui_verify/main "ES1-142-B-P4=build/render_poc/verify_final/qr.png" --auto-steps=200 --auto-param=demo_vision.slowed_speed_mps=0.35 --screenshot=build/workbench_gui_verify/main/workbench.png --hidden
uv run --extra poc python tools/poc/verify_workbench_gui.py build/workbench_gui_verify/main --screenshot build/workbench_gui_verify/main/workbench.png --expect-param-name demo_vision.slowed_speed_mps --expect-speed 0.35

# 自动验证 Reset 新 generation 隔离
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/workbench_gui_verify/reset "ES1-142-B-P4=build/render_poc/verify_final/qr.png" --auto-steps=200 --auto-param=demo_vision.slowed_speed_mps=0.35 --auto-reset --screenshot=build/workbench_gui_verify/reset/workbench.png --hidden
uv run --extra poc python tools/poc/verify_workbench_gui.py build/workbench_gui_verify/reset --screenshot build/workbench_gui_verify/reset/workbench.png --expect-param-name demo_vision.slowed_speed_mps --expect-speed 0.35 --expect-reset

# 交互式启动
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/workbench_gui_interactive "ES1-142-B-P4=build/render_poc/verify_final/qr.png"
```

## 4. 已知不足与后续

- 交互式鼠标/键盘未做自动化点击测试；自动模式复用同一会话方法验证了运行、参数变更与重置语义，界面绘制由真实离屏截图与校验脚本覆盖。
- 运行时管线参数（延迟/噪声/seed）目前通过命令行固定并写入元数据，界面内不支持热重建；后续可增加参数表单与安全重建流程。
- 界面文本为 ASCII 英文标签；未绑定 CJK 字体（避免未授权字体入库与仅加载 ASCII 码点的假支持）。
- 模型工作区、算法工程构建/热重载界面、模型导入展示、场景可视化编辑与回放界面仍未实现；Linux GUI 与真实屏幕/拍屏/雾光学/车辆标定仍为 NOT RUN/BLOCKED。
