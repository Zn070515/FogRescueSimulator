# 2026-12-14 World & Observation Fidelity Sprint II（P1 批次）验证报告

关联：`docs/03_WORLD.md`、`docs/04_TIME_AND_FIDELITY.md`、`docs/REVIEW_ARCHITECTURE.md`、[ADR-021](../adr/021-observation-causality-and-fidelity-sprint2.md)、审核输入 `ChatGPT.md`（锁定提交 `5890b719`）

## 1. 审核问题处置

| 编号 | 优先级 | 状态 | 处理与证据 |
|---|---|---|---|
| FRS-01 使用未来快照生成历史图像 | P1 | PASS（已修复） | `RenderObservationSource` 记录有界快照历史，事件时刻按零阶保持查询 `snapshot_at_or_before`；早于最早快照显式报错；`core.render_observation_source` 验证 t=1ms 刷新使用 t=0 快照而非 t=2ms 快照 |
| FRS-02 曝光/滚动快门完成时间未纳入交付 | P1 | PASS（已修复） | `screen_capture_completed_time() = start + exposure + (height-1)*line`；行完成时刻采样式滚动快门；`Frame.delivery_time_ns = completed_time`；观测管线以 `delivery_time_ns` 为基准加延迟/抖动；`core.screen_camera`、`core.observation_pipeline` 测试 |
| FRS-03 运行时无法提供跨刷新曝光图像历史 | P1 | PASS（已修复） | `RenderObservationSource` 拆分 CaptureStart/CaptureComplete，按时间事件顺序处理 DisplayRefresh，完成时合成；显示历史容量按拍屏窗口动态计算并在 reset 清理；`core.render_observation_source` 用真实调度+跨刷新撕裂逐像素对照参考合成 PASS |
| FRS-04 旧观测仍可产生覆盖新观测的指令 | P1 | PASS（已修复） | 默认 `OrderPolicy::kDropStaleFrameId` 同 poll 按 frame_id 升序并丢弃迟到旧帧，保留 `kAllowOutOfOrder`；新增 `out_of_order_dropped` 计数与 Runtime/Workbench 遥测；`core.observation_pipeline` 测试覆盖默认丢弃与 legacy 路径 |
| FRS-05 GUI 导入算法不能接管主仿真 | P1 | NOT DONE（保留，下一阶段） | 仍在 Algorithm Workspace 独立观察，主会话固定 DemoVisionAlgorithm；需 Active Algorithm Selection 与会话重建/暂停期切换设计 |
| FRS-06 GUI Auto-run 同步阻塞主线程 | P1 | NOT DONE（保留，下一阶段） | 模型/插件 Auto-run 仍在 GUI 主循环同步调用；需统一异步算法执行服务与结果订阅 |
| FRS-07 Renderer/GUI 未纳入 CI 构建 | P1 | 部分 PASS（构建纳入；GL 运行时 CI NOT RUN） | `ci.yml` 新增 `build-windows-gui-release`：MSVC Release 构建 Renderer/GUI/PoC demos 并运行非 GL CTest；新增 `core.workbench_logic`（Model/Algorithm Workspace 配置/错误/插件生命周期）PASS；`core.render_observation_source` 在本地 Windows OpenGL 环境 PASS，公共 CI 暂排除（headless GL 环境 NOT RUN） |
| FRS-08 雾光学忽略雾区 yaw | P2 | PASS（已修复） | 射线变换到雾区局部旋转坐标系后求交；`core.fog` 新增 90° 旋转雾区光程测试 PASS |
| FRS-09 QR 纹理雾效与普通颜色衰减不一致 | P2 | NOT DONE（保留） | 仍为纹理 tint 近似；需逐像素/深度或光程 Shader，同时保留实验性雾与官方式规则遮挡可替换设计 |
| FRS-10 默认图像缓存占用过高 | P2 | 部分 PASS（默认预算修正；完整录制/分模式缓存未做） | `RuntimeHistoryConfig` 默认观测帧 512 帧 + `max_observation_bytes` 256 MiB 字节预算，超限淘汰最旧帧并计数；`core.workbench` 新增字节预算测试 PASS；异步落盘录制与调试/实时模式分级待后续 |
| FRS-11 实验元数据不足以完整复现 | P2 | NOT DONE（保留） | 尚缺版本化 ExperimentManifest（完整 MissionDefinition、显示/光学/车辆参数、算法/模型哈希、随机状态检查点等） |
| FRS-12 覆盖率统计跳过未执行编译单元 | P2 | NOT DONE（保留） | 覆盖率脚本仍跳过无 `.gcda` 对象并排除 4 个外部运行库后端；按子系统独立披露与未执行单元计零待后续 |

## 2. 本轮新增/修改

