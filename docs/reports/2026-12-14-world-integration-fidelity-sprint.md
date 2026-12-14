# 2026-12-14 World Integration & Fidelity Sprint 修复验证报告

关联：`docs/03_WORLD.md`、`docs/04_TIME_AND_FIDELITY.md`、`docs/05_INTEGRATION.md`、`docs/08_DELIVERY_AND_TESTS.md`、[ADR-016](../adr/016-world-integration-and-transaction.md)、审核基线 `0bbafc07`

## 1. 审核问题处置对照

| 审核项 | 状态 | 处理 |
|---|---|---|
| P0 车辆步进时间因果错误 | PASS（已修复） | 事务顺序改为：用上一有效指令积分 `[t,t+dt)` → 原子提交位姿/任务计数 → 处理 `t+dt` 到期观测/算法/指令 → 新指令用于下一区间；`Session::step_physics_with_state`；测试覆盖零延迟、非零延迟、同刻多指令、停车、倒车与 NaN 拒绝 |
| P1 双世界实体归属/交互语义 | PASS（已修复） | 示例场景道路/边界/QR 改为 Virtual；物理世界仅真实障碍；schema 强制执行 kind/layer 约束并禁止 virtual `collidable`；新增 `virtual_collidable`/`sensor_visible` 与四类查询方法 |
| P0 MissionEngine 未进入世界循环 | PASS（已接入） | `RuntimeConfig::mission` 可选接入；每步按 `t+dt` 位姿评估并写入 `VirtualState.mission_events_recorded`；工作台流式记录 `mission_event` 与元数据 |
| P0 车辆位姿驱动实际渲染相机 | PASS（闭环演示已接通；正式 Renderer 仍为后续） | 新增 `VehicleCameraMount` 位姿→相机映射；封闭渲染演示相机由快照位姿驱动，输出 `pose_trace.csv`；`verify_closed_loop.py` 校验车辆前进与相机跟随 |
| P0 统一 World Runtime | 部分完成 | Runtime 已同时驱动物理位姿、任务状态、观测交付、算法/指令扰动与权威快照；独立虚拟摄像机/显示屏/拍屏/雾区光学链路尚未实现（见第 4 节） |
| P0 OU/共享源相关噪声接入世界 | 未完成（保留） | 仅完成转向噪声单位拆分；OU/共享源与执行器/环境扰动注入点仍待设计接入 |
| P1 异步执行与热重载并发冲突 | PASS（已加固） | `DynamicAlgorithm` 互斥保护全部回调与 reload，等待执行中调用完成再卸载旧库；新增并发 worker+reload 测试 |
| P1 Runtime 历史无界增长 | PASS（已修复） | `RuntimeHistoryConfig` 有界保留 + 单调总量/丢弃计数；`RuntimeEventCallbacks` 流式回调；`MissionEngine` 保留事件有界 |
| P1 控制指令乱序 | PASS（已修复） | `CommandChannel` 丢弃低于已交付序号的迟到指令并计数；测试覆盖乱序迟到与 clear 重置 |
| P1 NaN/Inf 控制指令 | PASS（已修复） | `CommandChannel` 拒绝非有限值/未知转向语义；Runtime 记录错误；测试验证 NaN 指令不进入世界且后续有效指令正常 |
| P1 转向噪声量纲不一致 | PASS（已修复） | 按 `SteeringKind` 拆分 rad / rad/s / servo rad 三个 sigma，零 sigma 不消耗随机流 |
| P1 实验回放跨会话时间推进 | PASS（已改进） | 事件增加 `session_generation`；`ExperimentReplay::for_generation()` 支持按会话时间定位，全局记录顺序保留；尚未实现完整世界状态重放重建 |
| P2 量化转换 `llround` 溢出边界 | PASS（已修复） | 先在浮点域 clamp 再 `llround`；分类/检测输出与 YOLO 解码拒绝非有限值 |
| P2 SimClock / 任务超时溢出 | PASS（已修复） | SimClock 改为显式当前时间并抛 `overflow_error`；任务 timeout/停留计时检查溢出/安全差值 |
| 真实模型强制纳入 CI | 未完成（保留） | ONNX/LiteRT 运行库依赖仍在本地缺失时 Skipped；本地 Windows 已真实运行 27/27（含 LiteRT mybike 模型可选检查） |

## 2. 新增/修改模块

