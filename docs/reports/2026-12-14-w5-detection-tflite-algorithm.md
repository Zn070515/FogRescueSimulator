# 2026-12-14 W5 ModelProfile v2 检测、letterbox 与 TfliteModelAlgorithm 验证报告

关联：`docs/05_INTEGRATION.md`、`docs/08_DELIVERY_AND_TESTS.md`（W5、A08）、[ADR-009](../adr/009-model-profile-and-preprocess.md)、[ADR-014](../adr/014-model-profile-v2-detection-tflite-algorithm.md)

## 1. 交付内容

| 模块 | 文件 | 说明 |
|---|---|---|
| ModelProfile v2 | `include/fogrescue/core/model_profile.hpp`、`src/core/model_profile.cpp` | 兼容 v1；v2 支持 `letterbox`、`task: detection`、`yolo_grid` 检测参数（anchors、objectness/NMS/分数阈值、max_detections、无效框过滤）严格校验 |
| letterbox 预处理 | `include/fogrescue/core/image_preprocess.hpp`、`src/core/image_preprocess.cpp` | `compute_letterbox_transform` 坐标映射；`preprocess_frame` 支持等比缩放居中填充（nearest/bilinear）与 pad 值归一化 |
| YOLO 网格解码/NMS | `include/fogrescue/core/detection.hpp`、`src/core/detection.cpp` | sigmoid/exp 解码、letterbox 原图坐标还原、objectness/分数阈值、可选无效框过滤、逐类贪心 NMS、`iou_xywh`、参数/尺寸严格校验 |
| TFLite 算法适配 | `include/fogrescue/algorithms/tflite_model_algorithm.hpp`、`src/algorithms/tflite_model_algorithm.cpp` | Profile 与模型形状/名称/dtype/量化校验、输入 float32→int8/uint8/float32 量化字节、输出 dequantize、分类 softmax 与检测 DebugOutput、帧绑定、错误反馈 |
| LiteRT 元数据 | `include/fogrescue/core/litert_model.hpp`、`src/core/litert_model.cpp` | `LiteRtTensorInfo` 增加张量名称（`LiteRtGetTensorName`），供 Profile/模型名称校验 |
| 示例与夹具 | `config/models/yolo_grid_detection.example.json`、`tests/models/tiny_tflite_classifier.tflite`（2,324 bytes）、`tools/poc/generate_tiny_tflite_classifier.py` | 5 类 mybike 检测 Profile 示例；float32 TFLite 2 类分类模型（蓝/红，logits `[b-r, r-b]*4`） |
| 测试 | `tests/test_detection.cpp`、`tests/test_model_profile.cpp`、`tests/test_tflite_model_algorithm.cpp` | IoU/letterbox/预处理填充/单格解码/逐类 NMS/最小框过滤；v2 合法/非法 Profile；真实 TFLite 分类推理与可选 mybike 检测推理 smoke |

## 2. 执行结果

- Windows MSVC Debug（warnings-as-errors，本地配置 ONNX Runtime 1.32.0、LiteRT 2.4.1 与本地 mybike 检测模型路径）：
  - `ctest --preset windows-msvc-debug`：**25/25 tests passed**。
  - `core.detection`：**PASS（55 checks）**，包含：
    - letterbox 320×240→160×160（scale 0.5、pad_y 20）与竖图/非 letterbox 映射；
    - letterbox 预处理 4×2→4×4 上下填充行归一化值与活动行 RGB 值；
    - 单格 YOLO 解码 box `x=0.5, y=-0.5, w=4, h=6`、score `0.25×2 类`；
    - objectness 阈值过滤、逐类 NMS（同框同类抑制、异类保留）、letterbox 回映 `x=0,y=1,w=20,h=8`、大小阈值过滤、非法尺寸报错。
  - `core.model_profile`：**PASS（104 checks）**，包含 v2 检测示例文件加载、anchors/阈值/letterbox 字段、v1 拒绝新字段与检测任务、v2 缺 detection/错误 format/越界阈值/非法 anchors 拒绝等。
  - `core.tflite_model_algorithm`：**PASS（30 checks）**，使用仓库内 `tiny_tflite_classifier.tflite` 真实推理：
    - 蓝色帧 → `label=blue`（置信度 > 0.9，全帧 DebugDetection），红色帧 → `label=red`，源帧绑定与 `frames_processed` 计数正确；
    - 非方帧 letterbox 分类路径正确；无帧返回 `no_frame`；reset 清空计数；
    - Profile 形状/输出契约/名称不匹配显式抛 `ModelProfileError`；
    - 本地配置 mybike 5 类检测模型时，`yolo_grid_detection.example.json` 真实加载并完成 32×24 帧检测推理（`task=detection`，无 `model_error`，检测值有限）。
- WSL Linux GCC Sanitizer（`linux-gcc-sanitize`，ASan+UBSan+LSan + warnings-as-errors）：
  - **21 passed，4 skipped**（ONNX ×2、LiteRT ×2 因本地 Linux 缺运行库/模型跳过），无 sanitizer 报告。
- `tools/lint_cpp.py`、clang-format、`tools/check_docs.py`、`tools/verify_baseline.py`：提交前运行并 PASS。

## 3. 已知限制与未完成项

- 检测后处理仅支持单头 `yolo_grid` NHWC 输出；ONNX 检测/分割、多输出/多头检测尚未实现。
- 检测模型输出量化仅支持 per-tensor；解码精度与阈值依赖 Profile，尚未在真实拍摄图像上与参考实现做数值精度对比（仅与独立 Python 解码公式逻辑一致并通过单元测试）。
- `yolo_grid_detection.example.json` 的输入归一化（0..255→0..1）为示例配置；实际板端训练预处理若有差异需调整 Profile，未宣称精度标定。
- 模型工作区图形界面与 W4 图形工作台尚未实现；A11/A12 仍 BLOCKED/未标定。
