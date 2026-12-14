# config/

运行时配置目录，用于场景、实验规则、标定参数与模型 Profile 等版本化配置。

- `scenes/demo_fog_rescue.json`：示例场景（schema v1，`status: experimental_not_official`，非官方规则），由 `core::scene` 加载并用于渲染与闭环演示。
- `models/tiny_color_classifier.json`：ONNX 分类测试模型的 `ModelProfile`（schema v1），描述 layout、color_order、resize、normalize、labels 与 confidence_threshold。
- `models/yolo_grid_detection.example.json`：单头 YOLO 网格 5 类检测 TFLite 模型的 `ModelProfile` 示例（schema v2，NHWC 160×160、letterbox、anchors/阈值、逐类 NMS 参数；未做实拍精度标定）。
- `missions/demo_fog_rescue_experimental.json`：实验任务事件规则示例（schema v1，`status: experimental_not_official`，进入/停留/离开雾区与超时事件；非官方计分/判罚规则）。

未标定的样例草案位于 [`../spec/README.md`](../spec/README.md)。所有未实测参数必须以 `null` 或显式 `UNCALIBRATED` 标记，不得默认为零或表述为官方数据。
