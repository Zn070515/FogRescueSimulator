# 2026-12-14 W6 车辆边界与 W7 实验任务事件引擎验证报告

关联：`docs/03_WORLD.md`、`docs/08_DELIVERY_AND_TESTS.md`（W6、W7、A11/A12）、[ADR-015](../adr/015-vehicle-boundary-and-experimental-mission-engine.md)

## 1. 交付内容

| 模块 | 文件 | 说明 |
|---|---|---|
| 车辆接口与替身 | `include/fogrescue/core/vehicle.hpp`、`src/core/vehicle.cpp` | `IVehicleModel` 中性接口；`TestPoseProvider` 脚本位姿驱动；`TestVehicleStub` 显式非物理指令链测试替身（忽略转向、仅测试平移、`is_calibrated()==false` 与明确 calibration_status） |
| 运行时/会话集成 | `include/fogrescue/core/runtime.hpp`、`src/core/runtime.cpp`、`include/fogrescue/core/session.hpp`、`src/core/session.cpp` | 可选 `RuntimeConfig::vehicle`；构造/reset 恢复初始位姿并清空 active command；每步收集有效指令后更新车辆/投影位姿并提交权威快照；`vehicle_model()/vehicle_calibrated()/active_vehicle_command()` |
| 工作台标记 | `include/fogrescue/core/workbench.hpp`、`src/core/workbench.cpp` | 遥测与实验元数据增加 `vehicle_model_id`、`vehicle_calibration_status`、`vehicle_calibrated`，供界面/导出醒目标记未标定 |
| 实验任务规则 | `include/fogrescue/core/mission.hpp`、`src/core/mission.cpp` | schema v1 严格任务 JSON；`enter_zone`/`exit_zone`/`stay_in_zone`/`timeout` 规则、旋转区域判定、repeat、reset 重设超时基准；`MissionEngine::update` 返回新事件并保存历史 |
| 示例配置 | `config/missions/demo_fog_rescue_experimental.json` | `experimental_not_official` 示例规则（进入/停留 500 ms/离开/30 s 超时），不含正式计分/判罚 |
| 测试 | `tests/test_vehicle.cpp`、`tests/test_mission.cpp` | 位姿 provider 排序/采样/忽略指令；stub 平移/保持/转向忽略/reset/标定标记；运行时集成与 reset generation；工作台元数据标记；任务规则事件/旋转区域/repeat/严格校验 |

## 2. 执行结果

- Windows MSVC Debug（warnings-as-errors，本地配置 ONNX Runtime 1.32.0、LiteRT 2.4.1 与 mybike 模型路径）：
  - `ctest --preset windows-msvc-debug`：**27/27 tests passed**。
  - `core.vehicle`：**PASS（68 checks）**，包含：
    - `TestPoseProvider` 乱序 waypoint 稳定排序、时间区间采样、负时间拒绝、reset 恢复初始位姿、忽略命令、未标定标记；
    - `TestVehicleStub` 非物理平移（速度 2 m/s × 0.5 s = 1 m）、无新指令时保持、按朝向移动、转向值被忽略、显式测试 scale、非有限配置拒绝、reset 清空 last command；
    - 运行时集成：帧→算法指令→生效→stub 位姿从 0→0.1 m→0.2 m（sample-and-hold），reset 后 generation 2、位姿归零、active command 清空；`TestPoseProvider` 按 1 s waypoint 将快照位姿切到 `(2,3,1.0)`；`vehicle_calibrated()==false`；
    - 工作台遥测与导出元数据包含 `TestPoseProvider` / `UNCALIBRATED_TEST_POSE_PROVIDER` / `calibrated=false`。
  - `core.mission`：**PASS（62 checks）**，包含：
    - 加载 `experimental_not_official` 示例：离开区域→进入（100 ms）→停留 500 ms（600 ms 触发）→离开（800 ms）→重复进入不重复触发→30 s 超时仅一次，事件数 4；
    - reset(5 s) 后超时基准重设为 35 s；
    - 旋转 90° 矩形区域内外判定、repeat 规则多次进入/周期超时；
    - 严格校验拒绝坏 JSON、未知 schema、空规则、未知类型、缺失区域实体、重复 id、缺失/零 duration、非法字段组合、未知字段、非布尔 repeat、缺失文件、引擎构造空规则/重复 id/缺失区域。
- WSL Linux GCC Sanitizer（`linux-gcc-sanitize`，ASan+UBSan+LSan + warnings-as-errors）：
  - **23 passed，4 skipped**（ONNX ×2、LiteRT ×2 因本地 Linux 缺运行库/模型跳过），无 sanitizer 报告。
- `tools/lint_cpp.py`、clang-format、`tools/check_docs.py`、`tools/verify_baseline.py`：提交前运行并 PASS。

## 3. 验收状态说明

| 项 | 状态 | 说明 |
|---|---|---|
| W6 车辆接口边界 | PASS | 中性接口与运行时可选的位姿/命令链集成完成 |
| W6/A11 真实车辆闭环 | BLOCKED | 车辆参数、轴距、舵机映射、指令语义未确认；TestVehicleStub 明确为非物理替身，不宣称闭环验收 |
| W6/A12 运动标定 | BLOCKED | 无实车测量/参考数据，所有相关参数保持未标定 |
| W7 实验任务事件规则 | PASS | 版本化实验规则引擎与示例，明确非官方计分规则 |
| 官方规则/评分适配 | NOT RUN | 等待官方正式规则资料 |

## 4. 已知限制

- `MissionEngine` 尚未接入 `SimulationRuntime`/工作台自动更新循环，也未写入 `WorldState.virtual_world.mission_events_recorded`；当前可由调用方持有场景/位姿手动驱动。
- 未实现跨线、碰撞、多区域组合等任务条件，也未实现正式计分/罚时。
- 未实现真实车辆运动学/动力学、舵机映射与标定；`TestVehicleStub` 仅用于指令链与时序测试。
