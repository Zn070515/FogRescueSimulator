# ADR-021: 观测因果链与渲染调度修正（World & Observation Fidelity Sprint II · P1 批次）

- **日期**：2026-12-14
- **状态**：Accepted（针对审核 FRS-01/02/03/04/07/08/10 部分修复；FRS-05/06/09/11/12 及世界动态/传感器体系仍待后续）
- **关联**：`docs/03_WORLD.md`、`docs/04_TIME_AND_FIDELITY.md`、`docs/05_INTEGRATION.md`、`docs/REVIEW_ARCHITECTURE.md`、[ADR-016](016-world-integration-and-transaction.md)、[ADR-017](017-formal-renderer-observation-chain.md)、[ADR-018](018-graphical-workbench-main-workspace.md)

## 背景

对 `5890b719` 的深度审核指出：`RenderObservationSource::advance()` 在处理显示刷新/采集事件时直接使用调用时刻的最新 `WorldSnapshot`，任意采样相位下会用未来世界状态渲染历史时间戳图像（FRS-01）；屏幕拍屏的曝光/滚动快门完成时间未进入图像可交付时间与观测管线（FRS-02）；实时调度中采集事件立即完成，跨显示刷新的滚动快门无法取得真实显示刷新历史（FRS-03）；观测帧未按 `frame_id` 防乱序，旧观测可能产生覆盖新观测驱动的指令（FRS-04）；此外雾区光学忽略 `yaw_rad`（FRS-08）、默认图像历史内存占用过高（FRS-10）、Renderer/GUI 未进入 CI 构建（FRS-07）。

## 决策

1. **WorldSnapshot 零阶保持历史（FRS-01）**：
   - `RenderObservationSource` 以 `snapshot->simulation_time_ns` 记录有界快照历史（4096 条），要求时间单调。
   - 显示刷新/直出采集事件以事件时刻查询 `snapshot_at_or_before(event_time)`（零阶保持）；若事件时刻早于最早快照则显式抛错，禁止使用未来快照回填历史事件。
2. **曝光/滚动快门完成时间语义（FRS-02）**：
   - `core.screen_camera`：每行在 `exposure_start + exposure_ns + row * line_time_ns` 完成曝光时采样显示帧；整帧最早可交付时间为 `screen_capture_completed_time() = exposure_start + exposure_ns + (height - 1) * line_time_ns`（新增公开函数与溢出检查）。
   - `WorldRenderer::capture_observation` 将 `Frame.delivery_time_ns` 设为上述完成时间（`capture_time_ns` 仍为曝光起始时间）；`ObservationPipeline` 以 `frame.delivery_time_ns()` 为基准加配置延迟/抖动，不再在图像存在之前排程交付。
   - 显示刷新历史容量根据拍屏配置的最长曝光+读出窗口动态计算（4–256 帧），避免快速显示刷新下样本不足；会话 reset 通过 `WorldRenderer::clear_display_history()` 清除旧代际显示帧。
3. **CaptureStart / DisplayRefresh / CaptureComplete 时间事件调度（FRS-03）**：
   - `RenderObservationSource` 将拍屏拆分为开始事件（分配 frame_id、计算完成时刻）与完成事件；按时间顺序处理显示刷新、拍屏完成、拍屏开始（同刻优先级：刷新 → 完成 → 开始），完成时才从已积累的显示历史合成像素。
   - 支持多帧重叠曝光的有界待完成队列（上限 64）；`stop_time_ns` 只停止新采集开始，已开始曝光仍可完成；`reset()` 清空快照历史、待完成采集、显示刷新历史与帧号。
   - 新增可选渲染器集成测试 `tests/test_render_observation_source.cpp`：验证跨步刷新使用历史快照、跨刷新真实拍屏与参考合成逐像素一致、完成前不产出帧、`delivery_time_ns` 等于完成时刻、reset 清理。
4. **观测交付防乱序（FRS-04）**：
   - `ObservationPipelineConfig` 新增 `order_policy`，默认 `kDropStaleFrameId`：同一 poll 内按 `frame_id` 升序交付，并丢弃 `frame_id <= 已交付最大 frame_id` 的迟到旧帧，新增 `out_of_order_dropped_count` 及 Runtime/Workbench 遥测字段；保留 `kAllowOutOfOrder` 供显式实验/兼容对比。
   - 测试覆盖 F1(早采集晚可用) 与 F2(晚采集早可用) 的默认丢弃与 legacy 允许乱序两种策略。
5. **雾区旋转几何一致（FRS-08）**：
   - `compute_fog_attenuation` 将射线变换到雾区 `yaw_rad` 局部坐标系后再做盒体 slab 求交，与任务区域/渲染几何一致；补充 90° 旋转雾区测试。
6. **观测历史内存预算（FRS-10 部分）**：
   - `RuntimeHistoryConfig` 默认值下降为观测 512 / 调试 1024 / 时序 2048 / 指令 2048，并新增 `max_observation_bytes`（默认 256 MiB）字节预算：保留原始观测帧时同时受数量与字节预算约束，超限淘汰最旧帧并计数；单帧超过总预算则不保留并计数。新增 `test_observation_byte_budget` 测试。
7. **Renderer/GUI 纳入 CI 构建（FRS-07 部分）**：
   - CI 新增 `build-windows-gui-release` job：Windows MSVC Release 下配置 `FOGRE_BUILD_RENDERER=ON`、`FOGRE_BUILD_WORKBENCH_GUI=ON`、`FOGRE_BUILD_RENDER_POC=ON`，全量构建并运行排除 OpenGL 隐藏窗口测试的 CTest。
   - 新增非 GL 冒烟测试 `tests/test_workbench_logic.cpp`（`core.workbench_logic`）覆盖 Model/Algorithm Workspace 未配置、错误状态、状态 JSON、测试插件加载/执行/热重载；CI 该 job 会运行该测试。
   - `workflow-lint`/`ci.yml` 规则 `RA-013` 增加 GUI Release 构建与 GUI 开关检查。

## 后果与验证

- 观测链路的事件时刻与快照时间、曝光/读出完成时刻、观测交付顺序进入因果链；真实运行时跨显示刷新拍屏由真实调度事件驱动并通过逐像素对照测试。
- 默认原始观测历史从约 4.78 GiB（4096×720×540 RGB8）降至 256 MiB 字节预算/512 帧上限，工作量测与命令遥测保持独立有界。
- 既有渲染闭环/阶段/撕裂/多 QR 与三页工作台自动验证在修正后全部重新通过（见 `docs/reports/2026-12-14-world-observation-fidelity-sprint2.md`）。
- 仍未处理（保留）：FRS-05 导入算法接管主仿真；FRS-06 GUI Auto-run 异步服务化；FRS-09 基于深度/光程的逐像素雾 Shader（QR 纹理 tint 仍为近似）；FRS-11 完整 ExperimentManifest；FRS-12 覆盖率按子系统/未执行编译单元完整统计；审核建议中的动态世界实体状态、传感器契约（IMU/编码器/雷达/ToF）与 OU/协方差扰动接入设备链路。
- CI 中 GUI job 目前为 Release 编译 + 非 GL 逻辑测试；隐藏窗口 OpenGL 运行时测试（`core.render_observation_source`）仅本地 Windows OpenGL 环境验证，公共 runner GL 运行标记 NOT RUN。
