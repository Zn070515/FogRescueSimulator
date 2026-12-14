# 2026-12-14 测试体系与 CI / Workflow Lint 加强验证报告

关联：`docs/REVIEW_ARCHITECTURE.md`、`docs/08_DELIVERY_AND_TESTS.md`、`.github/workflows/ci.yml`、`.github/workflows/workflow-lint.yml`、`.github/workflows/security.yml`

## 1. 本轮加强内容

| 类别 | 变更 | 说明 |
|---|---|---|
| 测试稳定性修复 | `tests/test_runtime_async.cpp` | 修复异步暂停隔离测试的竞争条件：先提交帧并等待 worker `started`，再暂停、释放 worker、等待 completed，验证暂停期间结果不写入；恢复后下一步才应用结果。覆盖构建（gcov instrumentation）下暴露出的真实竞态 |
| CTest 配置 | `tests/CMakeLists.txt` | 所有测试设置统一超时（默认 60s，ONNX/LiteRT/动态插件测试 120s）与标签（`core`/`unit`/`model`/`integration`/`plugin`/`smoke`/`c-abi`），CI 可区分层次并避免单测挂死 |
| 覆盖率门禁 | `CMakePresets.json`、`tools/check_coverage.py`、`.github/workflows/ci.yml` | 新增 `linux-gcc-coverage` preset（`--coverage`）与纯标准库 gcov JSON 解析工具；CI coverage job 运行全部 CTest 后按 `src/` 行覆盖率 ≥ 80% 门禁（排除需外部 ONNX Runtime/LiteRT 运行库的 4 个文件并在输出中列出） |
| Release 构建测试 | `.github/workflows/ci.yml` | 新增 `build-linux-release` job，验证 NDEBUG/优化配置下的构建与全部 CTest |
| CTest 失败可见性 | `.github/workflows/ci.yml` | 所有 `ctest --preset` 命令统一使用 `--output-on-failure --no-tests=error`，防止失败输出缺失或空测试集静默通过 |
| Workflow 安全加固 | 三个 workflow 文件 | 所有 `actions/checkout` 设置 `persist-credentials: false`；`workflow-lint.yml` runner 固定 `ubuntu-24.04` 并安装 shellcheck，actionlint 启用 `-shellcheck=shellcheck` |
| 审阅规则扩展 | `tools/review/check_review_rules.py`、自测 | 新增 `RA-012`（checkout 凭据、禁止 write-all/非 security-events 写权限、固定 ubuntu-24.04、禁止 run 块直接插值不可信表达式）与 `RA-013`（CI 需包含 Windows Debug、Linux Debug/Release/Sanitizer/Coverage、覆盖率阈值与 workflow-lint shellcheck/actionlint 门禁、ctest 参数要求）；规则总数 11 → 13 |
| 规则自测 | `tools/review/test_check_review_rules.py` | 新增 RA-012 违规/合规用例与 RA-013 违规用例（8 个 unittest 全部通过） |
| 文档门禁加强 | `tools/check_docs.py` | 校验 ADR 首标题 `# ADR`、`**日期**`/`**状态**` 元数据、ADR 与报告均在 `docs/README.md` 索引中链接 |
| 文档/模板同步 | `docs/REVIEW_ARCHITECTURE.md`、`README.md`、`.github/pull_request_template.md`、`tools/build-wsl.ps1` | 更新规则目录、CI 说明、PR 验证记录行，并提供 `linux-gcc-coverage` 预设支持 |

## 2. 验收结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug 构建与 CTest | PASS | `pwsh -NoProfile -File tools/build.ps1`：30/30 tests passed；Label Time Summary 显示 `c-abi/core/integration/model/plugin/smoke/unit` 标签正常 |
| WSL Linux GCC Sanitizer | PASS（4 项因缺少 Linux 模型运行库 Skipped） | `pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize`：26 passed，4 skipped；`core.runtime_async` 修复后稳定通过 |
| Linux GCC Coverage 构建与测试 | PASS | `cmake --preset linux-gcc-coverage && cmake --build --preset linux-gcc-coverage && ctest --preset linux-gcc-coverage --output-on-failure --no-tests=error`：26 passed，4 skipped；`test_runtime_async` 竞争修复后稳定通过 |
| 覆盖率门禁 | PASS | `python3 tools/check_coverage.py --build-dir build/linux-gcc-coverage --min-lines 80 --exclude ...`：`lines 3295/3651 (90.25%)`、`functions 397/423 (93.85%)`；排除 4 个外部运行库后端文件后 ≥ 80% 阈值通过 |
| 审阅架构门禁 | PASS | `uv run python tools/review/check_review_rules.py`：13 条规则（RA-001…RA-013）0 豁免 PASS；`--category ci` 通过 |
| 审阅规则自测 | PASS | `python tools/review/test_check_review_rules.py -v`：8 tests OK（含 RA-012 违规/合规与 RA-013 用例） |
| 文档门禁 | PASS | `uv run python tools/check_docs.py`：全部 Markdown 链接/必需文件/ADR 元数据与报告索引通过 |
| Python 工具语法 | PASS | `python -m compileall -q tools`、`tools/check_coverage.py --help` |
| Workflow YAML 语法 | PASS | PyYAML 解析三个 workflow 全部成功：ci.yml jobs=`build-windows, build-linux, build-linux-release, coverage, baseline, lint-cpp, sanitize-linux`；security.yml jobs=`codeql, secret-scan`；workflow-lint.yml jobs=`actionlint` |
| actionlint 本地检查 | PASS | 使用固定版本 actionlint v1.7.7（本地安装到 build/tools，不入库）检查三个 workflow：0 findings |
| C++ lint / clang-format | PASS | `uv run python tools/lint_cpp.py`：115 文件，1 条已注记 `_dupenv_s` 释放；格式化通过 |
| 基线校验 | PASS | `uv run python tools/verify_baseline.py`：15 文件 0 失败 |
| GitHub Actions 远程运行 | NOT RUN | 本地未触发远端 Actions；CI 新 job 与 workflow-lint shellcheck 路径需在推送后首次运行确认 |

## 3. 复现命令（仓库根目录，相对路径）

```powershell
# 默认构建与测试
pwsh -NoProfile -File tools/build.ps1
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-coverage

# 覆盖率门禁（Linux/WSL）
python3 tools/check_coverage.py --build-dir build/linux-gcc-coverage --min-lines 80 `
  --exclude src/core/onnx_model.cpp --exclude src/core/litert_model.cpp `
  --exclude src/algorithms/onnx_model_algorithm.cpp --exclude src/algorithms/tflite_model_algorithm.cpp

# 审阅规则与自测、文档门禁、C++ lint
uv run --no-sync python tools/review/check_review_rules.py
uv run --no-sync python tools/review/test_check_review_rules.py -v
uv run python tools/check_docs.py
uv run python tools/lint_cpp.py
uv run python tools/verify_baseline.py
```

## 4. 已知限制

- 未触发 GitHub Actions 远端运行验证；`workflow-lint` 中 shellcheck 与 actionlint 的完整联动以 CI 实际运行为准。
- 覆盖率阈值排除 4 个依赖外部运行库的 ONNX/LiteRT 后端文件；这些后端的真实推理测试在提供运行库的本地环境（Windows 30/30 通过）执行，公共 Linux CI 仍标记 Skipped。
- `tools/check_coverage.py` 依赖 GCC `gcov --json-format`（Ubuntu 24.04 GCC 13 已验证），不适用于 MSVC。
- 未新增额外测试框架依赖；测试仍使用无第三方依赖的自研 CTest 断言工具。
