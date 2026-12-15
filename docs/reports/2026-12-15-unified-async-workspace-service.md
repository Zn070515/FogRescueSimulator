# 2026-12-15 统一异步工作台推理服务验证报告

关联：[ADR-023](../adr/023-unified-async-workspace-service.md)、`docs/06_WORKBENCH.md`、`docs/05_INTEGRATION.md`

## 1. 完成内容

| 能力 | 状态 | 证据 |
|---|---|---|
| 共享 latest-wins 后台执行器 | PASS | `src/workbench_ui/latest_wins_task_runner.hpp`：单后台线程、pending 替换计数、在途任务完成、结果队列由调用线程取回、`cancel_and_wait`/`wait_idle`/`stop` 生命周期 |
| Model Workspace 异步执行 | PASS | `submit_frame` 非阻塞提交；`poll_async` 合并结果/概率/检测/预处理预览；同步 `run_on_frame` 与异步互斥；`reload` 先等待 worker 空闲再卸载后端 |
| Algorithm Workspace 异步执行 | PASS | `submit_frame` 在后台执行 C ABI 插件 `on_step`；失败安全热重载前等待在途任务；完成后 UI 线程合并命令意图/DebugOutput/耗时 |
| UI 订阅式轮询与页面无关 Auto-run | PASS（代码路径 + 自动验证；交互点击未自动化） | 主循环每帧 `poll_workspaces`；手动 Run/F7 改为提交排队；Auto-run 不再要求当前页面为对应工作区 |
| 状态与界面可见性 | PASS | 状态 JSON 新增 `execution="async_worker"`、`async_busy`、`replaced_count`；面板显示 `worker=async busy=... replaced=...` |
| 单元测试 | PASS | `LatestWinsTaskRunner` 门控测试覆盖在途/替换/结果顺序/计数/停止；插件异步测试覆盖提交→等待→轮询→结果与 JSON 字段 |
| GUI 自动验证（真实推理/插件） | PASS | 算法工作区插件 PASS；ONNX 分类 PASS；TFLite 分类 PASS（含新增 async 字段检查） |

## 2. 验证结果汇总

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows render-poc 构建 | PASS | `cmake --build build/render-poc --target test_workbench_logic fogrescue_workbench_gui` 成功 |
| `core.workbench_logic` | PASS | `ctest --test-dir build/render-poc -R core.workbench_logic --output-on-failure`：1/1 passed |
| 算法工作区 GUI 自动验证 | PASS | `fogrescue_workbench_gui --page=algorithm --algorithm-plugin=<test_plugin_a>` + `verify_algorithm_workspace.py`：全部检查 PASS（真实 plugin DebugOutput、speed=0.4、steering=0.1、async 字段） |
| 模型工作区 ONNX 自动验证 | PASS | `--page=model --model-backend=onnx`（真实 `tiny_color_classifier.onnx`，运行库路径通过 `--ort-library` 传入本地环境）+ `verify_model_workspace.py`：全部检查 PASS |
| 模型工作区 TFLite 自动验证 | PASS | `--page=model --model-backend=tflite`（真实 `tiny_tflite_classifier.tflite`，运行库路径通过 `--litert-library` 传入本地环境）+ `verify_model_workspace.py`：全部检查 PASS（测试替身/真实模型区分：均为真实后端推理） |
| 核心默认 CTest | PASS | `pwsh -NoProfile -File tools/build.ps1`：33/33 tests passed |
| C++ lint / clang-format | PASS | `uv run python tools/lint_cpp.py`：127 files，1 reviewed aggressive construct，格式化 PASS |
| 文档门禁 / 基线 / 审阅规则 | PASS | `check_docs.py`（80 markdown files，15 required files）；`verify_baseline.py`（15 files，0 failed）；`check_review_rules.py`（13 rules PASS） |
| WSL Linux Sanitizer | PASS | `build-wsl.ps1 -Preset linux-gcc-sanitize`：33 项中 29 passed、4 skipped（Linux 无模型运行库），无 sanitizer 报告 |
| WSL Coverage 构建与门禁 | PASS | `build-wsl.ps1 -Preset linux-gcc-coverage` 后 `check_coverage.py`：lines 3742/4156 (90.04%)、functions 429/459 (93.46%)，门禁 PASS |
| GitHub Actions 远端运行 | NOT RUN | 未触发远端 Actions |

## 3. 复现命令（仓库根目录）

```powershell
cmake --build build/render-poc --target test_workbench_logic fogrescue_workbench_gui
ctest --test-dir build/render-poc -R core.workbench_logic --output-on-failure

# 算法工作区异步插件自动验证
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/async_ws_verify "ES1-142-B-P4=build/render_poc/verify_final/qr.png" --auto-steps=80 --page=algorithm --algorithm-plugin=build/render-poc/tests/fogrescue_test_plugin_a.dll --screenshot=build/async_ws_verify/workbench.png --hidden
uv run python tools/poc/verify_algorithm_workspace.py build/async_ws_verify --screenshot build/async_ws_verify/workbench.png --expect-status ready --expect-plugin-text "plugin_a step=1 gen=1" --expect-speed 0.4 --expect-steering-kind front_wheel_rad --expect-steering-value 0.1

# 模型工作区 ONNX 自动验证（运行库由 --ort-library 指向本机 ONNX Runtime）
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/async_ws_model_onnx "ES1-142-B-P4=build/render_poc/verify_final/qr.png" --auto-steps=80 --page=model --model-backend=onnx --model-profile=config/models/tiny_color_classifier.json --model-path=tests/models/tiny_color_classifier.onnx --ort-library=<path-to-onnxruntime.dll> --screenshot=build/async_ws_model_onnx/workbench.png --hidden
uv run python tools/poc/verify_model_workspace.py build/async_ws_model_onnx --screenshot build/async_ws_model_onnx/workbench.png --expect-status ready --expect-backend onnx

# 模型工作区 TFLite 自动验证（运行库由 --litert-library 指向本机 LiteRT）
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/async_ws_model_tflite "ES1-142-B-P4=build/render_poc/verify_final/qr.png" --auto-steps=80 --page=model --model-backend=tflite --model-profile=config/models/tiny_tflite_classifier.json --model-path=tests/models/tiny_tflite_classifier.tflite --litert-library=<path-to-libLiteRt> --screenshot=build/async_ws_model_tflite/workbench.png --hidden
uv run python tools/poc/verify_model_workspace.py build/async_ws_model_tflite --screenshot build/async_ws_model_tflite/workbench.png --expect-status ready --expect-backend tflite

uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
```

## 4. 已知限制

- 在途模型/插件调用不可中断；`reload()` 与会话/工作区析构会等待在途调用结束。
- 自动验证模式仅覆盖页面打开后的单次真实推理/插件执行与结果合并；交互式 Auto-run 的连续点击流程尚未自动化。
- 观测面板仍不替换 Runtime 主算法；C ABI 传感器传输、完整动态实体行为与传感器标定等仍未完成。
