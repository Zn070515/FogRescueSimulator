# src/

规划模块（见 `docs/07_STACK_AND_ADR.md`）：

- `core/`（`fogrescue_core`）：W1 已实现仿真时钟（`time`）、事件调度（`event_scheduler`）、延迟队列（`delay_queue`）、命名随机流与高斯指令扰动（`random`）、OU/共享源相关噪声（`ou_noise`）、指令扰动溯源通道（`command_channel`）、世界快照与会话复位（`world` / `session`）；W2/W3 已新增版本化场景 JSON 加载（`scene`）、针孔相机投影（`camera`）、不可变观察帧/调试隔离（`observation`）、观察帧延迟/抖动交付管线（`observation_pipeline`）与运行时闭环（`runtime`：`IAlgorithm` 生命周期、观测→算法→指令扰动→生效指令、reset/generation/异常隔离）；真实视觉算法/C ABI/模型推理、完整雾效/拍屏模型与车辆模型尚未实现。
- `algorithms/`（`FogRescue::Algorithms`）：演示级真实像素算法 `DemoVisionAlgorithm`（仅消费 `Frame` 像素：道路中心与红色实体检测、实验性未标定增益；用于闭环验证，不是正式比赛视觉算法）。
- 后续按依赖逐步加入：`world/`、`mission/`、`vehicle_interface/`、`observation/`、`renderer/`、`runtime/`、`workbench/`、`cli/`。

约束：`sim_core` 不依赖 GPU、UI、推理后端；渲染与算法不得直接推进或修改世界状态。
