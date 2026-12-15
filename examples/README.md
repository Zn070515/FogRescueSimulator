# C SDK 示例算法

本目录包含面向实验性 C ABI v2/v3 的最小无依赖 C 示例，默认由 CMake 构建为共享库（可用 `-DFOGRE_BUILD_EXAMPLES=OFF` 关闭）：

- `algorithms/cv_road_centering.c`：传统 CV 道路质心转向 + 传感器限速示例（ABI v2）。
- `algorithms/sensor_fusion_speed_guard.c`：IMU/编码器/距离传感器融合限速示例（ABI v2，不要求相机帧）。
- `algorithms/multirate_task_controller.c`：ABI v3 多速率任务示例（OBSERVATION/DECISION/CONTROL/EMERGENCY 位掩码；决策设目标、控制带 IMU 阻尼、紧急停车；占位参数未标定）。

所有阈值、增益与限速均为未标定的接口演示占位参数，不是官方规则或实车参数。构建、通过工作台加载与打包方式见 [`../docs/DEVELOPER_PREVIEW.md`](../docs/DEVELOPER_PREVIEW.md) 与 [`../docs/PLUGIN_CONTRACT.md`](../docs/PLUGIN_CONTRACT.md)。
