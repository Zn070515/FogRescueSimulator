# ADR-026: 雾区衰减的距离传感器观测模型（ToF/雷达实验切片）

- **日期**：2026-12-15
- **状态**：Accepted（实验/未标定模型）
- **关联**：`docs/03_WORLD.md`、`docs/04_TIME_AND_FIDELITY.md`、[ADR-017](017-formal-renderer-observation-chain.md)、[ADR-022](022-active-algorithm-and-world-sensor-slice.md)

## 背景

现有 `SensorSuite` 的 ToF/雷达测距使用射线-包围圆求交，消费 `sensor_visible()` 与运行时实体状态，但完全忽略雾区几何：即使在雾区内部或隔雾观察目标，距离回波概率与量程也不受影响。`docs/03_WORLD.md` 要求“雾区的观测、雷达、真实障碍映射”，`docs/04_TIME_AND_FIDELITY.md` 要求雷达/ToF 考虑几何视场、量程、遮挡与测量误差，同时明确当前缺少真实设备/雾实测数据，只能做能力边界清晰的实验模型。

## 决策

### 1. 几何雾光程通用接口

- `core/fog.hpp` 新增 `fog_zone_path_length(origin_m, target_m, scene)`：返回线段穿过所有 `kFogZone` 旋转盒（局部坐标系使用每个雾区的 `yaw_rad`）的几何路径总长度，不施加密度、遮挡阈值或 `max_path_m` 限制；非有限端点抛 `std::invalid_argument`。
- 渲染光学继续使用既有 `compute_fog_attenuation`（包含密度、`max_path_m`、区域覆盖密度与遮挡判定）；新接口供传感器等其它观测链路复用同一雾区几何，避免重复的盒体求交实现。

### 2. 距离传感器雾衰减

- 新增 `RangeFogConfig { bool enabled; double extinction_per_m; }` 并挂在 `SensorSuiteConfig::range_fog`，所有字段为未标定工程假设；负值/非有限 extinction 在构造时拒绝。
- 对每条 ToF/雷达射线：
  1. 保持既有射线-包围圆最近命中与最大量程筛选；
  2. 若启用且 `extinction_per_m > 0`，在传感器安装高度平面上计算传感器原点至命中点的雾区路径 `fog_path`；
  3. 回波透过率 `transmittance = exp(-extinction_per_m * fog_path)`；使用该距离传感器命名随机流做一次回波检测判定（`u >= transmittance` 时丢弃该射线检测），与已有 `dropout_probability` 独立叠加；
  4. `transmittance == 1`（无雾路径或 extinction=0）时不消耗额外随机数，保持既有关闭雾衰减时的确定性序列不变。
- 该模型不修改最大量程、不改变距离/方位噪声幅值、不引入实体身份或真值标签；输出仍只有 range/bearing。

### 3. Workbench 接入

- CLI 新增 `--range-fog=<extinction_per_m>`（如 `--sensors=on --range-fog=0.5`）：非负浮点，正值启用实验雾衰减；未启用 `--sensors=on` 时传入正值报错。
- 状态 JSON `sensors` 增加 `range_fog_enabled` 与 `range_fog_extinction_per_m`；`verify_workbench_gui.py` 新增 `--expect-range-fog <value>` 校验启用与数值。
- 遥测/实验日志继续通过既有的距离采样检测列表反映衰减结果；不新增可伪造的真值字段。

### 4. 测试

- `core.fog`：`fog_zone_path_length` 对空场景返回 0、多雾区累加、非有限端点拒绝。
- `core.sensors`：关闭雾配置时保持原检测；高 extinction 下射线检测被雾区完全衰减；构造 50% 透过率配置并以 400 个确定种子统计回波比例在 0.40–0.60；非法负 extinction 拒绝。
- GUI 自动验证：`--sensors=on --range-fog=0.5` + `verify_workbench_gui.py --expect-sensors --expect-range-fog 0.5`。

## 后果与限制

- ToF/雷达观测首次与雾区几何/路径长度因果关联；同一雾区定义同时驱动渲染光学与距离回波衰减，且可通过配置关闭以保留既有实验基线。
- 当前仍是未标定实验模型：`extinction_per_m` 为工程假设，不区分雷达/ToF 波长、不建模反射率/多径/雨滴散射、不修改距离噪声与量程、无实测雾浓度标定；A12 仍保持 BLOCKED/未标定。
- 射线仍使用 XY 包围圆近似与平面高度采样，不处理三维遮挡边缘、雾区重叠的物理密度非线性；`fog_zone_path_length` 只做几何路径累加。
- 正式官方雾区协议与真实传感器响应参数待规则/实测数据确认。
