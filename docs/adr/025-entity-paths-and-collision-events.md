# ADR-025: 动态实体路径行为、碰撞交互事件与任务碰撞规则

- **日期**：2026-12-15
- **状态**：Accepted（实验/未标定模型）
- **关联**：`docs/03_WORLD.md`、`docs/04_TIME_AND_FIDELITY.md`、[ADR-022](022-active-algorithm-and-world-sensor-slice.md)、[ADR-024](024-offboard-localization-chain.md)

## 背景

ADR-022 引入了 `WorldState` 实体运行时状态与常速度脚本运动，但审核指出的剩余缺口包括：动态虚拟行人/任务实体行为、物理与虚拟碰撞语义、以及任务规则中“碰撞”事件条件。`docs/03_WORLD.md` 要求：虚拟行人通常只产生虚拟任务交互、不阻挡实体车；实体圆柱参与碰撞与测距；任务规则支持进入区域、离开、停留、碰撞、超时并仅记录实验事件与客观指标；正式评分/罚时等待规则确认，不得硬编码为官方事实。

## 决策

### 1. 实体路径行为（`EntityPathSpec`）

- `EntityDynamicsConfig` 新增 `paths`：
  - `entity_id`、`waypoints`（至少 2 个有限三维路点）、`speed_mps`（有限且 >0）、`mode`；
  - `EntityPathMode::kLoop`：沿路点折线前进并连续回到第一个路点（闭合路径）；
  - `EntityPathMode::kPingPong`：沿折线往返，到达末端后反向；
  - 按路径累计距离确定性求位置与行进方向 yaw（单测覆盖闭合段、往返反向与 yaw 归一化）；`reset(start_ns)` 仅重置时间基准，复位后轨迹可复现。
- 配置校验：拒绝少于 2 个路点、非有限路点、非正速度、总长度为 0、重复 `entity_id` 路径、同一实体同时配置常速度 `motion` 与 `path`；这些行为均为脚本化实验模型，不是真实行人行为模型。

### 2. 碰撞/交互事件（`CollisionDetector`）

- 新增 `include/fogrescue/core/collision.hpp`：
  - `EntityCollisionEvent`：时间、实体 id/layer/kind、`InteractionKind`（`kPhysical` / `kVirtualTask`）、穿透深度、车辆与实体位置；
  - `CollisionConfig`：`enabled`、`vehicle_radius_m`（默认 0.15 m，未标定实验包络）；校验半径有限为正；
  - `CollisionDetector`：对场景中 `physical_collision()` 的物理实体与 `virtual_task_collision()` 的虚拟实体使用包围圆近似；消费运行时实体状态（缺失时回退静态位置，`active=false` 忽略），在重叠开始沿触发一次事件，离开后再次进入可再次触发；虚拟实体只产生 `kVirtualTask` 事件，不阻挡车辆、不产生物理响应；非 `collidable` 实体（如虚拟道路/标牌）不参与。
- Runtime 集成：
  - `RuntimeConfig` 新增可选 `collisions`；每步在车辆位姿与实体下一状态确定后、世界状态提交前检测碰撞，检测结果作为本步客观事件传入 `MissionEngine::update`，再原子提交世界状态；
  - 事件通过有界历史（`RuntimeHistoryConfig::max_collision_events`，默认 2048，经 `push_bounded`）、单调总数 `collision_event_count()`/`collision_events()` 与 `RuntimeEventCallbacks::on_collision` 暴露；`reset()` 清空事件与边沿状态；
  - 碰撞事件不改变权威车辆位姿/实体运动（没有物理反弹或速度响应，等待真实车辆/规则参数）。

### 3. 任务碰撞规则（`MissionRuleType::kCollision`）

- `MissionRule`/`MissionEvent` 新增 `target_entity_id`；JSON schema v1 规则允许/要求 `"type": "collision"` + `"target_entity_id"`，`load_mission_from_json(..., &scene)` 与 `MissionEngine` 构造时校验目标实体存在；非 collision 规则携带 `target_entity_id` 或 collision 规则携带 `duration_ns`/`zone_entity_id` 会被拒绝。
- `MissionEngine::update(now_ns, pose, collisions = {})` 保留旧调用兼容；collision 规则仅在收到匹配目标的客观碰撞事件时发出 `MissionEvent`（含 `target_entity_id`，受 `repeat` 与非重复完成语义约束），事件继续计入 `VirtualState.mission_events_recorded`（按既有有界保留与总数统计）。
- 示例任务配置 `config/missions/demo_fog_rescue_experimental.json` 增加 `collision_pedestrian_1`（`target_entity_id: pedestrian_1`，experimental_not_official，无正式罚时/计分）。

### 4. Workbench 与可观测性

- `WorkbenchController` 订阅 `on_collision`，把碰撞事件写入实验日志 kind `collision`（包含 layer/kind/interaction/penetration/位置/`uncalibrated=true`），`mission_event` 日志增加 `target_entity_id` 与 `collision` 类型；实验 metadata `run_config.collisions` 记录启用状态、实验半径与 `calibrated=false`；遥测增加 `collision_events_recorded`。
- Workbench CLI 新增 `--collisions=on|off`，状态 JSON 导出 `collision_events_recorded`、`collisions_calibrated=false` 与 `latest_collision`；遥测面板显示碰撞计数并标记未标定包络；时间线摘要支持 `collision` 事件。
- `verify_workbench_gui.py` 校验状态 JSON 包含碰撞计数、未标定标记与 `latest_collision` 字段。

### 5. 测试

- `core.entity_dynamics`：闭合路径与往返路径位置/yaw、yaw 跨折返反向、路径配置校验（少点、非有限、零速、零长度、重复、与 motion 冲突）。
- `core.collision`：物理与虚拟任务交互区分/边沿触发/离开重入/非碰撞实体忽略/inactive 跳过/快照重载/禁用/无效半径；Runtime 物理移动目标进入包络与虚拟行人即时接触、回调、有界历史/计数、Reset 清理与重建、权威车辆位姿不被碰撞修改、碰撞任务规则发出事件；Workbench 日志与遥测记录。
- `core.mission`：collision 规则解析/场景实体校验/非法字段拒绝、示例配置更新为 5 条规则、collision 事件只匹配目标且非重复只触发一次。

## 后果与限制

- 动态实体具备可复现的路径脚本行为，任务引擎可消费“碰撞”实验事件，GUI/实验日志可追溯客观接触事件与来源实体，同时保持虚拟任务交互与物理碰撞语义分离。
- 当前仍为实验/未标定近似：车辆与实体用包围圆、车辆半径/实体尺寸非实测；没有物理碰撞响应、行人行为机/避让、实体-实体碰撞、任务实体状态机或虚实坐标同步；无官方判罚/计分语义；碰撞规则/事件不改变 A11/A12 的 BLOCKED/未标定结论。
