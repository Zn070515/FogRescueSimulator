# ADR-014: ModelProfile v2 检测/letterbox 与 TfliteModelAlgorithm

- **日期**：2026-12-14
- **状态**：Accepted（W5 检测与 TFLite 算法适配切片）
- **关联**：`docs/05_INTEGRATION.md`、`docs/08_DELIVERY_AND_TESTS.md`（W5、A08）、[ADR-009](009-model-profile-and-preprocess.md)、[ADR-012](012-litert-arbitrary-legal-models.md)

## 背景

W5/A08 需要把真实模型导入推进到“观察帧 → Profile 预处理 → 真实推理 → 结构化中间结果/检测框”的完整链路，并覆盖团队真实使用的单头 YOLO 网格 INT8 TFLite 模型（输入 `[1,160,160,3]` int8、输出 `[1,20,20,30]` int8、5 类、3 anchors）。原有 `ModelProfile` schema v1 仅支持分类与拉伸 resize，缺少 letterbox、量化张量转换、YOLO 网格解码/NMS 与 TFLite 算法适配。

## 决策

1. **ModelProfile schema v2（保持 v1 兼容）**：
   - schema_version 2 新增可选 `letterbox: {enabled, pad_value[0..255]}`（默认关闭）；
   - 新增 `task: "detection"`，要求 `detection` 对象：`format: "yolo_grid"`、非空 `anchors`（每项 2 个正数，最多 64）、`objectness_threshold`、`nms_iou_threshold`、`max_detections`（1..1024），可选 `min_box_size_px >= 0`、`filter_invalid_boxes`；
   - 严格字段校验与 v1 不兼容新字段；分类任务出现 `detection` 报错；检测任务缺失 `detection` 报错。
2. **图像预处理 letterbox**：
   - `compute_letterbox_transform()` 给出源/模型像素坐标映射（等比缩放 + 居中填充，或拉伸）；
   - `preprocess_frame()` 在 letterbox 启用时按像素中心映射采样（nearest/bilinear），活动区域外填充 `pad_value` 并按通道归一化；非 letterbox 路径保持既有行为。
3. **YOLO 网格后处理（`core/detection`）**：
   - `decode_yolo_grid_detections()` 接收 dequantize 后的 `[grid_h, grid_w, anchors, 5+num_classes]`；
   - 激活：中心/objectness/类别 sigmoid，宽高 `anchor * exp(tw/th)`；中心/尺寸经 `LetterboxTransform` 映射回原图；
   - 过滤：objectness 阈值、可选无效框/最小框过滤、分数阈值；**逐类贪心 NMS**、最终按分数排序截断 `max_detections`；输出 `DetectedObject`（类别索引、置信度、原图 x/y/width/height）；
   - 提供 `iou_xywh()` 与参数/输出尺寸严格校验。
4. **`TfliteModelAlgorithm`（`algorithms`）**：
   - 构造时校验单输入/单输出、Profile 与模型形状/名称/元素类型/量化合同；必要时按 Profile `input_shape` resize 动态输入；分类要求输出 `[1, num_labels]`，检测要求输出 `[1, grid_h, grid_w, anchors*(5+labels)]`；
   - 预处理 float32 张量按模型输入 dtype/量化参数转换为 float32/int8/uint8 原始字节（per-tensor scale/zero_point，显式舍入与饱和截断）；推理后用模型输出量化参数 dequantize；
   - 分类使用稳定 softmax 与置信度阈值生成全帧 `DebugDetection`；检测调用 YOLO 解码，生成映射回原图坐标的 `DebugDetection`；`DebugOutput` 始终绑定源 `frame_id`；
   - 无帧返回 `no_frame`；运行异常返回 `AlgorithmStatus::kError` 并写入 `model_error:` 文本，不跨边界传播；不读取任何场景真值。
5. **夹具与示例**：
   - `config/models/yolo_grid_detection.example.json` 给出 mybike 5 类模型的 v2 检测 Profile（NHWC 160×160、letterbox、anchors `8,9/14,16/25,26`、类别表、阈值）；
   - 仓库内新增 `tests/models/tiny_tflite_classifier.tflite`（2,324 bytes）与生成脚本 `tools/poc/generate_tiny_tflite_classifier.py`，用于真实 TFLite 分类链路测试；本地 mybike 检测模型作为可选环境变量验证真实检测推理路径。

## 后果与验证

- 现有 v1 分类 Profile 与 ONNX 路径保持兼容；v2 支持检测与 letterbox，并新增 TFLite 分类/检测算法适配。
- 本地验证见 `docs/reports/2026-12-14-w5-detection-tflite-algorithm.md`：Windows 25/25 tests passed（`core.detection` 55 checks、`core.model_profile` 104 checks、`core.tflite_model_algorithm` 30 checks）；WSL Sanitizer 21 passed，4 skipped。
- 已知限制：检测仅支持单头 `yolo_grid` NHWC 输出；尚未实现 ONNX 检测后处理、分割任务、多标签/多输出检测；YOLO 解码参数与 mybike 配置一致但未在实拍图上做精度评估；模型工作区图形界面仍待 W4 后续。
