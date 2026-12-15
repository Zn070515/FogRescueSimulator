# ADR-037: 实验性阿克曼/自行车运动学测试车辆模型（显式未标定参数）

- **日期**：2026-12-15
- **状态**：Accepted
- **关联**：`docs/03_WORLD.md`、`docs/05_INTEGRATION.md`、`docs/08_DELIVERY_AND_TESTS.md`、`docs/09_OPEN_QUESTIONS.md`、[ADR-015](015-vehicle-boundary-and-experimental-mission-engine.md)、[ADR-036](036-offline-resimulation-and-branch-execution.md)

## 背景

此前 `TestVehicleStub` 仅沿当前航向平移、显式忽略舵角，仅适合测试指令链与时间因果，无法验证弯道循迹、曲率/转角限制、转向控制响应或基于位姿的任务/碰撞分支。AGENTS.md 同时要求：车辆动力学参数、轴距与舵机映射在实车测量确认前不得自行假定为最终参数，测试模型必须明确命名并醒目标记未标定，不得把测试轨迹当作实车预测。

## 决策

### 1. 显式参数的运动学测试车辆
- `include/fogrescue/core/vehicle.hpp` / `src/core/vehicle.cpp` 新增：
  - `ExperimentalKinematicVehicleConfig { wheelbase_m, max_front_wheel_rad, max_speed_mps, std::optional<double> servo_shaft_to_front_wheel_rad }`；所有必填参数默认 `0` 且构造校验必须显式提供有限正值（`max_front_wheel_rad ∈ (0, π/2)`，servo 映射存在时必须 >0）；不提供任何实车假设默认值。
  - `ExperimentalKinematicVehicleModel : IVehicleModel`：
    - `model_id="ExperimentalKinematicVehicleModel"`，`calibration_status="UNCALIBRATED_EXPERIMENTAL_KINEMATIC_TEST_MODEL"`，`is_calibrated()==false`，在 Workbench 徽标/遥测/Manifest 中保持未标定标记。
    - 默认仍保留 `TestVehicleStub` 作为无参默认模型；运动学模型必须显式 opt-in。
    - 输入：`kFrontWheelRad`（限幅至 `±max_front_wheel_rad`）、`kServoShafRad`（仅在配置了显式 `servo_shaft_to_front_wheel_rad` 时按比例映射并限幅，否则视为 0 转角，不假定舵机映射）、`kYawRateRadPerS`（限幅至最大曲率允许偏航率，按 `δ = atan(r·L/v)` 转换为前轮角并再次限幅；零速时无旋转）。
    - 速度限幅至 `±max_speed_mps`；非有限速度/转角命令安全忽略；有效指令采样保持（sample-and-hold），`on_reset` 恢复初始位姿并清空指令/应用状态。
    - 每个物理步按精确圆弧积分：`yaw_rate = v·tan(δ)/L`；直线/圆弧闭式更新位置与航向，结果非有限时保持原状态。
    - 暴露 `applied_speed_mps()` / `applied_front_wheel_rad()` / `applied_yaw_rate_radps()` 供测试/诊断。
- `IVehicleModel` 新增带默认实现 `parameters_json()`；`ExperimentalKinematicVehicleModel` 输出 `{kind:"experimental_kinematic_bicycle", uncalibrated:true, wheelbase_m, max_front_wheel_rad, max_speed_mps, servo_shaft_to_front_wheel_rad|null}`，`TestVehicleStub` 输出 `{kind:"test_vehicle_stub", uncalibrated:true, test_speed_scale}`。

### 2. Manifest、CLI 与工作台集成
- `WorkbenchController` Manifest v4 的 `metadata.vehicle` 增加 `parameters` 对象（由 `IVehicleModel::parameters_json()` 解析写入）；`model_id/calibration_status/calibrated` 标志不变。
- `WorkbenchSessionConfig` 增加 `experimental_kinematic_vehicle` 与 `kinematic_vehicle` 配置；`WorkbenchSession` 车辆成员改为 `std::unique_ptr<IVehicleModel>`，在验证配置后按选择创建 `TestVehicleStub` 或 `ExperimentalKinematicVehicleModel`，成员析构顺序保证 `controller_`（含 runtime/回调）先于 `vehicle_` 销毁。
- Workbench CLI 新增：
  - `--vehicle-model=stub|kinematic_test`（默认 `stub`）；
  - `--wheelbase-m=F --max-front-wheel-rad=F --max-speed-mps=F`（选择 `kinematic_test` 时均必须显式提供且 >0；仅选择 `stub` 时提供这些调参项报错）；
  - `--servo-to-wheel-rad=F`（可选显式舵机→前轮映射）。
  - 顶部徽标显示 `VEHICLE KinematicTestModel UNCALIBRATED`（或 stub 名称 + UNCALIBRATED）；状态 JSON 导出 `vehicle_model_id` 与 `vehicle_calibration_status`。
- 离线重仿真扩展：`ResimulationPlan`/`load_resimulation_plan` 解析 `metadata.vehicle.parameters`：`TestVehicleStub` 支持 `test_speed_scale`（默认 1.0 兼容旧日志），`ExperimentalKinematicVehicleModel` 重建显式运动学参数（缺失/非法/非正值拒绝加载）并继续使用 renderer 初始虚拟位姿逆变换得到初始物理位姿；`run_resimulation` 绑定对应测试模型；其他车辆模型仍显式拒绝。ADR-036 中“仅支持 TestVehicleStub”的限制由本 ADR 扩展为支持这两种显式未标定测试模型。

### 3. 测试与验证
- `core.vehicle` 扩展：参数校验（必填缺失/非正/过大前轮角/非法 servo 映射/NaN 初始位姿）、标记与 `parameters_json`、直线/精确圆弧/采样保持、速度与转角限幅、NaN 指令忽略、倒车弧线方向、偏航率命令转换与零速行为、显式 servo 映射与未映射直行、复位、Manifest 参数记录。
- `core.resimulation` 扩展：使用运动学测试车辆与固定转向算法进入任务区域的实验，重仿真后归一化事件完全匹配（若错误使用直行 stub 将缺失任务事件），非法/缺失车辆参数被拒绝。
- GUI 端到端：`--vehicle-model=kinematic_test --wheelbase-m=0.4 --max-front-wheel-rad=0.5 --max-speed-mps=1.2` 录制 + 同算法重仿真匹配验证；状态/徽标标记未标定。

## 后果与已知限制

- 该模型仍是**未标定实验性运动学测试模型**，不含轮胎滑移、质量/转动惯量、纵向动力学、转向机构间隙/延迟、舵机非线性、噪声/延迟标定或无滑移假设验证；不得把其轨迹当作实车预测或用于声称 A12 完成。
- 默认仍为 `TestVehicleStub`；运动学模型必须显式选择并给出全部必填参数，不提供隐含实车默认值。
- `kServoShafRad` 仅在显式配置映射时生效，否则视为零转角；未配置的映射不会被猜测。
- 重仿真仍仅支持确定性同步运行与两种显式测试车辆模型；真实车辆接口/参数标定（A11/A12）保持 BLOCKED。
