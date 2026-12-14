# 2026-12-14 模型工作区验证报告

关联：`docs/05_INTEGRATION.md`、`docs/06_WORKBENCH.md`、`docs/08_DELIVERY_AND_TESTS.md`、[ADR-019](../adr/019-model-workspace.md)、设计规格 `docs/superpowers/specs/2026-12-14-model-workspace-design.md`

## 1. 交付内容

| 模块 | 文件 | 说明 |
|---|---|---|
| ONNX 结果细节 | `include/fogrescue/algorithms/onnx_model_algorithm.hpp`、`src/algorithms/onnx_model_algorithm.cpp`、`tests/test_onnx_model_algorithm.cpp` | 新增非破坏性 `last_classification()` 返回真实标签/置信度/softmax 概率；空帧/重置/错误清空 |
| TFLite 夹具 Profile | `config/models/tiny_tflite_classifier.json`、`tests/test_model_profile.cpp` | 仓库内 TFLite 分类夹具 Profile（schema v2、NHWC 8×8、blue/red），默认 `core.model_profile` 校验 |
| 模型工作区核心 | `src/workbench_ui/model_workspace.hpp/.cpp` | 后端加载/重载/错误状态、真实推理与 PC 墙钟耗时、源帧绑定、tensor 反演预览、状态 JSON |
| 界面集成 | `src/workbench_ui/main.cpp`、`src/workbench_ui/ui_canvas.hpp/.cpp`、`src/workbench_ui/CMakeLists.txt` | Main/Model 页面切换（M）、模型页控件（Main/Reload F8/Run F7/Auto-run）、源帧叠加、预处理预览、模型信息与结果面板、自动模式 `--page=model` 与 `model_state.json` |
| 校验脚本 | `tools/poc/verify_model_workspace.py` | READY/ERROR/NOT CONFIGURED 三路径截图与状态校验 |

## 2. 验收结果

| 项目 | 状态 | 证据 |
|---|---|---|
| 默认 Windows MSVC Debug 构建与 CTest | PASS | `pwsh -NoProfile -File tools/build.ps1`：30/30 tests passed（`core.model_profile` 校验新夹具 Profile；`core.onnx_model_algorithm` 新增 `last_classification` 断言并真实运行） |
| WSL Linux GCC Sanitizer | PASS（4 项因本机缺运行库 Skipped） | `pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize`：26 passed，4 skipped（ONNX×2、LiteRT×2），无 sanitizer 报告 |
| C++ 安全 lint / clang-format | PASS | `uv run python tools/lint_cpp.py`：113 文件，1 条显式 `handled c-alloc` 注记（`_dupenv_s` 立即释放），格式化通过 |
| 文档门禁 / 审阅架构门禁 / 基线校验 | PASS | `check_docs.py`、`check_review_rules.py`（11 规则 0 豁免）、`verify_baseline.py`（15 文件 0 失败） |
| 图形工作台构建（Windows Release） | PASS | `fogrescue_workbench_gui` 构建成功，无编译警告 |
| ONNX classification READY（真实推理） | PASS | 仓库夹具 `tiny_color_classifier.json` + `tests/models/tiny_color_classifier.onnx`，运行时库经 `--ort-library` 提供；runtime version `1.32.0`；状态 ready、结果文本 `model=tiny_color_classifier label=blue confidence=0.9998`、真实概率 `[blue 0.99978, red 0.00022]` 和=1；`wall_ms=0.1052 ms (PC)`；`result_frame_id=8` 与最新观测一致、`stale=false`；预览 8×8；`verify_model_workspace.py` 32 项检查 PASS |
| TFLite classification READY（真实推理） | PASS | 夹具 `tiny_tflite_classifier.json` + `tests/models/tiny_tflite_classifier.tflite`，LiteRT 运行库经 `--litert-library` 提供；状态 ready、结果文本 `model=tiny_tflite_classifier task=classification label=blue confidence=0.9668`；tensor 元数据含真实 `in[0]: images [1, 8, 8, 3] float32 quant=none` 与 `out[0]: Identity [1, 2]`；`wall_ms=0.0624 ms (PC)`；帧绑定/预览正确；校验脚本 30 项检查 PASS |
| ERROR：缺失模型文件 | PASS | 状态 `error`，`error="model load error: failed to open model file: tests/models/missing.onnx"`，`attempt_count=0`、`success_count=0`、无结果、无预览；UI 截图显示 ERROR 状态且 Run 禁用；校验脚本 15 项 PASS |
| ERROR：不支持任务（ONNX detection Profile） | PASS | 状态 `error`，`error="ONNX backend supports classification only; profile task 'detection' is unsupported"`，无成功结果/预览；校验脚本 15 项 PASS |
| NOT CONFIGURED | PASS | 未提供模型参数时状态 `not_configured`、`configured=false`、backend none、无推理尝试；主工作台正常出图；校验脚本 13 项 PASS |
| 小窗口模型页布局 | PASS | `--window=1280x720` ONNX READY：截图 1280×720、长文本/状态/预览/结果面板无越界，校验脚本 32 项 PASS |
| 主工作台回归 | PASS | 自动主流程 `verify_workbench_gui.py` 49 项 PASS；Reset 新 generation 流程 56 项 PASS；原有渲染闭环/阶段演示/雾遮挡/撕裂/多 QR 回归在共享渲染器改动后 PASS |
| 界面真实截图检查 | PASS | 已人工检查 ONNX/TFLite READY、ERROR、1280×720 截图：源帧叠加匹配检测框、8×8 预处理 tensor 网格预览、状态/元数据/概率条/检测框/错误信息真实显示 |
| 交互式 M/F7/F8 与 Auto-run 键鼠操作自动化 | NOT RUN | 未引入 GUI 自动驱动；页面切换、重载、推理动作由 `--page=model` 自动模式与同一 `UiActions`/`ModelWorkspace` API 覆盖 |
| Linux/WSL 图形工作台渲染 | NOT RUN | 仅 Windows 11 + NVIDIA OpenGL 3.3 实测 |
| 真实光学/车辆标定、A11/A12 | BLOCKED | 参数仍为实验/未标定；运行时算法仍为 `DemoVisionAlgorithm`（模型页为独立观察面板） |

