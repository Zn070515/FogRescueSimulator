# ADR-040: 基于确定性重仿真的离线任意视角重渲染

- **日期**：2026-12-15
- **状态**：Accepted
- **关联**：`docs/04_TIME_AND_FIDELITY.md`、`docs/06_WORKBENCH.md`、[ADR-017](017-formal-renderer-observation-chain.md)、[ADR-036](036-offline-resimulation-and-branch-execution.md)、[ADR-037](037-experimental-kinematic-test-vehicle.md)

## 背景

Replay 之前只能查看录制下来的拍屏帧，无法从历史实验重建指定时刻的场景并按其他视角重新渲染；离线重仿真已能按 Manifest + 录制输入帧重建确定性运行时并重执行，但 `run_resimulation()` 不暴露运行过程中的不可变 `WorldSnapshot`，因此也无法把重执行产生的世界状态交由正式渲染器输出任意视角。需要在不破坏世界状态权威与不伪造真值的前提下，补齐“确定性重执行 + 任意时刻/视角离线渲染”的最小产品能力。

## 决策

### 1. 重仿真观察回调
- `run_resimulation()` 新增默认参数 `ResimulationStepObserver = std::function<void(TimeNs, WorldSnapshot const&)>`：在 runtime 初始化/必要 reset 后的初始状态以及每个物理步提交后调用，参数为当前仿真时间与不可变共享 `WorldSnapshot`；观察者不得修改世界状态。现有调用保持默认空回调兼容。
- 测试 `core.resimulation` 验证观察回调：时间单调递增、首尾覆盖 0..end、快照非空且 `world.simulation_time_ns` 与观察时间一致、同算法事件仍完全匹配。

### 2. 离线重渲染工具 `fogrescue_rerender`
- 新增 `poc/resim_rerender/main.cpp` 与可选渲染器目标 `fogrescue_rerender`（`FOGRE_BUILD_RENDERER=ON` 时构建并安装到 `bin/`，链接 `FogRescue::Render/Core/Algorithms`）：
  - 输入：实验 JSON（经 `load_resimulation_plan` 严格校验）、`--out-dir`、`--time-ms=T[,T...]`、`--view=developer|referee|competition|vehicle[,...]`、可选 `--generation=N`、算法选择（`demo` 读 Manifest DemoVision 配置、`plugin` C ABI、`model` ONNX/TFLite）以及 `label=qr.png` QR 资源。
  - 程序从 Manifest `run_config.renderer` 重建 `RendererConfig`：视图/显示分辨率、FOV、display fit/refresh、实验双视角布局、vehicle_camera 挂载、fog 光学参数与 per-zone density、场景 arena 推导的 developer/referee 相机；缺少场景所需 QR 纹理时显式报错，不创建假贴图。
  - 通过重仿真观察者在线选出每个请求时间点**不晚于请求时间的最近快照**（零阶保持；请求早于起始时间时使用初始快照；晚于结束时间时使用最终快照并在报告记录实际 snapshot 时间）；同一重执行仅运行一次，重复/乱序时间排序去重。
  - 对每个快照，向渲染器记录其 `virtual_world.vehicle_pose.ground_truth_pose`（显式标注 `pose_source="virtual_ground_truth"`）后按请求视图调用 `WorldRenderer::render_view()`，输出 PNG 与 `rerender_report.json`（实验名、算法标签、`matches_original`、重仿真 warnings、每项 requested/snapshot 时间、尺寸、文件名、`optics_calibrated=false`/`vehicle_calibrated=false`）。competition 视图输出合成后的显示缓冲尺寸（如 960×720），其余视图输出 view 分辨率（如 720×540）。
  - 双视角配置沿用 Manifest（实验性非官方协议）；渲染器内部创建隐藏窗口并 RAII 关闭，不触碰实时工作台世界。

### 3. 验证脚本与文档
- 新增 `tools/poc/verify_rerender.py`：校验报告字段、未标定标记、虚拟真值位姿来源、每个渲染文件存在、PNG 尺寸匹配报告、图像非空、快照时间不晚于请求时间、多时间点渲染确实不同。
- 更新 README/DEVELOPER_PREVIEW，新增本 ADR 与验证报告。

## 后果与已知限制

- 重渲染基于确定性重仿真，沿用 ADR-036 限制：仅 `deterministic_synchronous`、完整未丢事件日志、accepted 帧提交与可读取像素（FGFS 侧车 stride=1 且未淘汰或内联 Base64）、不支持中途参数修改/算法切换、仅 `TestVehicleStub`/`ExperimentalKinematicVehicleModel`。异步/丢事件日志不能直接重渲染。
- 离线重渲染使用 **Virtual Ground Truth** 车辆位姿与权威世界/实体状态，不重放场外定位噪声/丢包/失效策略、拍屏曝光/滚动快门/畸变或原录制光学时序；`competition` 视图是直接渲染的虚拟显示画面，不等同于录制时的拍屏帧。需要复现环境感知噪声时仍应使用 GUI 录制/重仿真观测链。
- 渲染结果继承所有未标定光学/车辆/场景假设；`fogrescue_rerender` 依赖 raylib/OpenGL 与可用隐藏窗口环境及外部 QR 资源，不在默认 core-only 构建/包内；官方双视角与任务规则仍未确认，A11/A12 保持 BLOCKED。
