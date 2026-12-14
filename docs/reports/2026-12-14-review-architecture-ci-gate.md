# 2026-12-14 问题审阅架构与 CI/Workflow Lint 加固报告

关联：[`docs/REVIEW_ARCHITECTURE.md`](../REVIEW_ARCHITECTURE.md)、[ADR-016](../adr/016-world-integration-and-transaction.md)、[`tools/review/check_review_rules.py`](../../tools/review/check_review_rules.py)、`2026-12-14-world-integration-fidelity-sprint.md`

## 1. 背景与抽象方式

审核报告（锁定 `0bbafc07`）提出了跨子系统的问题：时间因果、双世界语义、无界历史、热重载并发、乱序/NaN 指令、转向噪声量纲、时间与量化溢出、算法真值隔离、CI 工作流治理等。本轮将这些反复出现的审阅关注点抽象为 **Review Architecture**：

- 8 个审阅类别：`causality`、`world`、`memory`、`concurrency`、`control`、`numeric`、`isolation`、`ci`；
- 11 条可执行规则 `RA-001`–`RA-011`，由 `tools/review/check_review_rules.py`（仅 Python 标准库）执行；
- 沿用项目既有“允许激进做法但必须正确处理后果”的原则：源码行允许用
  `// fogre-review: allow <rule-id>: <原因>`（当前行或上一行）声明受控豁免，门禁打印 `REVIEWED`，仍需测试、Sanitizer 与人工确认；配置文件/测试锚点不允许用注释绕过；
- 无法静态证明的高阶真实性项（光学/屏幕/拍屏链路、相关噪声世界接线、实车标定、假 UI/假推理等）保留在第 `docs/REVIEW_ARCHITECTURE.md` 的人工审阅清单，不以规则数量替代真实性判断。

## 2. 规则与审核问题映射

| 规则 | 类别 | 检查目标 | 来源审核问题 |
|---|---|---|---|
| RA-001 | world | 场景 JSON 实体 kind/layer 归属、`collidable` 仅物理层、交互布尔字段、QR label | 双世界归属错误、虚实交互矩阵 |
| RA-002 | memory | `RuntimeHistoryConfig`、runtime 历史向量经 `push_bounded`、MissionEngine 保留事件上限 | Runtime/MissionEngine 历史无界 |
| RA-003 | causality | `step_physics` 事务顺序：旧指令积分→状态提交→观测/算法/命令收集 | 车辆新指令提前影响过去物理区间 |
| RA-004 | control | 非法/非有限指令拒绝、乱序旧序号丢弃、按 `SteeringKind` 选择噪声单位 | NaN/Inf 指令、指令乱序、转向噪声量纲 |
| RA-005 | numeric | SimClock 溢出检查、任务超时/停留安全差值 | 时间累乘未检查、任务超时溢出 |
| RA-006 | concurrency | DynamicAlgorithm 生命周期/热重载/`library_path` 互斥 | 异步执行与热重载并发卸载 |
| RA-007 | numeric | 量化浮点域先限幅再 `llround`、分类/检测/解码拒绝非有限值 | 量化转换边界、NaN/Inf 输出 |
| RA-008 | isolation | algorithms 与 C ABI 不访问场景/世界真值/快照/运行时历史；`on_init()` 无场景参数 | 真值/调试叠加不得进入算法输入 |
| RA-009 | ci | Actions 40 位 SHA + 版本注释、permissions/concurrency/timeout、`ci.yml` 与 `workflow-lint.yml` 接入 review gate | 供应链与工作流治理、门禁缺位 |
| RA-010 | causality | 审阅修复对应的关键不变量测试锚点存在 | 防止不变量测试被静默删除 |
| RA-011 | ci | `docs/REVIEW_ARCHITECTURE.md`、PR 模板命令、review issue 模板、文档索引 | 审阅流程与证据留存 |

## 3. CI / Workflow / 模板变更

- `.github/workflows/ci.yml` 的 `baseline` job 新增：
  - `Run review architecture gate`：`uv run --no-sync python tools/review/check_review_rules.py`
  - `Run review architecture gate self-tests`：`uv run --no-sync python tools/review/test_check_review_rules.py`
- `.github/workflows/workflow-lint.yml` 新增固定版本 `actions/setup-python` 与 `Run review architecture workflow policy`（`--category ci`），在 actionlint 之前检查工作流策略，使 workflow lint 自身也受节点/超时/权限/门禁接入约束。
- 新增 `.github/ISSUE_TEMPLATE/review_finding.md`：统一审阅问题模板（类别、规则 ID、严重程度、证据、影响、建议处理与验证计划）。
- `.github/pull_request_template.md` 增加审阅架构门禁命令与受控豁免/类别自查项。
- 新增 `docs/REVIEW_ARCHITECTURE.md` 并加入 `docs/README.md` 索引。

## 4. 验证结果

- `python tools/review/check_review_rules.py`：**PASS**（11 rules，8 categories，0 reviewed exceptions）。
- `python tools/review/check_review_rules.py --category ci`：**PASS**（RA-009、RA-011）。
- `python tools/review/check_review_rules.py --list` 与 `--json`：输出规则目录与结构化结果正常。
- `python tools/review/test_check_review_rules.py -v`：**5/5 tests OK**（坏场景/好场景、量化规则、CI 策略违规、受控豁免解析）。
- `uv run python tools/check_docs.py`、`python -m compileall -q tools`：PASS（见提交前最终执行）。
- YAML 工作流与所有 Actions locked SHA/注释由 RA-009 检查并通过。

## 5. 已知限制

- 规则是结构/模式级门禁，不能替代真实编译、Sanitizer、运行时测试、渲染验证与人工真实性审阅；RA-003/RA-004 等基于源码结构锚点，重命名或重构时需同步更新规则与 `docs/REVIEW_ARCHITECTURE.md`。
- ONNX/LiteRT 真实模型测试在缺乏运行库/模型时仍按 ADR 设计标记 `Skipped`；该缺口需在具备运行库的 CI runner 或自托管环境中补充，不能由静态规则掩盖。
- 光学/拍屏链路、相关噪声世界接线、图形工作台与实车标定仍需按人工审阅清单推进。
