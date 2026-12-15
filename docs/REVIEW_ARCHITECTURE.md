# 问题审阅架构（Review Architecture）

本文件把历史审阅报告中发现的问题抽象为可复用的审阅类别、规则与 CI 门禁，避免同类问题在后续提交中回归。审阅架构不是“禁止底层/激进写法”，而是借鉴 `tools/lint_cpp.py` 的策略：

- 结构性或安全性不变量由自动规则检查；
- 允许有意的替代实现，但必须在源码同一行或上一行写明后果处理：
  `// fogre-review: allow <rule-id[,rule-id...]>: <原因>`；
- 每个豁免都会在门禁输出中打印为 `REVIEWED`，仍需通过测试、Sanitizer 与人工审阅；
- 不能自动检查的真实性/标定问题保留在人工审阅清单中，不用规则数量冒充真实性。

## 1. 审阅类别

| 类别 | 关注的问题（来自审阅报告） | 自动规则 |
|---|---|---|
| `causality` | 控制指令不得改变过去物理区间；步进事务顺序；不变量回归测试 | RA-003、RA-010 |
| `world` | 双世界实体归属与交互语义：虚拟道路/标牌/行人/雾区不得归入物理世界，虚拟实体不得物理碰撞 | RA-001 |
| `memory` | Runtime 观测/调试/指令/时序/错误历史、MissionEngine 事件保留必须有界 | RA-002 |
| `concurrency` | 异步 worker 执行与动态库热重载/卸载的生命周期同步 | RA-006 |
| `control` | NaN/Inf/非法指令拒绝、乱序旧指令丢弃、转向噪声按语义分单位 | RA-004 |
| `numeric` | SimClock/任务超时溢出；量化先浮点限幅再取整；模型非有限输出拒绝 | RA-005、RA-007 |
| `isolation` | 正式算法/C ABI 边界只接收合规观测，不访问场景/世界真值/运行时快照/历史 | RA-008 |
| `ci` | Actions SHA 锁定+版本注释、permissions/concurrency/timeout、review gate 接入、文档与模板、workflow 安全加固、CI 测试/覆盖率门禁、最小权限卫生与历史审核不变量回归 | RA-009、RA-011、RA-012、RA-013、RA-014、RA-015 |

## 2. 自动规则清单

`tools/review/check_review_rules.py` 是规则注册表与执行器（仅标准库）：

