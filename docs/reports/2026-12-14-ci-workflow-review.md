# 2026-12-14 CI / Workflow / Lint 对照审查与加固报告

参考对象：成熟项目 ArtFlow（`Zn070515/ArtFlow`）的 `.github/workflows/gates.yml`、`workflow-lint.yml`、`security.yml`、`dependabot.yml`、`scripts/check_docs.ps1` 与 `pyproject.toml` 质量门禁。

## 1. 对照发现的差距

| 项 | ArtFlow 实践 | 本仓库此前状态 | 处理 |
|---|---|---|---|
| Actions 供应链 | 所有 `uses:` 锁定完整 commit SHA + 版本注释 | 使用可变 tag（`@v4`/`@v5`/`@v1`） | 全部改为锁定 SHA（checkout v5.0.0、setup-python v7.1.0、setup-uv v10.4.0、msvc-dev-cmd v1、CodeQL v4.39.5） |
| 任务健壮性 | 每个 job 设置 `timeout-minutes`；统一权限最小化 | 无超时 | 全部 job 增加超时；保持 `contents: read` 与 CodeQL 所需权限最小化 |
| 并发与复用 | concurrency 组带 workflow 名；gates 支持 `workflow_call` | 无 workflow 名；不可复用 | concurrency 组加入 `github.workflow`；`ci.yml` 增加 `workflow_call` |
| Workflow 静态检查 | 独立 `workflow-lint.yml` 固定 actionlint v1.7.7 | 无 | 新增 `workflow-lint.yml` |
| 安全分析 | CodeQL + SARIF 评估门禁（inline suppression/文件白名单）；Gitleaks 固定二进制 SHA-256 扫描 | 无 | 新增 `security.yml`：CodeQL C/C++ 手动构建 + SARIF 门禁；Gitleaks 8.30.1 工作树扫描与 `.gitleaks.toml` |
| 文档门禁 | `scripts/check_docs.ps1` 校验链接缺失/逃逸/陈旧内容 | 仅本地临时链接检查 | 新增 `tools/check_docs.py`（必需文件、相对链接不逃逸/不缺失、禁个人主目录路径与陈旧标记），接入 CI `baseline` job |
| Python 环境可复现 | `uv sync --locked` + 固定 setup-uv | `pip install uv` 未固定、未使用锁文件同步 | 改用固定 `astral-sh/setup-uv@...`，`uv sync --locked` 后 `uv run --no-sync` |
| 依赖更新 | Dependabot 多项生态周更新 | 仅 github-actions 月更新 | 改为每周，并增加 `uv` 生态更新 |

## 2. 保留的本仓库专属门禁

- Windows MSVC Debug 与 Linux GCC Debug 均在 `FOGRE_WARNINGS_AS_ERRORS=ON` 下构建测试；
- `linux-gcc-sanitize`：ASan + UBSan + LeakSanitizer 与 `halt_on_error=1`；
- `tools/lint_cpp.py`：允许激进底层写法但要求 `// fogre-lint: handled <rule>: <原因>` 显式处理说明，附 clang-format 22.1.8 检查；
- 公开基线 `MANIFEST.json` 校验（`uv run --no-sync python tools/verify_baseline.py`）。

## 3. 验证

- 本地：`uv run python tools/check_docs.py` → PASS（43 个 Markdown 文件，15 个必需文件齐全）；`uv run python tools/lint_cpp.py` → PASS（69 个 C/C++ 文件）。
- 所有工作流与 `dependabot.yml` 通过 PyYAML 解析校验。
- 本地环境无法访问 Go module proxy，`actionlint` 未能在本机执行；将在 GitHub Actions 中首次运行验证；CodeQL/Gitleaks 同样需远端 CI 首次运行确认。

## 4. 后续可选改进

- 为 Python 可选依赖引入 `pip-audit` 依赖漏洞扫描（当前 C++ 依赖为 vendored 并固定 SHA-256；Python 依赖仅 PoC 可选组）。
- 发布/版本流程尚未建立；如后续发布共享库，可参考 ArtFlow 的 tag 驱动 publish 与 `release-readiness.yml` 手动预演模式。
