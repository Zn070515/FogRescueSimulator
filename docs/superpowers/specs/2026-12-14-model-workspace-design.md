# 模型工作区设计规格

- **日期**：2026-12-14
- **状态**：Accepted（设计经用户确认并完成两轮自审修订）
- **关联**：`docs/05_INTEGRATION.md`、`docs/06_WORKBENCH.md`、`docs/08_DELIVERY_AND_TESTS.md`、[ADR-013](../../adr/013-workbench-core-experiment-log.md)、[ADR-018](../../adr/018-graphical-workbench-main-workspace.md)

## 1. 目标与边界

- 在 `fogrescue_workbench_gui` 中新增独立 **Model Workspace** 页面，导入已有 `ModelProfile` + 模型文件，对最新已交付观测帧执行真实推理并展示真实输入预处理、结果、耗时与错误。
- 模型工作区是观察面板：不替换主算法、不修改仿真指令/世界状态；实验元数据中的运行时算法仍为 `DemoVisionAlgorithm`（`model_id=none`），模型状态写入独立 `model_state.json`。
- 不实现训练、数据集、标注、模型转换或量化生产；ONNX 后端仅支持单输入单输出 float32 classification，不支持的 detection 显式报错；TFLite 复用现有 `TfliteModelAlgorithm` 支持的 classification/`yolo_grid` detection。
- 无效 Profile、缺失/损坏模型、缺失运行库、不支持任务必须进入 `ERROR` 并显示错误原因，清空旧成功结果，绝不显示为成功或伪造输出。

## 2. 模型导入 CLI

- `--model-backend=onnx|tflite`
- `--model-profile=<json>`
- `--model-path=<model>`
- `--ort-library=<path>` / `--litert-library=<path>`（缺省回退 `FOGRE_ORT_LIBRARY` / `FOGRE_LITERT_LIBRARY`）
- `--page=main|model` 初始页面（默认 main；交互 `M` 切换）。
- 未提供任何模型参数 → `NOT CONFIGURED`，工作台正常运行；部分参数或不支持后端 → `ERROR` 并给出具体原因。

## 3. 推理与结果模型

- 复用现有算法实现为唯一事实来源：
  - ONNX：`OnnxModelAlgorithm`；新增非破坏性 `last_classification()` 返回 `std::optional<ClassificationOutput> const&`（完整真实概率向量，复用既有 `ClassificationOutput`），`on_reset`/失败清空。
  - TFLite：`TfliteModelAlgorithm`（classfication / yolo_grid detection、量化支持），读取 `profile()` 与 `model()` tensor 元数据。
- `ModelWorkspace`（`src/workbench_ui/model_workspace.hpp/.cpp`）：
  - `reload()`：先 `on_shutdown()` 并销毁旧后端，再重新加载 Profile/后端；任何异常转为 `ERROR`，清空结果与预览。
  - `run_on_frame(core::Frame const&)`：同步调用真实 `on_step`，测量真实墙钟 `wall_ms`（含预处理/量化/后端推理/后处理；不含加载和预览生成），记录 `attempt_count/success_count`、文本结果、检测框、ONNX 概率、源帧 `frame_id/session_generation`。
  - 预处理预览：对实际 `preprocess_frame(frame, profile)` tensor 反演 `orig=(value*std[c]+mean[c])/scale`，按 layout 取通道并按 color_order（RGB/BGR）还原为显示 RGB，输出模型输入尺寸预览图；失败或 tensor 尺寸异常时仅标注不可用。
  - `export_state_json()`：状态/错误/后端/Profile 信息/tensor 元数据/runtime version/运行计数/真实耗时/源帧绑定/stale/文本/检测框/概率/预览尺寸。
- 结果代际与 stale：结果绑定 `frame_id + session_generation`；源面板只显示最新已交付帧，结果与当前帧匹配时才叠加检测框，否则显示 stale 且不把旧框画到新帧。

## 4. 界面集成

- 主工作区控件新增 `Model` 按钮；模型页控件提供 `Main`、`Reload`（F8）、`Run`（F7）、`Auto-run` 开关；快捷键 `M` 切换页面。
- 模型页布局：
  - 左列：最新已交付观测源帧（frame id/generation、stale、匹配检测框）；预处理输入 tensor 预览（点采样显示网格）。
  - 右列：控制栏；模型信息面板（READY/ERROR/NOT CONFIGURED 状态色、后端、Profile id/task/输入形状/布局/颜色/标签/阈值/letterbox/detection 摘要、模型文件名、runtime version、tensor 元数据、换行错误信息）；结果面板（绑定帧、真实 wall_ms、stale、文本结果、ONNX 概率条、检测框列表或 TFLite 标签/置信度；无结果显示提示）。
- Auto-run 默认关；开启后仅当新已交付观测帧且模型 READY 时自动推理；所有推理/重载/切换动作走 `UiActions` 在绘制外执行；新增预览 `TextureSlot` 在 `BeginDrawing` 前上传、`CloseWindow` 前释放；长文本裁剪/换行；1280×720 小窗口布局可用。
- 顶部继续显示 `SYNTHETIC`、车辆/光学未标定等徽标。

## 5. 验证与文档

- 仓库新增 TFLite 分类夹具 Profile `config/models/tiny_tflite_classifier.json`，并在 `core.model_profile` 校验其可加载。
- `core.onnx_model_algorithm` 补充 `last_classification()` 测试（概率数量/和、标签一致、reset/错误清空）。
- 自动模式 `--page=model`：物理步后先 `reload()` 再对最新已交付帧执行真实推理，导出 `workbench.png`、`workbench_state.json`、`model_state.json` 与实验日志；新增 `tools/poc/verify_model_workspace.py` 覆盖：
  - ONNX classification READY（真实概率和为 1、文本/耗时/帧绑定/预览/tensor 信息）；
  - TFLite classification READY（真实文本含 task/label、tensor 元数据、预览/帧绑定）；
  - ERROR（缺失/损坏模型或不支持任务）：状态 error、错误非空、无成功结果、无预览；
  - NOT CONFIGURED：状态 not_configured、主工作台正常。
- 运行库路径仅通过 CLI/环境变量占位提供，脚本/文档/报告不含个人路径；默认核心构建/CI 不引入 raylib 或模型运行库。
- 追加 ADR-019 与验证报告，更新 README/docs 索引；记录 Linux GUI NOT RUN、ONNX detection 显式不支持、TFLite 暂不单独暴露概率向量、运行时算法不切换、A11/A12 BLOCKED。
