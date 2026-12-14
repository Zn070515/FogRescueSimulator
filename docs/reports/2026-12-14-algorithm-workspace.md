# 2026-12-14 模型工作区自审修复与算法工作区验证报告

关联：`docs/05_INTEGRATION.md`、`docs/06_WORKBENCH.md`、`docs/08_DELIVERY_AND_TESTS.md`、[ADR-019](../adr/019-model-workspace.md)、[ADR-020](../adr/020-algorithm-workspace.md)

## 1. 模型工作区两轮自审修复

| 问题 | 修复 | 验证 |
|---|---|---|
| 未知 `--model-backend` 在参数解析阶段直接退出，与规格“不支持后端进入 ERROR 状态”不一致 | CLI 接受任意 backend 文本，由 `ModelWorkspace::reload()` 返回 `ERROR: unsupported model backend '<x>' (expected onnx or tflite)`，状态记录请求的后端名 | `--model-backend=foo` 自动运行：状态 error、无结果、无尝试；`verify_model_workspace.py --expect-status error` PASS |
| `attempt_count/success_count` 跨 Reload 保留，重载为坏模型时仍显示历史成功计数，易误判 | Reload 时重置当前模型尝试/成功计数，`reload_count` 保留生命周期计数 | ONNX READY 重新验证：`reloads=2 attempts=1 successes=1`；校验 32 项 PASS |
| 后端 `on_init` 失败时未显式调用插件/算法 `on_shutdown` | ONNX/TFLite 初始化失败路径调用 `on_shutdown()` 后再销毁 | 构建/自动验证 |
| CLI usage 缺少模型/页面/算法参数说明 | 更新 usage 文本 | 构建通过 |
| 主工作区新增按钮后 1280×720 布局 | 收缩按钮宽度并验证 | 1280×720 主界面截图与 `verify_workbench_gui.py` PASS |

自审修复提交：`0930506`。

## 2. 算法工作区交付内容

| 模块 | 文件 | 说明 |
|---|---|---|
| 算法工作区核心 | `src/workbench_ui/algorithm_workspace.hpp/.cpp` | 基于 `DynamicAlgorithm` 加载 C ABI v1 插件、失败安全热重载、真实同步执行与 PC 墙钟耗时、命令意图/DebugOutput/帧绑定、状态 JSON |
| 界面集成 | `src/workbench_ui/main.cpp`、`src/workbench_ui/CMakeLists.txt` | Algorithm 页面（Main/Reload/Run/Auto-run）、源帧匹配叠加/stale、插件状态/错误/结果面板；主界面 `Algo`/`Model` 按钮与 `A`/`M` 快捷键；`--page=algorithm` 自动模式与 `algorithm_state.json` |
| 校验脚本 | `tools/poc/verify_algorithm_workspace.py` | READY/ERROR/NOT CONFIGURED 三路径校验 |

## 3. 验收结果

| 项目 | 状态 | 证据 |
|---|---|---|
| 默认 Windows MSVC Debug 构建与 CTest | PASS | 30/30 tests passed（自审修复后重建） |
| WSL Linux GCC Sanitizer | PASS（4 项因本机缺运行库 Skipped） | 26 passed，4 skipped，无 sanitizer 报告 |
| C++ 安全 lint / clang-format | PASS | 115 文件，1 条显式 `_dupenv_s` 释放注记，格式化通过 |
| 图形工作台构建（Windows Release） | PASS | `fogrescue_workbench_gui` 构建成功，无警告 |
| 算法工作区 READY（test plugin A） | PASS | `--page=algorithm --algorithm-plugin=<plugin_a>`：状态 ready、reload/attempt/success 正常、真实文本 `plugin_a step=1 gen=1 sim=140000000`、真实命令 `speed=0.4000 m/s steering_kind=front_wheel_rad value=0.10000`、`result_frame_id=8` 与最新观测一致、`stale=false`、真实 `wall_ms≥0`；校验 27 项 PASS |
| 算法工作区 ERROR（bad ABI 插件） | PASS | 状态 error、`error="invalid algorithm plugin '...bad_abi.dll..."`、无结果/无命令、`attempt_count=0/success_count=0`；校验 PASS |
| 算法工作区 ERROR（缺失插件） | PASS | 状态 error、`error="failed to load algorithm library ... (error 126)"`、无结果；校验 PASS |
| 算法工作区 NOT CONFIGURED | PASS | 未提供 `--algorithm-plugin` 时状态 not_configured、无结果/无尝试；校验 PASS |
| 真实 UI 截图检查 | PASS | 已人工检查 READY 截图：源帧匹配叠加区域、C ABI v1 状态、插件名、真实命令与 DebugOutput 文本面板正常显示 |
| 主工作区/模型工作区回归 | PASS | 1280×720 主界面自动验证 PASS；ONNX 模型工作区 READY 自动验证 PASS |
| 交互式 A/M/F7/F8 与 Auto-run 键鼠自动化 | NOT RUN | 自动模式覆盖页面绘制、重载、运行与状态导出；按钮/快捷键调用同一 `UiActions`/workspace API |
| 热重载失败回退工作台路径 | NOT TESTED（依赖核心测试） | `DynamicAlgorithm::reload()` 失败保留旧插件由 `core.dynamic_algorithm` 单测覆盖；工作台自动验证覆盖成功 reload 路径 |
| Linux/WSL 图形工作台渲染 | NOT RUN | 仅 Windows 11 + NVIDIA OpenGL 3.3 实测 |
| 真实光学/车辆标定、A11/A12 | BLOCKED | 参数仍未标定；运行时主算法仍为 `DemoVisionAlgorithm` |

