# 2026-12-15 动态实体路径行为与碰撞交互事件验证报告

关联：[ADR-025](../adr/025-entity-paths-and-collision-events.md)、`docs/03_WORLD.md`、`docs/08_DELIVERY_AND_TESTS.md`

## 1. 完成内容

| 能力 | 状态 | 证据 |
|---|---|---|
| 实体路径行为 | PASS | `EntityPathSpec` 支持闭合路径 `kLoop` 与往返 `kPingPong`，按路点累计长度确定性求位置与行进方向 yaw；配置校验拒绝非法输入 |
| 物理/虚拟碰撞语义 | PASS | `CollisionDetector` 仅对 `physical_collision()` 物理实体和 `virtual_task_collision()` 虚拟实体产生边沿触发事件，区分 `kPhysical`/`kVirtualTask`，虚拟交互不阻挡车辆，无物理响应 |
| Runtime 事务集成 | PASS | 车辆/实体下一状态确定后、提交前检测碰撞；事件进入碰撞规则、有界历史与 `on_collision` 回调；`reset` 清空；权威车辆位姿不被修改 |
| 任务碰撞规则 | PASS | `MissionRuleType::kCollision` 与 `target_entity_id`，JSON schema 校验目标实体，`MissionEngine::update(..., collisions)` 仅在匹配目标事件时发出实验事件并计入 `mission_events_recorded` |
| Workbench 日志/状态 | PASS | `collision` 实验事件（含未标定标记与位置/穿透）、`mission_event` 增加 collision 类型与 target、实验 metadata `run_config.collisions`、遥测/状态 JSON 计数与 `latest_collision`、CLI `--collisions=on|off` |
| 测试 | PASS | `core.collision` 新增；`core.entity_dynamics` 路径/校验扩展；`core.mission` 碰撞规则解析/校验/触发扩展；Workbench 日志验证 |

## 2. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows 默认构建与 CTest | PASS | `pwsh -NoProfile -File tools/build.ps1`：36/36 tests passed（新增 `core.collision`） |
| Windows render-poc GUI 构建 | PASS | `cmake --build build/render-poc --target fogrescue_workbench_gui test_workbench_logic` 成功 |
| GUI 自动验证（传感器 + 定位 + 碰撞契约） | PASS | `--sensors=on --localization=on --collisions=on --entity-velocity=pedestrian_1=0.05,0.0` + `verify_workbench_gui.py --expect-sensors --expect-localization`：全部 PASS（状态含 `collision_events_recorded=0`、`collisions_calibrated=false`、`latest_collision=null`） |
| WSL Linux GCC ASan+UBSan | PASS | `build-wsl.ps1 -Preset linux-gcc-sanitize`：36 项中 32 passed、4 skipped（Linux 无模型运行库），无 sanitizer 报告 |
| WSL Coverage 三重门禁 | PASS | lines 4415/4935 (89.46%)、functions 513/548 (93.61%)、单文件 ≥70% 门禁 PASS |
| C++ lint / clang-format | PASS | `uv run python tools/lint_cpp.py`：133 files，1 reviewed aggressive construct，格式化 PASS |
| 审阅架构门禁 / 自测 | PASS | 14 条规则（含新增路径/碰撞测试锚点）PASS；规则自测 10 tests OK、覆盖率门禁自测 6 tests OK |
| 文档门禁 / 基线 / Python 语法 | PASS | `check_docs.py`（85 markdown files）、`verify_baseline.py`（15 files, 0 failed）、`compileall -q tools` |
| Workflow lint | PASS | 本地 actionlint v1.7.7 0 findings（shellcheck 联动在 CI 中执行） |
| GitHub Actions 远端运行 | NOT RUN | 未等待远端 Actions 结果 |

## 3. 复现命令（仓库根目录）

```powershell
pwsh -NoProfile -File tools/build.ps1
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-coverage
# WSL 内覆盖率门禁（同 ci.yml 参数，见 2026-12-15-ci-test-workflow-hardening.md）

cmake --build build/render-poc --target fogrescue_workbench_gui test_workbench_logic
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/collision_verify "ES1-142-B-P4=build/render_poc/verify_final/qr.png" --auto-steps=160 --sensors=on --localization=on --collisions=on --entity-velocity=pedestrian_1=0.05,0.0 --screenshot=build/collision_verify/workbench.png --hidden
uv run --extra poc python tools/poc/verify_workbench_gui.py build/collision_verify --screenshot build/collision_verify/workbench.png --expect-sensors --expect-localization

uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
uv run --no-sync python tools/review/check_review_rules.py
uv run --no-sync python tools/review/test_check_review_rules.py -v
```

## 4. 已知限制

- 车辆/实体碰撞采用包围圆与可配置实验半径，非实测车辆几何；仅检测重叠开始并记录客观事件，不施加物理速度/位姿响应，不处理实体-实体碰撞。
- 路径行为是脚本化确定性模型，不是行人行为机、避让逻辑或任务实体状态机；虚拟实体仍无场外-桌面虚实坐标同步。
- 碰撞规则与示例规则均为实验/未官方规则，不含正式计分/罚时；`A11/A12` 仍保持 BLOCKED/未标定。