| 规则 ID | 类别 | 检查内容 |
|---|---|---|
| RA-001 | world | 校验 `config/scenes/*.json`：kind/layer 归属、`collidable` 仅物理层、布尔交互字段、QR 标牌 label |
| RA-002 | memory | `RuntimeHistoryConfig` 容量/观测字节预算/碰撞事件历史契约、`runtime.cpp` 历史向量必须经 `push_bounded` 或带审批注记的字节预算路径、MissionEngine 保留事件上限 |
| RA-003 | causality | `SimulationRuntime::step_physics` 事务顺序：`vehicle_->step` → `step_physics_with_state` → `poll_delivered` → `collect_effective` |
| RA-004 | control | `CommandChannel::submit` 非有限值拒绝、`collect_effective` 乱序拒绝与 `SteeringKind` 传入噪声模型、三类转向噪声 sigma |
| RA-005 | numeric | `SimClock::step/advance_to` 溢出检查、`now_ns` 非未检查乘法、MissionEngine 超时/停留安全差值 |
| RA-006 | concurrency | `DynamicAlgorithm` 生命周期回调/`reload`/`library_path` 持有互斥；`library_path` 返回副本 |
| RA-007 | numeric | TFLite 输入量化浮点限幅后 `llround`；分类/检测/ YOLO 解码非有限输出拒绝 |
| RA-008 | isolation | `algorithms/` 与 C ABI 头文件不得出现场景/世界真值/运行时快照/历史访问；`IAlgorithm::on_init()` 无场景参数 |
| RA-009 | ci | Workflow 的 `uses` 40 位 SHA + `# v...` 注释、顶层 `permissions`、`concurrency` 含 `github.workflow`、每个 job `timeout-minutes`、禁止 `pull_request_target`；`ci.yml` 可复用并运行 review gate；`workflow-lint.yml` 运行 `--category ci` 并固定 actionlint 版本 |
| RA-010 | causality | 审阅修复对应的关键不变量测试锚点仍存在（因果边界、NaN 指令、有界历史、任务集成、跨会话回放、相机位姿、并发热重载、双世界交互、转向噪声、量化非有限输出等） |
| RA-011 | ci | `docs/REVIEW_ARCHITECTURE.md`、PR 模板门禁命令、`.github/ISSUE_TEMPLATE/review_finding.md` 与文档索引保持完整 |
| RA-012 | ci | Workflow 安全加固：`actions/checkout` 必须 `persist-credentials: false`；禁止 `permissions: write-all` 与非 `security-events` 的 `write` 权限；runner 固定 `ubuntu-24.04`；禁止在 `run:` 块中直接插值未受信任表达式（`github.event.*` / `github.head_ref` / `github.ref_name` / `inputs.*`），应通过 `env` 传递 |
| RA-013 | ci | CI 测试/覆盖率/安全门禁：`ci.yml` 必须包含 Windows Debug、Linux Debug/Release、ASan+UBSan、TSan、优化 Release+UBSan、gcov coverage 阈值（`--min-lines`/`--min-functions`/`--min-file-lines`）、clang-tidy、libFuzzer parser smoke 与 Windows Renderer/GUI Release 构建任务（启用 `FOGRE_BUILD_WORKBENCH_GUI=ON` / `FOGRE_BUILD_RENDER_POC=ON`），并运行 LoongArch64 交叉编译/QEMU 测试与跨架构行为探针对比，以及 Python 语法检查、规则/覆盖率/行为比较器自测；所有 `ctest`（含 `--test-dir` 与续行命令）必须带 `--output-on-failure --no-tests=error`；`workflow-lint.yml` 必须使用 shellcheck、actionlint `-shellcheck=shellcheck`、固定版本 actionlint、运行 `--category ci` 与规则自测 |
| RA-014 | ci | Workflow 最小权限与门禁卫生：顶层必须 `permissions: {}` 默认拒绝；每个 job 必须显式声明最小权限（如 `contents: read`，CodeQL 仅允许 `security-events: write`）；禁止 `continue-on-error: true` |
| RA-015 | ci | 历史/本轮审核问题回归（FRS-39–FRS-61）：测试锚点持续存在；禁止固定输入重仿真未来回填；要求 Observation Tape、闭环因果快照、异步帧 receipt 提交/导出完整性、权威 JSON/CSV 原子替换、generation Manifest 不可变/epoch、重仿真资产身份、Host/Sim 时间域分离、可配置定位恢复语义与视频导出安全不变量 |

## 3. 使用方式与 CI 接入

```powershell
# 运行全部审阅规则
uv run --no-sync python tools/review/check_review_rules.py

# 查看规则目录 / 按类别运行 / 机器可读输出
uv run --no-sync python tools/review/check_review_rules.py --list
uv run --no-sync python tools/review/check_review_rules.py --category ci
python tools/review/check_review_rules.py --json

# 门禁自身回归测试
python tools/review/test_check_review_rules.py -v
```

- `.github/workflows/ci.yml` 的 `baseline` job 在文档门禁后运行全部规则与规则自测；
- `.github/workflows/workflow-lint.yml` 在 actionlint 前运行 `--category ci` 与规则自测，把 workflow 策略检查纳入 workflow lint；
- 本地与 PR 模板要求记录该门禁命令的执行结果。

## 4. 声明豁免（受控但不僵化）

仅在自动规则误报或存在等价且有充分测试/论证的替代实现时使用：

```cpp
// fogre-review: allow RA-008: debug-only projection adapter never reads world truth
```

- 规则 ID 可逗号分隔；原因必须非空；
- 仅对 C/C++ 源码行（当前行或上一行）生效；配置文件/测试锚点不允许通过注释绕过；
- 规则执行器输出 `REVIEWED path:line: [RA-xxx] <reason>`，审阅者需在 PR 中确认。

## 4.1 CI 测试与覆盖率门禁

