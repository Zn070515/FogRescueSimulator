# src/

规划模块（见 `docs/07_STACK_AND_ADR.md`）：

- `core/`（`sim_core`）：时钟、世界状态、事件、命名随机流 —— 当前仅有 `version` 占位与构建链 smoke test。
- 后续按依赖逐步加入：`world/`、`mission/`、`vehicle_interface/`、`observation/`、`renderer/`、`runtime/`、`workbench/`、`cli/`。

约束：`sim_core` 不依赖 GPU、UI、推理后端；渲染与算法不得直接推进或修改世界状态。
