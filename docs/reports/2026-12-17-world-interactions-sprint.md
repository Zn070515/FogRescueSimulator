# 2026-12-17 世界交互补齐冲刺验证报告（实体-实体重叠事件与实体避让）

关联：[ADR-049](../adr/049-world-interactions-sprint.md)、[ADR-025](../adr/025-entity-paths-and-collision-events.md)、[ADR-039](../adr/039-experimental-entity-behaviors.md)

## 1. 完成内容

| 编号 | 状态 | 实现与测试证据 |
|---|---|---|
| W1 实体足迹重叠几何 | PASS | `geometry.hpp/cpp` 新增 `entity_vs_entity_xy`：定向矩形 SAT、圆-圆、圆-盒、垂直跨度重叠、切触不算重叠、非有限输入安全返回；`core.collision` 几何断言覆盖 0.2 m 盒重叠、旋转盒、圆柱/圆-盒/盒内圆与垂直分离 |
| W2 实体-实体重叠事件 | PASS | `CollisionConfig.detect_entity_pairs` + `EntityPairCollisionEvent`；`CollisionDetector::update_entity_pairs` 同层可碰撞实体对沿触发、静态对排除、物理/虚拟交互分类、reset/禁用；Runtime 有界历史/回调/计数；Workbench `entity_pair_collision` 日志、遥测与状态导出、Manifest `collisions.entity_pairs_enabled`；`fogrescue_resim` 重建并归一化对比；CLI `--entity-collisions=on|off`；`core.collision` 143 项检查通过 |
| W3 实体避让行为 `avoid_entities` | PASS | `EntityBehaviorMode::kAvoidEntities`、`avoid_distance_m`/`avoid_entity_ids`，JSON v1 严格解析与校验，`EntityDynamicsEngine` 离散步避让暂停/冷却恢复，示例 `config/behaviors/exp_crossing_avoidance.json`；Manifest/重仿真重建（行为重仿真测试包含 `avoid_entities` 实体）；`core.entity_dynamics` 169 项检查、`core.resimulation` 2040 项检查通过 |
| 文档 | PASS | README、`docs/DEVELOPER_PREVIEW.md`、ADR-049、`docs/README.md`、`docs/adr/README.md` 更新；基线 `docs/01–09` 与 `MANIFEST.json` 未改动 |

## 2. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug 全量构建 + CTest | PASS | 50/50 passed |
| Windows MSVC Release 全量构建 + CTest | PASS | 50/50 passed |
| `core.collision` / `core.entity_dynamics` / `core.resimulation` | PASS | 143 / 169 / 2040 项检查通过 |
| 图形工作台构建与自动冒烟（`fogrescue_workbench_gui`） | PASS | 编译链接通过；`exp_intersection_signs` + `exp_crossing_avoidance.json` + `--collisions=on --entity-collisions=on --auto-steps=80` 运行 rc=0，状态导出 `collision_events_recorded=1`、`entity_pair_collision_events_recorded=0`（该步数内无实体对重叠） |
| C++ 安全 lint / clang-format | PASS | `tools/lint_cpp.py` 通过 |
| 文档 / 基线 / 审阅规则门禁 | PASS | `check_docs.py`、`verify_baseline.py`（15/15）、`check_review_rules.py` 与自测通过 |
| WSL Sanitizer / TSan / Release+UBSan / gcov 覆盖率 / clang-tidy / LoongArch | NOT RUN | 本轮未执行，由 CI 复验 |
| A11 实车闭环 / A12 真实性标定 | BLOCKED | 未标定状态不变 |

## 3. 复现命令（仓库根目录）

```powershell
cmake --build --preset windows-msvc-debug
ctest --preset windows-msvc-debug --output-on-failure
cmake --build --preset windows-msvc-release
ctest --preset windows-msvc-release --output-on-failure
cmake --build build/render-poc --target fogrescue_workbench_gui
uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
uv run --no-sync python tools/review/check_review_rules.py
uv run --no-sync python tools/review/test_check_review_rules.py -v
```

## 4. 已知限制

- 实体-实体事件仅记录几何重叠，不提供物理碰撞响应（推挤/阻挡/动量变化）或官方判罚；车辆-实体碰撞包围圆与实体-实体定向盒/圆足迹精度模型不同，参数均未标定。
- `avoid_entities` 仅按显式目标列表与当前步参考位姿做离散暂停/冷却恢复，不含完整行为机、意图规划、路径重规划或对称避让协商；yield/avoid 距离为参考点平面距离。
- 既有未完成项（定位融合、标定、H.264/H.265 完整编码、帧存储分段、异步/非确定性状态重建、官方协议/HIL、A11/A12）保持原状态。