- `include/fogrescue/core/runtime.hpp`、`src/core/runtime.cpp`：事务步进顺序、可选 MissionEngine、`RuntimeHistoryConfig`、总量/丢弃计数、`RuntimeEventCallbacks`、车辆/任务访问器。
- `include/fogrescue/core/session.hpp`、`src/core/session.cpp`：`step_physics_with_state` 原子提交位姿与任务计数。
- `include/fogrescue/core/command_channel.hpp`、`src/core/command_channel.cpp`、`include/fogrescue/core/random.hpp`、`src/core/random.cpp`：乱序/非法命令计数、转向语义噪声单位拆分。
- `include/fogrescue/core/time.hpp`、`src/core/time.cpp`、`src/core/mission.cpp`：时间/超时溢出检查；MissionEngine 有界保留与 total/dropped。
- `include/fogrescue/core/experiment_log.hpp`、`src/core/experiment_log.cpp`：`session_generation` 字段、CSV 列、`for_generation`。
- `include/fogrescue/core/workbench.hpp`、`src/core/workbench.cpp`：回调式事件流、命令拒绝/历史丢弃遥测、任务遥测/元数据/事件记录。
- `include/fogrescue/core/scene.hpp`、`src/core/scene.cpp`、`config/scenes/demo_fog_rescue.json`：双世界归属纠正与交互属性。
- `include/fogrescue/core/vehicle_camera.hpp`、`src/core/vehicle_camera.cpp`、`poc/render_poc/closed_loop_demo.cpp`、`tools/poc/verify_closed_loop.py`：车辆位姿驱动相机与姿态轨迹校验。
- `include/fogrescue/core/dynamic_algorithm.hpp`、`src/core/dynamic_algorithm.cpp`：热重载/执行互斥保护。
- `src/algorithms/tflite_model_algorithm.cpp`、`src/core/detection.cpp`：量化限幅顺序与非有限输出拒绝。
- 测试更新/新增断言：`tests/test_vehicle.cpp`、`test_workbench.cpp`、`test_command_channel.cpp`、`test_random.cpp`、`test_time.cpp`、`test_mission.cpp`、`test_scene.cpp`、`test_detection.cpp`、`test_dynamic_algorithm.cpp`。

## 3. 执行结果

- Windows MSVC Debug（warnings-as-errors，本地 ONNX Runtime + LiteRT + mybike 模型已配置）：
  - `ctest --preset windows-msvc-debug`：**27/27 tests passed**。
  - 关键测试检查数：`core.scene` 87、`core.vehicle` 136、`core.workbench` 219、`core.mission` 71、`core.dynamic_algorithm` 53、`core.command_channel` 163、`core.random` 409、`core.time` 54、`core.detection` 56。
  - 新增因果性断言：帧在 t=0、10 ms 周期步进下，零延迟指令仅作用于 `[10,20) ms`（t=10 ms 位姿仍为 0，t=20 ms 位移 0.02 m）；30 ms 延迟指令 t=40 ms 生效但位姿仍 0，t=50 ms 位移 0.02 m；同刻两条指令取后者，随后停车/倒车边界正确；NaN 指令被拒并计入错误，下一有效指令正常生效。
- 渲染闭环演示（`build/render-poc` 重新编译 `fogrescue_closed_loop_demo` 并运行 `config/scenes/demo_fog_rescue.json`、320×240）：
  - `verify_closed_loop.py`：**PASS**；
  - `pose_trace.csv`：10 帧对应 10 行，首帧车辆 x=0.15 m，末帧 x=0.210547577 m，相机 x 跟随车辆、z=0.85 m；
  - 10 条生效指令与红实体减速检测通过原有校验；演示程序输出明确 `vehicle_model=TestVehicleStub calibrated=0`。
- WSL Linux GCC Sanitizer（`linux-gcc-sanitize`，ASan+UBSan+LSan + warnings-as-errors）：
  - **23 passed，4 skipped**（ONNX ×2、LiteRT ×2 缺本地 Linux 运行库/模型），无 sanitizer 报告。
- `tools/lint_cpp.py`（92 C/C++ 文件，0 reviewed aggressive constructs）、clang-format、`tools/check_docs.py`、`tools/verify_baseline.py`：PASS。

## 4. 尚未完成的审核建议（如实保留）

- 独立虚拟摄像机/比赛显示屏/拍屏相机链路、曝光/刷新分离、光学畸变/摩尔纹/滚动快门与真实雾区观测遮挡尚未实现；当前渲染仍位于可选 `poc/render_poc`，未形成正式 Renderer 接口。
- OU 时间相关噪声、共享源协方差、固定偏置/随机游走/周期扰动与执行器/环境/观测分层扰动尚未接入世界运行时；现有世界扰动仍为指令通道延迟抖动与按指令更新采样的高斯噪声。
- 图形化工作台、场景编辑器、模型导入界面与实际图像调试面板未实现；完整世界状态回放重建未实现（当前为重放游标+会话过滤）。
- 真实车辆动力学/标定（A11/A12）仍 **BLOCKED**；`TestVehicleStub` 仅用于指令链与渲染位姿联调，未冒充实车预测。
- 官方规则/计分/HIL 适配未开始；ONNX/LiteRT 运行库在公共 CI 中仍可能跳过。