- `CMakePresets.json` 提供 `linux-gcc-coverage`（`--coverage`）preset；CI `coverage` job 运行全部 CTest 后执行 `tools/check_coverage.py`，按 `src/` 行覆盖率 ≥80%、函数覆盖率 ≥85%、单文件行覆盖率 ≥70% 三重门禁（公开 CI 排除依赖外部运行库的 `onnx_model`/`litert_model`/`onnx_model_algorithm`/`tflite_model_algorithm` 与 `src/workbench_ui/model_workspace.cpp` 并在日志中列出排除项）；gcov 调用/解析失败默认直接判失败。
- `test_workbench_logic` 不再依赖 raylib/OpenGL 开关，在 Windows 与 Linux 默认 CI/Sanitizer/Coverage 中均构建运行，从而覆盖 `latest_wins_task_runner.hpp`、`algorithm_workspace.cpp` 等异步工作区代码；其配置/取消/错误分支测试纳入必跑 CTest。
- CTest 测试统一带超时（默认 60s，模型/动态插件测试 120s）与标签；CI 所有 `ctest`（含 `--test-dir` 与续行命令）必须使用 `--output-on-failure --no-tests=error`，防止测试失败被截断或空测试集静默通过。
- `build-linux-release` job 额外验证 Release/NDEBUG 配置；`tsan-linux` job 使用独立 TSan preset（WSL 本地以 `setarch -R` 规避高 ASLR 熵的内存映射限制）；`ubsan-release` job 在优化构建中检查对优化器敏感的 UB；`clang-tidy` job 通过 `tools/run_clang_tidy.py` 对 core/algorithms 做静态分析；`fuzz-smoke` job 用 Clang libFuzzer + ASan/UBSan 运行 30 秒 JSON/base64 解析器冒烟；`loongarch64-cross` job 以 Ubuntu LoongArch64 交叉工具链编译 core/algorithms/tests，经 `qemu-loongarch64-static` 运行全部测试，并对比原生与 LoongArch64 的 `fogre_behavior_probe` JSON（离散字段精确一致、浮点字段在 abs/rel 容差内）。
- `CMakeLists.txt` 的 `FOGRE_SECURITY_HARDENING`（默认 ON）为 MSVC 启用 `/sdl /guard:cf` 与链接器 CFG/ASLR/DEP，为 GCC 启用 `-fstack-protector-strong` 与 `-Wl,-z,relro,-z,now`；Debug/Sanitize/TSan/UBSan 构建启用 `_GLIBCXX_ASSERTIONS`，Linux Release 添加 `_FORTIFY_SOURCE=2`，GCC 构建额外启用 `-Wuse-after-free=3 -Wdangling-pointer=2`。
- `workflow-lint.yml` 使用 `shellcheck`、固定版本 `actionlint` 与 `-shellcheck=shellcheck`，并运行规则自测；三个 workflow 采用顶层 `permissions: {}` + 每个 job 显式最小权限。插件运行/构建契约见 [`PLUGIN_CONTRACT.md`](PLUGIN_CONTRACT.md)。

## 5. 新增规则流程

1. 在 `tools/review/check_review_rules.py` 的 `RULES` 中注册规则函数；
2. 在本文件类别与规则表补充说明；
3. 若规则约束运行时不变量，在对应测试中保留可检查的测试锚点（RA-010）；
4. 本地运行 `python tools/review/check_review_rules.py --list` 与全量门禁，并在 PR 验证记录中填写结果；
5. 如规则需要临时豁免，按第 4 节写明原因并同步 ADR/报告。

## 6. 仍需人工审阅的高阶真实性项（不做自动规则替代）

以下问题来自审阅报告，但目前无法用静态规则证明，保留为 PR/阶段审阅清单：

- 光学与传感器链路真实性：独立虚拟摄像机、显示屏刷新、拍屏相机、曝光/畸变/摩尔纹、真实雾区遮挡与采样时钟；
- 随机过程真实性：OU/共享协方差/固定偏置/随机游走/周期扰动是否真正接入执行器、环境与观测，采样频率是否独立于 UI 帧率；
- 车辆动力学与标定：车辆参数、轴距、舵机映射、指令语义未确认时，A11/A12 必须保持 BLOCKED，`TestVehicleStub` 仅为未标定替身；
- 图形化工作台/场景/模型工作区的可用性与错误反馈是否真实、无假 UI/假推理；
- 官方规则、计分、HIL 协议与实测标定证据的来源、版本与适用范围。
