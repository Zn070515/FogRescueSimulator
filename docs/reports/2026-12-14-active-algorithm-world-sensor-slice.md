# 2026-12-14 优先级 1/2 验证报告：Active Algorithm Selection、异步执行与动态实体/传感器切片

关联：`docs/03_WORLD.md`、`docs/04_TIME_AND_FIDELITY.md`、`docs/05_INTEGRATION.md`、[ADR-022](../adr/022-active-algorithm-and-world-sensor-slice.md)

## 1. 优先级 1：真实算法接管主仿真与异步执行

| 能力 | 状态 | 证据 |
|---|---|---|
| `AlgorithmSlot` 线程安全切换与失败回退 | PASS | `core.algorithm_slot` 测试：初始化/替换/失败保留旧后端/旧后端延迟 shutdown；`core.workbench_logic` 验证 Demo↔插件切换 |
| 插件作为 Runtime 主算法（同步） | PASS | GUI 自动模式 `--active-algorithm=plugin --algorithm-plugin=<plugin_a>`：活动算法 `plugin:fogrescue_test_plugin_a.dll`，真实 DebugOutput `plugin_a step=17 gen=1 sim=387500000`，生效指令原值 speed=`0.4`，说明插件驱动车辆；验证脚本 PASS |
| 插件作为 Runtime 主算法（异步 worker） | PASS | `--active-algorithm=plugin --algorithm-mode=async`：`algorithm_mode=asynchronous_worker`，同样输出 plugin_a 文本与 speed=`0.4` 生效指令；验证脚本 PASS |
| CLI/UI 选择活动算法 | PASS（构建/自动验证；交互点击未自动化） | `--active-algorithm=demo|plugin|model`；Model/Algorithm Workspace `Use Active` 按钮；顶部徽标显示活动算法；活动切换记录 `active_algorithm` 事件 |
| 模型作为活动算法 | PASS（配置/加载路径） | `WorkbenchSession::set_active_model` 支持 ONNX/TFLite Profile；分类模型当前输出感知 DebugOutput 而不产生控制指令（参见限制） |
| 统一异步工作台推理服务（FRS-06 完整版） | 部分完成 | 活动主算法支持 Runtime 异步 worker；Model/Algorithm Workspace 独立观察面板 Auto-run 仍同步调用，待后续统一执行服务 |

## 2. 优先级 2：动态实体状态与传感器/扰动首个切片

| 能力 | 状态 | 证据 |
|---|---|---|
| `WorldState` 可演化实体运行时状态 | PASS | `PhysicalState/VirtualState.entity_states`；`EntityDynamicsEngine` 场景初始化 + 常速度脚本运动；`SimulationSession` 三参数原子提交；Runtime 构造/Reset 初始化与复位；`core.entity_dynamics` 检查快照位置与复位 |
| 渲染消费动态实体状态 | PASS（代码路径 + GUI 状态导出） | `WorldRenderer` 按快照运行时状态覆盖位置/yaw/active；GUI 自动 `--entity-velocity=pedestrian_1=0.05,0.0` 在 400 ms 时虚拟行人 x 从 1.35 更新为 1.37 |
| 传感器数据契约 | PASS | `ObservationBundle` 扩展 `imu/encoder/range_sensors`；`ImuSample`/`EncoderSample`/`RangeSensorSample`/`RangeDetection`（无真值标签/地图）；默认空保持既有算法和 C ABI 兼容 |
| IMU 模型 + OU 偏置接线 | PASS | 位姿轨迹差分加速度/角速度 + 固定偏置 + 白噪声 + `OuProcess` 陀螺偏置（独立随机流）；`core.sensors` 验证理想值、噪声、OU 确定性复现 |
| 编码器模型 | PASS | 左右轮差分、`ticks_per_meter` 量化、距离/tick/速度噪声；`core.sensors` 验证量化距离与确定性 |
| ToF/雷达测距模型 | PASS | 多波束射线-包围圆求交，消费 `sensor_visible()` 与运行时实体状态，范围/方位噪声与 dropout；测试验证隐藏虚拟实体被忽略、金属桶测距 1.6m/0.6m |
| Runtime 传感器接线与重置 | PASS | 每步 commit 后更新传感器并附加到同步/异步算法观测 bundle；Reset 重建套件并清空最新输出；`core.sensors` 运行时集成检查 |
| Workbench 传感器展示/导出 | PASS（状态导出/遥测行；人工截图未更新） | `--sensors=on` 自动模式状态 JSON 包含 IMU（accel/gyro）、编码器（ticks/距离/速度）、ToF/雷达采样；遥测面板增加 sensors 行；`verify_workbench_gui.py --expect-sensors` PASS |
| 完整动态世界行为/碰撞/场外定位 | NOT DONE | 暂无虚拟行人行为机、实体碰撞/任务交互消费、场外定位与虚实同步 |
| 完整传感器真实性/标定 | NOT DONE | 包围圆近似、无雨雾对雷达/ToF 衰减、无共享源协方差接入设备、无执行器/地形/接触扰动；A12 未标定 |
| C ABI 传感器开放 | NOT DONE | 传感器数据仅在进程内 ObservationBundle；C ABI v1 尚未携带 IMU/编码器/距离数据 |

