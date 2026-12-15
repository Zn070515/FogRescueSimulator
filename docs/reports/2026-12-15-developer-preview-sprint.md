# 2026-12-15 Developer Preview / 实验场景库 / C SDK / 双视角 Sprint 验证报告

关联：[ADR-034](../adr/034-developer-preview-and-experimental-scenes.md)、[ADR-033](../adr/033-system-semantics-sprint.md)、[DEVELOPER_PREVIEW.md](../DEVELOPER_PREVIEW.md)、[PLUGIN_CONTRACT.md](../PLUGIN_CONTRACT.md)

## 1. 完成内容

| 编号 | 状态 | 实现与测试证据 |
|---|---|---|
| DP-01 双视角显示核心 | PASS | `DualViewDisplayConfig` / `DualViewCorner` 默认关闭；`compose_dual_view_image` 关闭时与单视角逐像素一致，开启时带边框角部画中画（含比例缩小与四角放置）；`core.screen_camera` 覆盖禁用等价、TopRight/BottomLeft、边框/像素采样与非法 fraction/margin/border/corner/像素缓冲拒绝 |
| DP-02 渲染器/工作台双视角 | PASS | `RendererConfig::dual_view_camera` 可选（默认 `referee_camera`）；`render_scene_pass` 复用渲染通道生成副视角并合成；定位失效帧不叠加副视角；`RenderedImage.dual_view_applied`、状态 JSON `display`、`latest_display`、Manifest renderer meta 均显式 `experimental_not_official`；CLI `--display-layout=dual --dual-view-corner --dual-view-fraction --dual-view-margin --dual-view-border-px`，调参项缺少 dual 时报错；`core.render_observation_source` 与 GUI 自动验证均通过 |
| DP-03 实验场景/任务库 | PASS | 新增 `exp_intersection_signs`（十字道路/斑马线/停止线/3 标牌/QR/雾区/物理桶/2 虚拟行人）与 `exp_fog_corridor`（走廊/路肩/近深双雾区/2 标牌/QR/路障/锥桶/2 虚拟行人）及配套任务；`core.config_pack` 严格加载全部场景、任务、ModelProfile 并构造 `MissionEngine`；两侧场景均实际通过工作台 GUI 自动运行验证 |
| DP-04 C SDK 示例插件 | PASS | 新增纯 C ABI v2 示例 `cv_road_centering` 与 `sensor_fusion_speed_guard`；`core.sdk_examples` 通过 `DynamicAlgorithm` 动态加载，验证道路左/右质心转向、近距/超速限速、无帧减速、无帧传感器融合、reset 计数归零与 DebugOutput；工作台以扫描库模式真实运行并输出调试文本与指令 |
| DP-05 Developer Preview 安装/打包 | PASS | CMake install/export 生成 `FogRescue::Core`、`FogRescue::Algorithms` 与 `FogRescueConfig.cmake`；`cmake --build ... --target package` 生成 `FogRescueSimulator-DeveloperPreview-0.1.0-Windows-AMD64.zip`（Release，86 项条目，含 DLL/头文件/静态库/CMake 配置/配置 Pack/文档，排除未打包的 render 头）；独立消费者工程 `find_package(FogRescue CONFIG REQUIRED)` 编译运行通过；解压包内 DLL + 包内场景/任务运行 GUI 校验 PASS |
| DP-06 文档与限制 | PASS | 新增 `docs/DEVELOPER_PREVIEW.md`、`examples/README.md`，更新 `README.md`、`config/README.md`、`docs/PLUGIN_CONTRACT.md`、`docs/README.md`、`docs/adr/README.md`；显式声明示例参数未标定、场景/双视角非官方、A11/A12 BLOCKED |

## 2. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug CTest | PASS | 43/43 passed（含 `core.screen_camera`、`core.config_pack`、`core.sdk_examples`） |
| Windows MSVC Release CTest（配置本地模型运行库后） | PASS | 43/43 passed，无跳过 |
| Windows Release CPack ZIP + 独立消费者 | PASS | 包生成 `FogRescueSimulator-DeveloperPreview-0.1.0-Windows-AMD64.zip`（约 3.4 MiB）；解压后 MSVC Release 消费者 `find_package` 编译运行输出 `consumer version=0.1.0 scene=consumer_scene`；包内 DLL/场景/任务运行工作台并 `verify_workbench_gui.py` PASS |
| Renderer 测试（Raylib/OpenGL 隐藏窗口） | PASS | `build/render-poc` 构建成功；`ctest -R render_observation_source` PASS（含双视角与定位失效不叠加） |
| Workbench GUI 双视角 + 实验场景自动运行 | PASS | ① demo 场景 `--display-layout=dual --dual-view-corner=tr`：`verify_workbench_gui.py --expect-dual-view --expect-dual-view-corner tr` RESULT PASS；② `exp_intersection_signs` + `cv_road_centering` 插件 + 任务/动态行人/雾衰减：`--expect-scene-id exp_intersection_signs --expect-debug-text cv_road_centering --expect-sensors --expect-range-fog 0.4` RESULT PASS；③ `exp_fog_corridor` + `sensor_fusion_speed_guard` 插件 + `--sensor-triggered=on`：`--expect-sensor-triggered` PASS（实测 69 次 sensor-triggered step、17 次观测、80 次有效命令、0 algorithm errors） |
| WSL Ubuntu-24.04 GCC ASan+UBSan | PASS | `tools/build-wsl.ps1 -Preset linux-gcc-sanitize`：43/43 passed（含真实 ONNX/LiteRT 测试），无 sanitizer 报告 |
| Python 工具 / 文档 / lint / review rules | PASS | `lint_cpp.py` PASS（152 C/C++ files safety lint + clang-format）；`check_docs.py` PASS（108 markdown / 15 required）；`verify_baseline.py` PASS（15 files）；`check_review_rules.py` PASS（14 rules，1 reviewed exception） |
| A11 车辆闭环 / A12 真实性标定 | BLOCKED | 车辆参数/官方规则/实测标定未确认；示例增益/阈值未标定 |