- 观测时序与因果：`include/fogrescue/core/screen_camera.hpp`、`src/core/screen_camera.cpp`、`src/core/observation_pipeline.cpp/.hpp`、`src/renderer/observation_source.cpp/.hpp`、`src/renderer/world_renderer.cpp/.hpp`。
- 遥测/内存预算：`include/fogrescue/core/runtime.hpp`、`src/core/runtime.cpp`、`include/fogrescue/core/workbench.hpp`、`src/core/workbench.cpp`、`src/workbench_ui/workbench_session.cpp`、`src/workbench_ui/main.cpp`。
- 雾几何：`src/core/fog.cpp`、`include/fogrescue/core/fog.hpp`。
- 测试：`tests/test_render_observation_source.cpp`（新增，Renderer ON 时 CTest）、`tests/test_workbench_logic.cpp`（新增，GUI ON 时 CTest）、`tests/test_screen_camera.cpp`、`tests/test_observation_pipeline.cpp`、`tests/test_fog.cpp`、`tests/test_vehicle.cpp`（同刻多帧改用唯一 frame_id）、`tests/test_workbench.cpp`（观测字节预算）、`poc/render_poc/render_stage_demo.cpp`（新完成时刻语义下的撕裂行时间）。
- CI/规则：`.github/workflows/ci.yml` 新增 `build-windows-gui-release`；`tools/review/check_review_rules.py` 更新 RA-002 字节预算契约与 RA-013 GUI 构建门禁。
- 文档：ADR-021、本报告。

## 3. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug 构建与 CTest | PASS | `pwsh -NoProfile -File tools/build.ps1`：30/30 tests passed（含更新后的 `core.screen_camera`、`core.observation_pipeline`、`core.fog`、`core.vehicle`、`core.workbench`） |
| WSL Linux GCC Sanitizer | PASS（4 项缺 Linux 模型运行库 Skipped） | `pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize`：26 passed，4 skipped，无 sanitizer 报告 |
| WSL Coverage 构建与门禁 | PASS | `cmake --preset linux-gcc-coverage && cmake --build --preset linux-gcc-coverage && ctest --preset linux-gcc-coverage --output-on-failure --no-tests=error`：26 passed，4 skipped；`tools/check_coverage.py`：`lines 3362/3726 (90.23%)`、`functions 402/428 (93.93%)`（仍排除 4 个外部运行库后端） |
| 渲染观测因果集成测试 | PASS | `core.render_observation_source`：零阶保持快照选择、跨显示刷新滚动快门逐像素参考对照、完成前不产帧、`delivery_time=7 ms`、reset 清理（4 组检查）PASS |
| 工作台非 GL 逻辑测试 | PASS | `core.workbench_logic`：Model/Algorithm Workspace 未配置/错误/未知后端/缺失插件/状态 JSON/plugin A 加载执行与热重载 46 项检查 PASS |
| 渲染闭环与阶段演示回归 | PASS | `verify_closed_loop.py` PASS（10 帧/10 观测/10 生效指令，`errors=0`）；`verify_render_stage.py` 默认、雾遮挡、撕裂、多 QR 全部 PASS |
| 图形工作台三页自动验证回归 | PASS | `verify_workbench_gui.py` 主流程+参数变更 PASS；ONNX Model Workspace READY PASS；Algorithm Workspace plugin A READY（`plugin_a step=1 gen=1`, speed=0.4）PASS |
| C++ lint / clang-format | PASS | 117 文件，1 条已注记 `_dupenv_s` 释放，格式化通过 |
| 审阅架构门禁与自测 | PASS | 13 规则 PASS（1 条 `REVIEWED`：runtime 观测字节预算 push 路径，带 RA-002 注记）；规则自测 8 tests OK |
| 文档门禁 / 基线 | PASS | `check_docs.py` 74 Markdown PASS；`verify_baseline.py` 15 文件 0 失败 |
| Workflow 语法与策略 | PASS | PyYAML + actionlint v1.7.7 对三个 workflow 0 findings；RA-012/RA-013 通过 |
| GitHub Actions 远端运行（含新增 GUI job） | NOT RUN | 本地未触发远端 Actions；新增 Windows GUI Release job 首次远端运行待推送后确认 |

## 4. 复现命令（仓库根目录，相对路径）

```powershell
pwsh -NoProfile -File tools/build.ps1
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-coverage

# 可选渲染/GUI 构建与因果测试（Windows Release）
cmake -S . -B build/render-poc -G Ninja -DCMAKE_BUILD_TYPE=Release -DFOGRE_BUILD_WORKBENCH_GUI=ON -DFOGRE_BUILD_RENDER_POC=ON
cmake --build build/render-poc --target test_render_observation_source test_workbench_logic fogrescue_workbench_gui fogrescue_closed_loop_demo fogrescue_render_stage_demo
ctest --test-dir build/render-poc -R "core.render_observation_source|core.workbench_logic" --output-on-failure

uv run python tools/lint_cpp.py
uv run --no-sync python tools/review/check_review_rules.py
uv run --no-sync python tools/review/test_check_review_rules.py -v
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
```

## 5. 后续建议（按审核优先级）

1. **FRS-05/FRS-06**：Active Algorithm Selection 与统一异步算法执行服务（GUI 只订阅结果/状态，不在主循环同步执行用户算法；支持暂停期热重载与源帧时效）。
2. **世界与传感器真实性**：WorldState 动态实体实例状态、虚拟行人/任务实体演化、碰撞/交互消费 `virtual_collidable`/`sensor_visible`、`ObservationBundle` 扩展 IMU/编码器/距离传感器契约，并把 OU/共享协方差随机过程接入设备/共享扰动源。
3. **FRS-09**：基于深度/光程的逐像素雾效 Shader，并保持实验性光学雾与规则遮挡双模式可替换。
4. **FRS-11/FRS-12**：版本化 ExperimentManifest、按子系统分项覆盖率与无 `.gcda` 编译单元计零策略；FRS-10 的异步落盘录制/分模式缓存。
