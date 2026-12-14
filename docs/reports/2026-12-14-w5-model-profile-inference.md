# 2026-12-14 W5 ModelProfile、预处理与分类模型推理适配验证报告

关联：`docs/05_INTEGRATION.md`、`docs/08_DELIVERY_AND_TESTS.md`（W5/A08）、[ADR-008](../adr/008-onnx-model-backend.md)、[ADR-009](../adr/009-model-profile-and-preprocess.md)

## 1. 外部实践调研结论（已落到实现）

- **时序与帧绑定**（参考 CARLA Synchrony and time-step）：固定步长与帧时间戳对齐是观测可复现的基础；模型调试输出必须绑定源帧 `frame_id`、`session_generation`，不能混用其他时刻真值。
- **预处理合同**（参考 ONNX 视觉部署实践）：RGB/BGR、mean/std、resize 方式必须显式配置并严格校验；不从 tensor shape 猜测布局/任务；缺少配置显式失败；分类 logits 使用减最大值的稳定 softmax；用解析测试与 Python 参考输出对照验证。

## 2. 新增内容

| 模块 | 文件 | 能力 |
|---|---|---|
| ModelProfile | `include/fogrescue/core/model_profile.hpp`、`src/core/model_profile.cpp` | schema_version 1 严格 JSON 解析：任务 `classification`、输入/输出名、输入形状 4 维、layout `nchw`/`nhwc`、color_order `rgb`/`bgr`、resize `nearest`/`bilinear`、normalize `scale/mean/std`、labels、confidence_threshold；非法字段、未知字段、任务不支持、形状/布局冲突、范围错误均抛 `ModelProfileError` |
| 图像预处理 | `include/fogrescue/core/image_preprocess.hpp`、`src/core/image_preprocess.cpp` | `preprocess_frame(frame, profile)`：RGB8/BGR8/GRAY8 输入，按配置转换通道顺序、nearest/bilinear（中心对齐）resize、`(raw*scale-mean)/std` 归一化，输出 NCHW/NHWC float32 tensor |
| 分类推理算法 | `include/fogrescue/algorithms/onnx_model_algorithm.hpp`、`src/algorithms/onnx_model_algorithm.cpp` | `OnnxModelAlgorithm` 实现 `IAlgorithm`：构造时校验 profile 与模型输入/输出名、输入形状、分类输出 `[1, num_labels]`；`on_step` 仅消费 `ObservationBundle.frame` 像素，执行预处理→真实 ONNX Runtime 推理→稳定 softmax→top-1；`DebugOutput` 绑定源帧 `frame_id`/`session_generation`，输出标签/置信度文字，达到阈值时输出全帧检测框；失败返回错误状态与 `model_error` 文本，不产生假检测 |
| 示例配置与测试模型 | `config/models/tiny_color_classifier.json`、`tools/poc/generate_tiny_color_model.py`、`tests/models/tiny_color_classifier.onnx` | 294 bytes 分类 ONNX 模型（opset 13：`images float[1,3,8,8]` → ReduceMean → MatMul → `logits float[1,2]`），Python ONNX Runtime 1.32.0 参考：纯蓝输入 softmax 约 `[1.0, 0]`、纯红输入约 `[0, 1.0]` |

## 3. 新增测试

| CTest 名称 | 测试文件 | 覆盖验收点 |
|---|---|---|
| `core.model_profile` | `tests/test_model_profile.cpp` | 合法 profile 解析与示例文件加载；schema 版本（含环绕整数）、未知任务/字段、布局与形状冲突、归一化非法、空 labels、阈值越界拒绝；NCHW/NHWC 排布、RGB/BGR 转换、Gray8 复制、nearest 4× 复制、bilinear 2×2→1×1 平均、归一化公式的解析断言 |
| `core.onnx_model_algorithm` | `tests/test_onnx_model_algorithm.cpp` | 稳定 softmax（大 logits 无溢出、偏斜 logits）；缺失模型/输入名不匹配/输入形状不匹配构造拒绝；蓝色 RGB 帧真实推理为 `blue` 且检测框全帧、`DebugOutput.matches_frame` 为真；红色帧变化输入输出变为 `red`；BGR8 源帧按 profile 转换后仍识别为 `red`；高阈值抑制检测但仍报告真实 top-1 标签；无帧 bundle 与 reset 计数；无 ONNX Runtime 运行库时返回 77 标记 `Skipped` |

## 4. 执行结果

- **Windows MSVC Debug（配置本地 ONNX Runtime 1.32.0）**：`pwsh -NoProfile -File tools/build.ps1` → **20/20 tests passed**（`core.onnx_model`、`core.onnx_model_algorithm` 真实推理通过）。
- **WSL Linux GCC Debug（无 ONNX Runtime 运行库）**：`pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-debug` → **18 passed, 2 skipped**（两个 ONNX 推理测试如实标记 `Skipped`）。
- `clang-format --dry-run --Werror` 与 Python 语法检查通过。

## 5. 已知不足与未完成项

- 仅支持分类任务单输入/单输出 float32 固定形状模型；检测/分割、letterbox 与框坐标反变换、NMS、多输出解码、INT8/FP16、GPU 后端尚未实现。
- 预处理当前仅支持 nearest/bilinear 直接 resize，未实现 letterbox；接入检测模型时需显式扩展 profile 字段并测试反变换。
- 预处理尚无用户友好调试导出（如输入 tensor dump / Python 对照脚本）；当前通过解析断言与合成帧分类测试验证。
- Linux/WSL 真实 ONNX Runtime 运行未验证（缺运行库）；图形化模型工作区（W4/W5 UI）与车辆运动闭环（W6/A11/A12）仍未完成。