## 3. 复现命令（仓库根目录，相对路径；运行库路径通过环境变量/参数占位提供）

```powershell
# 默认构建与测试
pwsh -NoProfile -File tools/build.ps1
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize
uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/review/check_review_rules.py
uv run python tools/verify_baseline.py

# 构建渲染器与图形工作台（Windows MSVC Release + Ninja）
cmake -S . -B build/render-poc -G Ninja -DCMAKE_BUILD_TYPE=Release -DFOGRE_BUILD_WORKBENCH_GUI=ON
cmake --build build/render-poc --target fogrescue_workbench_gui
uv run --extra poc python tools/poc/generate_qr_asset.py build/render_poc/verify_final/qr.png ES1-142-B-P4

# ONNX READY（设置 FOGRE_ORT_LIBRARY 或在命令中提供 --ort-library=<path>）
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/model_ws_verify/onnx "ES1-142-B-P4=build/render_poc/verify_final/qr.png" --auto-steps=80 --page=model --model-backend=onnx --model-profile=config/models/tiny_color_classifier.json --model-path=tests/models/tiny_color_classifier.onnx --screenshot=build/model_ws_verify/onnx/workbench.png --hidden
uv run python tools/poc/verify_model_workspace.py build/model_ws_verify/onnx --screenshot build/model_ws_verify/onnx/workbench.png --expect-status ready --expect-backend onnx

# TFLite READY（设置 FOGRE_LITERT_LIBRARY 或 --litert-library=<path>）
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/model_ws_verify/tflite "ES1-142-B-P4=build/render_poc/verify_final/qr.png" --auto-steps=80 --page=model --model-backend=tflite --model-profile=config/models/tiny_tflite_classifier.json --model-path=tests/models/tiny_tflite_classifier.tflite --screenshot=build/model_ws_verify/tflite/workbench.png --hidden
uv run python tools/poc/verify_model_workspace.py build/model_ws_verify/tflite --screenshot build/model_ws_verify/tflite/workbench.png --expect-status ready --expect-backend tflite

# ERROR（缺失模型）
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/model_ws_verify/error_missing "ES1-142-B-P4=build/render_poc/verify_final/qr.png" --auto-steps=40 --page=model --model-backend=onnx --model-profile=config/models/tiny_color_classifier.json --model-path=tests/models/missing.onnx --screenshot=build/model_ws_verify/error_missing/workbench.png --hidden
uv run python tools/poc/verify_model_workspace.py build/model_ws_verify/error_missing --screenshot build/model_ws_verify/error_missing/workbench.png --expect-status error --expect-backend onnx

# NOT CONFIGURED
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/model_ws_verify/not_configured "ES1-142-B-P4=build/render_poc/verify_final/qr.png" --auto-steps=40 --page=model --screenshot=build/model_ws_verify/not_configured/workbench.png --hidden
uv run python tools/poc/verify_model_workspace.py build/model_ws_verify/not_configured --screenshot build/model_ws_verify/not_configured/workbench.png --expect-status not_configured
```

## 4. 已知不足与后续

- ONNX 后端仍只支持 classification（单 float32 输入/输出）；detection Profile 在模型页显式报错，不伪造结果。
- TFLite 分类暂未单独暴露完整概率向量；展示真实文本/标签/置信度、检测框与输入/输出 tensor 元数据。
- 模型页为独立观察面板，不改变运行时主算法/指令；后续如需将模型切换为正式运行算法，需要算法代理与暂停期切换设计。
- 交互式快捷键/按钮与 Auto-run 触发路径未做自动化键鼠驱动测试；建议后续增加 GUI 自动化或统一 action 层单测。
- LiteRT 动态库自身会向 stderr 输出初始化 INFO/WARNING 日志（GPU/NPU accelerator 不可用提示），属于运行库行为，不影响推理结果。
- 模型加载在 UI 线程同步进行，大模型可能短暂阻塞界面；后续可引入后台加载与进度状态。
