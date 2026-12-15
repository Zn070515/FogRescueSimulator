## 变更摘要

- 做了什么：
- 为什么：

## 关联

- 需求 / 验收项（A01–A14 / W0–W7）：
- 关联 ADR / issue：

## 验证记录

必须记录实际执行过的命令与结果；未执行的项明确写 `NOT RUN`。

| 检查 | 命令 | 结果（PASS / FAIL / BLOCKED / NOT RUN） |
|---|---|---|
| Windows 构建与测试 | `pwsh -NoProfile -File tools/build.ps1` | |
| Linux/WSL 构建与测试 | `pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-debug` | |
| 格式检查 | `clang-format --dry-run --Werror ...` | |
| C++ 安全 lint | `uv run python tools/lint_cpp.py` | |
| Sanitizer（Linux/WSL） | `pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize` | |
| TSan（Linux/WSL） | `pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-tsan` | |
| 优化 Release+UBSan（Linux/WSL） | `pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-ubsan-release` | |
| clang-tidy | `python3 tools/run_clang_tidy.py --build-dir build/linux-gcc-debug --paths src/core --paths src/algorithms` | |
| LoongArch64 交叉编译/QEMU | `cmake --preset linux-loongarch64-cross && cmake --build --preset linux-loongarch64-cross && ctest --preset linux-loongarch64-cross --output-on-failure --no-tests=error` | |
| 跨架构行为差异 | 分别运行 `fogre_behavior_probe` 后执行 `python3 tools/check_arch_behavior.py --native ... --target ...`（CI `loongarch64-cross` job 自动执行） | |
| 解析器 fuzz 冒烟 | `ctest -R core.fuzz_smoke`；CI 运行 Clang libFuzzer 30s 冒烟 | |
| 覆盖率门禁（Linux/WSL） | `pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-coverage` + `python3 tools/check_coverage.py --build-dir build/linux-gcc-coverage --min-lines 80 --min-functions 85 --min-file-lines 70 ...` | |
| 工具脚本自测 | `python tools/review/test_check_review_rules.py -v` + `python tools/test_check_coverage.py -v` | |
| 工作流 lint 策略 | `python tools/review/check_review_rules.py --category ci` | |
| 基线校验 | `uv run python tools/verify_baseline.py` | |
| 文档门禁 | `uv run python tools/check_docs.py` | |
| 审阅架构门禁 | `uv run --no-sync python tools/review/check_review_rules.py` | |
| 其他（PoC / 手工验证） | | |

## 检查清单

- [ ] 新增/修改的行为有测试覆盖，并实际运行通过
- [ ] 没有提交本机路径、用户名、个人信息、凭据或未授权资料
- [ ] 没有引入数据集管理、标注、训练、模型转换或量化生产功能；YOLO 不是中心依赖
- [ ] 未确认的车辆/指令/规则仍显式标记为未标定或实验假设，没有伪装成官方规则
- [ ] 底层/激进写法已用 `// fogre-lint: handled <rule>: <处理方式>` 说明后果处理，并通过 sanitizer/测试
- [ ] 审阅架构门禁通过；任何 `// fogre-review: allow <rule>: <原因>` 豁免都有测试/论证支撑
- [ ] 涉及世界/时间/并发/模型/指令边界的改动已按 `docs/REVIEW_ARCHITECTURE.md` 类别自查并补充对应不变量测试
- [ ] 真实模型推理、测试替身与未标定仿真相分离，报告中没有混淆
- [ ] 技术选型或基线变化已记录 ADR；脚本/报告不包含本机路径或个人信息
- [ ] 若为 PoC，已记录真实命令、数据与已知不足（未捏造结果）
