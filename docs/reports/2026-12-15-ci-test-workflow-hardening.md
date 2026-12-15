# 2026-12-15 CI / Test / Workflow Lint 加强验证报告

关联：`docs/REVIEW_ARCHITECTURE.md`、`docs/08_DELIVERY_AND_TESTS.md`、`.github/workflows/ci.yml`、`.github/workflows/workflow-lint.yml`、`.github/workflows/security.yml`

## 1. 加强内容

| 类别 | 变更 | 说明 |
|---|---|---|
| 测试跨平台化 | `tests/CMakeLists.txt` | `test_workbench_logic` 不再受 `FOGRE_BUILD_WORKBENCH_GUI` 开关限制（不依赖 OpenGL/raylib），在 Windows 默认构建与 Linux Debug/Sanitizer/Coverage 中全部构建运行；Linux CI 首次覆盖 `latest_wins_task_runner.hpp` 与 `algorithm_workspace.cpp` 等异步工作区代码 |
| 异步工作区测试 | `tests/test_workbench_logic.cpp` | 新增 `LatestWinsTaskRunner` 取消/丢弃测试：`cancel_and_wait` 丢弃 pending 并等待在途任务、`discard_completed` 清理未取回结果、`stop` 幂等且拒绝后续提交；新增 Model Workspace 缺失 model/runtime、Profile 加载失败、ONNX 不支持 detection task 等 ERROR 分支与状态 JSON 测试 |
| 定位测试 | `tests/test_localization.cpp` | 新增 yaw 跨 ±π 接缝的最短角差插值测试 |
| 覆盖率门禁 | `tools/check_coverage.py`、`.github/workflows/ci.yml` | 门禁由单一 80% 行覆盖扩展为：行覆盖率 ≥80%、函数覆盖率 ≥85%、单文件行覆盖率 ≥70%；gcov 调用/JSON 解析失败默认判失败（`--allow-gcov-failures` 仅用于显式调试）；CI 在既有外部运行库后端排除项外，显式排除依赖外部运行库的 `src/workbench_ui/model_workspace.cpp` |
| 覆盖率工具自测 | `tools/test_check_coverage.py`、`.github/workflows/ci.yml` | 新增标准库 unittest（mock gcov 输出）：验证全阈值通过、行/函数/单文件阈值失败、gcov 失败默认失败与显式放行、缺失构建目录；CI baseline job 运行 |
| Workflow lint 策略 | `tools/review/check_review_rules.py`、`test_check_review_rules.py` | 新增 RA-014：顶层 `permissions: {}` 默认拒绝、每个 job 必须显式最小权限、禁止 `continue-on-error: true`；RA-013 扩展检查续行 `ctest`（含 `--test-dir`）、覆盖率函数/单文件阈值、`python -m compileall -q tools`、review/coverage 工具自测、actionlint `-shellcheck=shellcheck` 与 workflow-lint 规则自测；RA-010 增加定位/异步取消/最新覆盖测试锚点；规则总数 14，自测用例 10 |
| Workflow 最小权限 | 三个 workflow 文件 | 全部改为顶层 `permissions: {}` + 每个 job 显式最小权限：常规 job 仅 `contents: read`，CodeQL job 保留 `actions: read`、`contents: read`、`security-events: write` |
| Workflow lint 自测接入 | `.github/workflows/workflow-lint.yml` | actionlint 前运行 `check_review_rules.py --category ci` 与 `test_check_review_rules.py -v`，并保持 shellcheck + `-shellcheck=shellcheck` |
| 文档/模板 | `docs/REVIEW_ARCHITECTURE.md`、`.github/pull_request_template.md` | 更新规则表、覆盖率三重门禁、Linux 工作区测试覆盖与 PR 验证记录行 |

## 2. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows 默认构建与 CTest | PASS | `pwsh -NoProfile -File tools/build.ps1`：35/35 tests passed（含 Linux 也构建的 `core.workbench_logic`） |
| WSL Linux GCC ASan+UBSan | PASS | `build-wsl.ps1 -Preset linux-gcc-sanitize`：35 项中 31 passed、4 skipped（Linux 无模型运行库），无 sanitizer 报告 |
| WSL Coverage 构建与三重门禁 | PASS | `build-wsl.ps1 -Preset linux-gcc-coverage` 后运行增强版 `check_coverage.py`：lines 4155/4633 (89.68%)、functions 495/529 (93.57%)、单文件最低（受检代码）`algorithm_workspace.cpp` 78.0% ≥70%，全部通过 |
| 覆盖率门禁自测 | PASS | `uv run --no-sync python tools/test_check_coverage.py -v`：6 tests OK |
| 审阅架构门禁 | PASS | `uv run --no-sync python tools/review/check_review_rules.py`：14 条规则（RA-001…RA-014），1 条已审阅既有 RA-002 预算路径豁免 |
| 审阅规则自测 | PASS | `uv run --no-sync python tools/review/test_check_review_rules.py -v`：10 tests OK（含 RA-014 合规/违规与续行 ctest 校验） |
| Python 工具语法 | PASS | `uv run python -m compileall -q tools` |
| Workflow YAML / actionlint | PASS（本地无 shellcheck 联动） | 本地 actionlint v1.7.7 检查三个 workflow：0 findings；shellcheck 联动步骤在 CI `workflow-lint.yml` 中安装并启用 `-shellcheck=shellcheck` |
| C++ lint / clang-format | PASS | `uv run python tools/lint_cpp.py`：130 文件，1 条已审阅既有 `_dupenv_s`；格式化 PASS |
| 文档门禁 / 基线 | PASS | `uv run python tools/check_docs.py`、`uv run python tools/verify_baseline.py` |
| GitHub Actions 远端运行 | NOT RUN | 未等待远端 Actions 结果；本轮改动已推送后由 GitHub 运行验证 |

## 3. 复现命令（仓库根目录）

```powershell
pwsh -NoProfile -File tools/build.ps1
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-coverage
# WSL 内：
# python3 tools/check_coverage.py --build-dir build/linux-gcc-coverage --min-lines 80 --min-functions 85 --min-file-lines 70 `
#   --exclude src/core/onnx_model.cpp --exclude src/core/litert_model.cpp `
#   --exclude src/algorithms/onnx_model_algorithm.cpp --exclude src/algorithms/tflite_model_algorithm.cpp `
#   --exclude src/workbench_ui/model_workspace.cpp

uv run --no-sync python tools/test_check_coverage.py -v
uv run --no-sync python tools/review/check_review_rules.py
uv run --no-sync python tools/review/test_check_review_rules.py -v
uv run python -m compileall -q tools
build/tools/bin/actionlint.exe -color   # 本地缓存 v1.7.7；CI 通过 go install 安装固定版本
uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
```

## 4. 已知限制

- actionlint 本地运行未联动 shellcheck（本机未安装）；CI `workflow-lint.yml` 安装 shellcheck 并使用 `-shellcheck=shellcheck`。
- 覆盖率门禁仍排除 5 个依赖外部运行库/后端的源文件（ONNX/LiteRT 后端 4 个 + `model_workspace.cpp`）；真实模型工作区推理在本地 Windows 环境验证，公共 Linux CI 标记 Skipped。
- `src/workbench_ui/main.cpp`、`workbench_session.cpp` 等 OpenGL/raylib UI 文件仍未纳入 Linux 覆盖率统计（GUI 由 Windows renderer/GUI Release 构建任务编译，workbench 逻辑由跨平台 `core.workbench_logic` 覆盖）。
- 远端 GitHub Actions 运行结果尚未确认。