## 3. 复现命令（仓库根目录）

```powershell
pwsh -NoProfile -File tools/build.ps1
pwsh -NoProfile -File tools/build.ps1 -Preset windows-msvc-release -Clean
cmake --build build/windows-msvc-release --target package
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize

uv run --extra poc python tools/poc/generate_qr_asset.py build/devpreview_run/qr_int.png EXP-INT-0001
uv run --extra poc python tools/poc/generate_qr_asset.py build/devpreview_run/qr_cor.png EXP-COR-0002

build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/devpreview_run/dual "ES1-142-B-P4=build/render_poc/qr.png" --display-layout=dual --dual-view-corner=tr --dual-view-fraction=0.30 --dual-view-margin=0.02 --dual-view-border-px=2 --auto-steps=120 --screenshot=build/devpreview_run/dual/workbench.png --hidden
uv run --extra poc python tools/poc/verify_workbench_gui.py build/devpreview_run/dual --screenshot build/devpreview_run/dual/workbench.png --expect-dual-view --expect-dual-view-corner tr

build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/exp_intersection_signs.json build/devpreview_run/intersection "EXP-INT-0001=build/devpreview_run/qr_int.png" --active-algorithm=plugin --algorithm-plugin=build/render-poc/examples/fogrescue_example_cv_road_centering.dll --sensors=on --mission=config/missions/exp_intersection_signs_experimental.json --entity-path=pedestrian_1=0.15,pingpong,3.25,2.55,3.25,1.35 --collisions=on --range-fog=0.4 --auto-steps=160 --screenshot=build/devpreview_run/intersection/workbench.png --hidden
uv run --extra poc python tools/poc/verify_workbench_gui.py build/devpreview_run/intersection --screenshot build/devpreview_run/intersection/workbench.png --expect-scene-id exp_intersection_signs --expect-debug-text cv_road_centering --expect-sensors --expect-range-fog 0.4

build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/exp_fog_corridor.json build/devpreview_run/corridor "EXP-COR-0002=build/devpreview_run/qr_cor.png" --active-algorithm=plugin --algorithm-plugin=build/render-poc/examples/fogrescue_example_sensor_fusion_speed_guard.dll --sensors=on --sensor-triggered=on --mission=config/missions/exp_fog_corridor_experimental.json --entity-path=pedestrian_1=0.12,loop,2.4,1.1,2.4,2.0 --collisions=on --auto-steps=160 --screenshot=build/devpreview_run/corridor/workbench.png --hidden
uv run --extra poc python tools/poc/verify_workbench_gui.py build/devpreview_run/corridor --screenshot build/devpreview_run/corridor/workbench.png --expect-scene-id exp_fog_corridor --expect-debug-text sensor_fusion_speed_guard --expect-sensors --expect-sensor-triggered

uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
uv run --no-sync python tools/review/check_review_rules.py
```

## 4. 已知限制

- 双视角角部布局/副视角相机/是否进入算法输入均为实验预览契约，非官方已确认协议；开启时副视角进入比赛显示缓冲与拍屏观测。
- 实验场景几何、标牌文本（STOP/SPEED_30/FOG_ZONE_AHEAD/FOG_AHEAD/PEDESTRIAN_CROSSING）与任务规则不是官方赛题；行人仅脚本路径，无完整行为机/避让/实体-实体碰撞。
- 示例算法的亮度阈值、转向增益与限速均为接口演示占位参数，未标定，不能作为实车预测。
- 安装包只包含核心 C/C++ SDK/示例/配置/文档，不包含 GUI（raylib 由源码构建）与模型运行库；Debug 包需 Debug 配置消费者。
- 长时二进制帧存储、图形场景编辑、C ABI 场外定位传输/沙箱、官方判罚位姿与双视角协议仍未完成；A11/A12 保持 BLOCKED。
