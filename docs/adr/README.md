# 架构决策记录（ADR）

规则（同时遵循 `AGENTS.md` 与 `docs/07_STACK_AND_ADR.md`）：

- **只追加**：已接受的 ADR 不改写结论；被推翻时在新 ADR 中写明取代关系，并把旧 ADR 标题标注「（已被 ADR-NNN 取代）」。
- **命名**：`NNN-short-title.md`，从 `000` 连续编号。
- **状态**：`Proposed` / `Accepted` / `Superseded by ADR-NNN` / `Rejected`。
- **内容要求**：背景、决策、理由、替代方案、后果；涉及技术选型的 ADR 必须附验证命令、实测数据与已知不足，不得捏造 PoC 结果。
- 每条 ADR 头部包含日期、状态与关联需求 / 文档。

## 索引

| 编号 | 标题 | 状态 | 日期 | 摘要 |
|---|---|---|---|---|
| [000](000-baseline.md) | 工程基线与本机工具链 | Accepted | 2026-12-14 | 仓库规范化、本机开发链探测、W0 构建骨架与依赖待决项 |
| [001](001-python-and-linux-dev.md) | Python 工具链与 Linux（WSL）构建基线 | Accepted | 2026-12-14 | 根目录 uv `.venv`；Linux 预设与 `tools/build-wsl.ps1`（Ubuntu-24.04 / GCC 13.3） |
| [002](002-public-release-sanitization.md) | 公开仓库脱敏与基线重建 | Accepted | 2026-12-14 | 删除内部资料与存档、姓名改角色，MANIFEST 重建为 15 个公开文件，清理初始提交历史 |
| [003](003-render-poc-raylib.md) | 渲染选型 PoC（raylib/OpenGL）与 W2 初始渲染路径 | Accepted | 2026-12-14 | raylib 5.5 隐藏窗口离屏渲染 PoC：多视角/读回/QR 真实解码/投影误差/窗口无关性；仅 W2 初始渲染路径 |
| [004](004-scene-json-and-nlohmann.md) | 版本化场景 JSON 与 vendored nlohmann/json 3.11.3 | Accepted | 2026-12-14 | 场景 schema v1 严格校验、SceneDefinition 绑定世界快照、示例场景、渲染 PoC 消费场景并构造观察帧 |
