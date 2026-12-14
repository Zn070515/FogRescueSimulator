# ADR-002: 公开仓库脱敏与基线重建

- **日期**：2026-12-14
- **状态**：Accepted
- **关联**：`AGENTS.md`（不向公开仓库上传内部原始资料与个人信息）；`docs/adr/000-baseline.md`；`docs/adr/001-python-and-linux-dev.md`

## 背景

仓库已作为公开 GitHub 仓库发布。原始 kickoff R1 包包含团队内部会议原文、聊天截图、演示视频与关键帧，以及需求文档中的队员姓名；这些内容不应出现在公开仓库。用户确认 kickoff 文件可以删改，敏感信息可以隐去。

## 决策

1. **内部原始资料整体排除**：`.gitignore` 使用 `/references/` 忽略本地 `references/` 全部内容（会议原文、聊天截图、视频、关键帧及说明）；本地保留供内部使用，公开仓库不包含任何一份。
2. **需求文档脱敏**：
   - `docs/05_INTEGRATION.md`、`docs/09_OPEN_QUESTIONS.md` 中的队员姓名改为角色称谓（「队内运控/软件负责人」）。
   - `docs/05_INTEGRATION.md` 中指向 `references/private` 的路径引用改为「内部编码规范，不随公开仓库分发」。
   - `docs/02_EVIDENCE.md` 标注视频原始文件为内部资料、不随公开仓库分发，仅保留公开演示链接与证据结论。
   - `.clang-format`、`.gitignore` 注释去除内部文件路径。
3. **删除内部存档**：删除 `docs/baseline/kickoff-r1-README.md`（原 kickoff README 的公开仓库说明已由根 `README.md`、`docs/README.md` 取代，且其内容描述内部资料布局）。
4. **重建公开基线清单**：`MANIFEST.json` 重新生成为公开脱敏基线，仅列出 15 个公开基线文件（`AGENTS.md`、`docs/01_SCOPE.md`–`09_OPEN_QUESTIONS.md`、`spec/README.md` 及 4 个样例 JSON）的 `bytes` 与 `sha256`；`tools/verify_baseline.py` 移除路径重命名映射与 `references/` 跳过逻辑，直接校验清单内全部文件。
5. **清理公开历史**：仓库刚创建且仅有一个初始提交，采用 amend 改写初始提交并 `git push --force-with-lease`，使脱敏前的姓名不出现在公开 GitHub 提交历史中。

## 理由

- 满足 `AGENTS.md` 对公开仓库的边界要求，同时保留需求基线、ADR 与验证记录的完整性。
- 公开基线清单与公开仓库文件一一对应，任何克隆都能通过 `verify_baseline.py` 得到 15/15 通过的结果。

## 后果

- 公开仓库基线文档哈希与本地原始 kickoff 包不再一致；内部原件仅保留在本地被忽略的 `references/` 与内部存档中。
- `docs/baseline/` 目录不再存在，根 README 与 docs 索引已同步更新。
- 仅改写本仓库的初始提交（无其他协作者提交受影响）。

## 验证记录

| 验证项 | 命令 | 结果 |
|---|---|---|
| 公开基线校验 | `uv run python tools/verify_baseline.py` | PASS，15 个文件，0 failed |
| 敏感信息扫描 | `git grep` 检查姓名、学号/邮箱、本机用户名路径、`references/` | 无命中（仅保留脱敏说明文字） |
| 公开克隆验证 | `git clone --depth 1 <public-url>` 后运行 `python tools/verify_baseline.py` | PASS，15 个文件，0 failed |
| 远端树检查 | `git ls-tree -r origin/main` | 不含 `references/`、`.venv/`、`build/`，不含 `docs/baseline/` |
