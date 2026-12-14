# src/

规划模块（见 `docs/07_STACK_AND_ADR.md`）：

- `core/`（`fogrescue_core`）：W1 已实现仿真时钟（`time`）、事件调度（`event_scheduler`）、延迟队列（`delay_queue`）、命名随机流与高斯指令扰动（`random`）、OU/共享源相关噪声（`ou_noise`）、指令扰动溯源通道（`command_channel`）、世界快照与会话复位（`world` / `session`）；W2 已新增针孔相机投影（`camera`）与不可变观察帧/调试隔离（`observation`）；场景加载、完整双世界实体、渲染适配与算法运行时尚未实现。
- 后续按依赖逐步加入：`world/`、`mission/`、`vehicle_interface/`、`observation/`、`renderer/`、`runtime/`、`workbench/`、`cli/`。

约束：`sim_core` 不依赖 GPU、UI、推理后端；渲染与算法不得直接推进或修改世界状态。