## 4. 复现命令（仓库根目录，相对路径）

```powershell
# 默认构建与门禁
pwsh -NoProfile -File tools/build.ps1
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize
uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/review/check_review_rules.py
uv run python tools/verify_baseline.py

# 构建图形工作台
cmake -S . -B build/render-poc -G Ninja -DCMAKE_BUILD_TYPE=Release -DFOGRE_BUILD_WORKBENCH_GUI=ON
cmake --build build/render-poc --target fogrescue_workbench_gui
uv run --extra poc python tools/poc/generate_qr_asset.py build/render_poc/verify_final/qr.png ES1-142-B-P4

# 算法工作区 READY（使用测试目标生成的 C ABI 插件共享库）
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/algorithm_ws_verify/ready "ES1-142-B-P4=build/render_poc/verify_final/qr.png" --auto-steps=80 --page=algorithm --algorithm-plugin=<path-to-plugin-a-shared-library> --screenshot=build/algorithm_ws_verify/ready/workbench.png --hidden
uv run python tools/poc/verify_algorithm_workspace.py build/algorithm_ws_verify/ready --screenshot build/algorithm_ws_verify/ready/workbench.png --expect-status ready --expect-plugin-text "plugin_a step=1 gen=1" --expect-speed 0.4 --expect-steering-kind front_wheel_rad --expect-steering-value 0.1

# ERROR（bad ABI 插件）与 NOT CONFIGURED
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/algorithm_ws_verify/error_bad_abi "ES1-142-B-P4=build/render_poc/verify_final/qr.png" --auto-steps=40 --page=algorithm --algorithm-plugin=<path-to-bad-abi-plugin> --screenshot=build/algorithm_ws_verify/error_bad_abi/workbench.png --hidden
uv run python tools/poc/verify_algorithm_workspace.py build/algorithm_ws_verify/error_bad_abi --screenshot build/algorithm_ws_verify/error_bad_abi/workbench.png --expect-status error
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/algorithm_ws_verify/not_configured "ES1-142-B-P4=build/render_poc/verify_final/qr.png" --auto-steps=40 --page=algorithm --screenshot=build/algorithm_ws_verify/not_configured/workbench.png --hidden
uv run python tools/poc/verify_algorithm_workspace.py build/algorithm_ws_verify/not_configured --screenshot build/algorithm_ws_verify/not_configured/workbench.png --expect-status not_configured
```

## 5. 已知不足与后续

- 算法工作区不替换运行时主算法；若需将外部插件作为正式运行算法，需要可切换算法代理与会话重启/暂停期切换设计。
- C ABI v1 不含中间图像缓冲，算法页不显示中间图像；后续如需图像调试输出需扩展版本化 ABI。
- 工作台热重载失败保留旧插件的路径未在 GUI 自动测试中直接触发（核心测试已覆盖）；可在后续加入可控 reload 目标参数验证。
- 未内置算法工程构建/编译日志面板，仍采用外部构建 + Reload 流程。
- 交互式键鼠与 Auto-run 触发路径未自动化驱动测试；LiteRT/ONNX 外部运行库日志不受模拟器控制。
