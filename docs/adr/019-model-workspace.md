# ADR-019: 模型工作区（真实模型导入与推理观察）

- **日期**：2026-12-14
- **状态**：Accepted（模型观察面板；暂不替换运行时主算法）
- **关联**：`docs/05_INTEGRATION.md`、`docs/06_WORKBENCH.md`、`docs/08_DELIVERY_AND_TESTS.md`、[ADR-013](013-workbench-core-experiment-log.md)、[ADR-018](018-graphical-workbench-main-workspace.md)

## 背景

正式推理后端（ONNX Runtime / LiteRT）与 `ModelProfile` 已有核心切片，但图形工作台只能运行内置 `DemoVisionAlgorithm`，缺少“导入已有模型、对真实观测帧执行真实推理并展示实际输入/输出/耗时/错误”的界面。需求 R05 要求支持已有模型直接导入与真实推理展示，且无效模型不得显示为运行成功。

## 决策

1. **模型导入配置（CLI）**：
   - 新增 `--model-backend=onnx|tflite`、`--model-profile=<json>`、`--model-path=<model>`、`--ort-library=<path>`、`--litert-library=<path>`（缺省回退环境变量 `FOGRE_ORT_LIBRARY` / `FOGRE_LITERT_LIBRARY`）、`--page=main|model`。
   - 未提供任何模型参数 → `NOT CONFIGURED`；部分参数、运行库缺失、Profile 错误、坏模型、后端不支持任务 → `ERROR` 并显示具体原因；不把错误状态显示为成功。
2. **复用现有算法为推理唯一事实来源**：
   - ONNX 使用 `OnnxModelAlgorithm`，TFLite 使用 `TfliteModelAlgorithm`；工作区不复制预处理/量化/后处理逻辑。
   - `OnnxModelAlgorithm` 新增非破坏性 `last_classification()` 访问器（复用既有 `ClassificationOutput`），返回真实 softmax 概率；在重置、空帧或错误时清空。
   - 仓库新增 TFLite 分类夹具 Profile `config/models/tiny_tflite_classifier.json` 并纳入 `core.model_profile` 校验。
3. **`ModelWorkspace`（`src/workbench_ui/model_workspace.hpp/.cpp`）**：
   - `reload()` 先销毁旧后端并调用 `on_shutdown()`，重新读取 Profile 并构造后端；失败捕获为 `ERROR` 并清空旧结果/预览，避免残留上次成功结果。
   - `run_on_frame(Frame const&)` 同步执行真实 `on_step` 并记录 PC 墙钟耗时（含预处理/量化/推理/后处理；不含加载与预览生成）；记录真实文本结果、检测框、ONNX 概率、源帧 `frame_id` 与 `session_generation`、attempt/success 计数。
   - 预处理预览严格由实际输入 tensor 反演：`orig=(value*std[c]+mean[c])/scale`，按 NCHW/NHWC 取通道并按 RGB/BGR 还原显示；无 tensor 或失败时仅标注不可用。
   - `state_json()` 输出状态/错误、Profile/tensor 元数据、runtime 版本（不输出运行库绝对路径）、运行计数、真实耗时、帧绑定与 stale 判定、文本/检测框/概率/预览尺寸。
4. **界面集成**：
   - 工作台新增 Model Workspace 页面（按钮 `Model` / `Main`、快捷键 `M`），模型页提供 `Reload`（F8）、`Run`（F7）、`Auto-run` 开关。
   - 左侧显示最新已交付观测源帧（仅结果帧 id/generation 匹配时叠加检测框，否则显示 stale 且不叠加）与预处理 tensor 预览（点采样显示网格）；右侧显示模型信息/状态（READY 绿 / ERROR 红 / NOT CONFIGURED 黄、错误换行显示、tensor 元数据）与结果面板（绑定帧、真实耗时、stale、文本、ONNX 概率条、检测框/TFLite 标签结果）。
   - 所有推理/重载/切换动作走 `UiActions` 在绘制外执行；新增预览纹理在绘制前上传、`CloseWindow` 前释放；推理失败清空旧成功结果。
   - 模型工作区为独立观察面板：不替换运行时算法、不修改仿真指令/世界状态；运行时算法仍为 `DemoVisionAlgorithm`，模型信息写入独立 `model_state.json`。
5. **自动验证**：
   - 自动模式 `--page=model` 在物理步后执行一次 `reload()` 并对最新已交付帧运行真实推理，导出 UI 截图、`workbench_state.json`、`model_state.json` 与实验 JSON/CSV。
   - 新增 `tools/poc/verify_model_workspace.py` 覆盖 READY（ONNX/TFLite）、ERROR（缺失模型、不支持 ONNX detection Profile）与 NOT CONFIGURED 路径，校验真实概率和、文本、tensor 元数据、帧绑定、预览尺寸、错误状态无成功结果等。运行库路径只通过命令行/环境变量提供，不写入仓库或报告。

## 后果与限制

- 图形工作台可直接导入现有 ONNX/TFLite 模型并对真实观测帧执行真实推理，成功/失败/未配置三路径均经真实离屏截图与状态/实验校验。
- 已知限制（如实保留）：
  - ONNX 后端仅支持单输入单输出 float32 classification；detection Profile 显式报错；
  - TFLite 分类暂不单独暴露完整概率向量，展示真实文本/标签/置信度/检测框与 tensor 元数据；
  - 模型工作区不替换运行时算法，仅用于导入观察与真实推理展示；
  - 交互式 M/F7/F8 与 Auto-run 未做自动化键鼠驱动测试（自动模式覆盖页面绘制、重载、推理与状态导出；按钮/快捷键调用同一 API）；
  - Linux/WSL 图形工作台 NOT RUN；光学/车辆仍未标定；A11/A12 保持 BLOCKED；
  - 不实现训练、数据集、标注、模型转换或量化生产。
