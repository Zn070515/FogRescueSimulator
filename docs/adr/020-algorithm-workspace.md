# ADR-020: 算法工作区（C ABI v1 动态插件加载与热重载观察）

- **日期**：2026-12-14
- **状态**：Accepted（算法插件观察面板；暂不替换运行时主算法）
- **关联**：`docs/05_INTEGRATION.md`、`docs/06_WORKBENCH.md`、`docs/08_DELIVERY_AND_TESTS.md`、[ADR-006](006-algorithm-c-abi.md)、[ADR-007](007-dynamic-algorithm-loading.md)、[ADR-018](018-graphical-workbench-main-workspace.md)

## 背景

核心已实现 C ABI v1 适配层与跨平台动态库加载/暂停期原子热重载（`DynamicAlgorithm`），但图形工作台无法选择/加载外部算法共享库、观察真实运行错误、触发重载或查看插件返回的指令与 DebugOutput。`docs/06_WORKBENCH.md` 算法工作区要求加载/重载、运行错误、参数与中间结果可见，首版允许外部 IDE 修改加工作台 Reload 流程。

## 决策

1. **CLI 导入**：新增 `--algorithm-plugin=<shared-library>` 与 `--page=main|model|algorithm`；未提供插件时为 `NOT CONFIGURED`，加载/初始化失败为 `ERROR` 并显示具体原因。
2. **`AlgorithmWorkspace`（`src/workbench_ui/algorithm_workspace.hpp/.cpp`）**：
   - 通过现有 `DynamicAlgorithm` 加载实现 `fogre_algorithm_get_ops_v1` 的 C ABI v1 共享库并调用 `on_init()`；不复制 ABI 加载/重载逻辑。
   - `reload()` 支持失败安全热重载：`DynamicAlgorithm::reload()` 失败时保留旧插件继续可用，并在状态中记录 `reload_error`；初始加载失败进入 `ERROR`，清空结果。
   - `run_on_frame(Frame const&)` 对最新已交付观测帧同步执行真实 `on_step`，记录 PC 墙钟耗时、真实 `DebugOutput` 文本/检测框、命令意图（speed mps / steering kind / steering value）、源帧 `frame_id/session_generation` 与 stale 判定；不伪造输出、不修改仿真世界。
   - `state_json()` 输出状态/错误、ABI 版本、插件文件名（不输出绝对路径）、reload/attempt/success 计数、真实耗时、命令、文本/检测框与帧绑定。
3. **图形界面**：
   - 新增 Algorithm Workspace 页面（主界面 `Algo` 按钮/快捷键 `A`，`Main` 返回；Model 页面 `Main` 语义修正为 go_main，快捷键 `M` 切换模型页）。
   - 模型页与算法页控件：Main、Reload、Run、Auto-run 开关；`F7` 根据当前页面触发对应 Run，`F8` 触发对应 Reload。
   - 算法页左侧显示最新已交付观测源帧，仅当插件结果帧 id/generation 匹配时叠加检测框，否则显示 stale 且不叠加；右侧显示 C ABI v1/插件状态/重载错误/加载错误，以及结果面板（绑定帧、真实耗时、stale、命令意图、DebugOutput 文本与检测框）。
   - 算法工作区为独立观察面板：不替换运行时主算法，运行时仍为 `DemoVisionAlgorithm`；C ABI v1 不包含中间图像缓冲，界面如实仅展示文本/检测框/命令结果，不伪造中间图像。
4. **自动验证**：
   - `--page=algorithm` 自动模式在物理步后先执行一次 `reload()`（覆盖热重载路径）再对最新已交付帧运行插件，导出 UI 截图、`workbench_state.json`、`algorithm_state.json`、`model_state.json` 与实验日志。
   - 新增 `tools/poc/verify_algorithm_workspace.py` 覆盖 ready（test plugin A）、ERROR（bad ABI 插件、缺失插件）与 NOT CONFIGURED 路径，校验真实插件文本、命令意图、帧绑定/stale、耗时、错误状态无成功结果等。

## 后果与限制

- 工作台可加载并热重载外部 C ABI v1 算法库，真实展示插件命令与调试输出，失败路径（坏 ABI/缺失库）明确报错且不伪造结果。
- 已知限制（如实保留）：
  - 算法工作区是观察面板，不把插件切换为运行时主算法；热重载失败回退保留旧插件的行为由核心 `core.dynamic_algorithm` 单测覆盖，工作台自动验证覆盖成功 reload 路径；
  - C ABI v1 无中间图像缓冲，算法页不显示中间图像；
  - 交互式 `A`/`M`、`F7`/`F8` 与 Auto-run 未做自动化键鼠驱动测试（自动模式覆盖页面绘制、重载、运行与状态导出；按钮/快捷键调用同一 API）；
  - 不内置代码编辑器或构建系统，仍采用外部 IDE/构建 + 工作台 Reload 流程；
  - Linux/WSL 图形工作台 NOT RUN；光学/车辆仍未标定；A11/A12 保持 BLOCKED。