## 3. 验证结果汇总

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug 构建与 CTest | PASS | `pwsh -NoProfile -File tools/build.ps1`：**33/33 tests passed**（新增 `core.algorithm_slot`、`core.entity_dynamics`、`core.sensors`） |
| WSL Linux GCC Sanitizer | PASS（4 项缺 Linux 模型运行库 Skipped） | `pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize`：**29 passed，4 skipped**，无 sanitizer 报告 |
| WSL Coverage 构建与门禁 | PASS | `ctest --preset linux-gcc-coverage --output-on-failure --no-tests=error`：29 passed，4 skipped；`tools/check_coverage.py`：`lines 3742/4156 (90.04%)`、`functions 429/459 (93.46%)`（排除 4 个外部运行库后端） |
| 可选渲染/工作台测试 | PASS | `core.render_observation_source` PASS、`core.workbench_logic` PASS（57 项检查） |
| GUI 自动验证（活动插件/传感器/实体运动） | PASS | `verify_workbench_gui.py`：active plugin sync PASS、active plugin async PASS、`--sensors=on --entity-velocity` PASS；状态 JSON IMU/编码器/ToF/雷达与实体 x=1.37 符合预期 |
| 既有回归 | PASS | 主工作台/模型工作区/算法工作区/闭环/阶段/撕裂验证在本轮前均已通过；核心 CMake/测试修改后默认与可选 CTest 通过 |
| C++ lint / clang-format | PASS | 126 文件，1 条已注记 `_dupenv_s` 释放；格式化通过 |
| 审阅架构门禁与自测 | PASS | 13 规则 PASS（1 条已注记 RA-002 字节预算路径）；规则自测 8 tests OK |
| 文档门禁 / 基线 | PASS | 文档链接/ADR/报告索引 PASS；基线 15 文件 0 失败 |
| GitHub Actions 远端运行 | NOT RUN | 未触发远端 Actions；GUI job 仍待远端确认 |

## 4. 复现命令（仓库根目录，相对路径）

```powershell
pwsh -NoProfile -File tools/build.ps1
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-coverage

cmake -S . -B build/render-poc -G Ninja -DCMAKE_BUILD_TYPE=Release -DFOGRE_BUILD_WORKBENCH_GUI=ON -DFOGRE_BUILD_RENDER_POC=ON
cmake --build build/render-poc --target fogrescue_workbench_gui test_workbench_logic test_render_observation_source
ctest --test-dir build/render-poc -R "core.render_observation_source|core.workbench_logic" --output-on-failure

uv run python tools/lint_cpp.py
uv run --no-sync python tools/review/check_review_rules.py
uv run --no-sync python tools/review/test_check_review_rules.py -v
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
```

GUI 自动验证示例（需要仓库内测试目标构建出的 plugin DLL / QR 资源）：

```powershell
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/active_algo_verify/sync "ES1-142-B-P4=build/render_poc/verify_final/qr.png" --auto-steps=160 --active-algorithm=plugin --algorithm-plugin=build/render-poc/tests/fogrescue_test_plugin_a.dll --screenshot=build/active_algo_verify/sync.png --hidden
uv run python tools/poc/verify_workbench_gui.py build/active_algo_verify/sync --screenshot build/active_algo_verify/sync.png --expect-active-algorithm-id plugin:fogrescue_test_plugin_a.dll --expect-algorithm-mode sync --expect-speed 0.4 --expect-debug-text plugin_a
```

## 5. 后续

- 统一工作台异步执行服务（Model/Algorithm Workspace Auto-run 后台化、结果订阅与 UI 不阻塞）。
- 动态实体行为（虚拟行人/任务实体运动与交互、碰撞、场外定位/虚实同步）。
- 传感器深化：共享源协方差/偏置/随机游走/异常状态接入设备与执行器/环境扰动；C ABI v2 传感器传输；雨雾/遮挡对雷达/ToF 的影响与实测标定。
- FRS-09 逐像素雾 Shader、FRS-11 ExperimentManifest、FRS-12 分项覆盖率。
