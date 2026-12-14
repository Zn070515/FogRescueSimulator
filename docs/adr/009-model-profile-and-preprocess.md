# ADR-009: ModelProfile 合同、图像预处理与分类推理适配

- **日期**：2026-12-14
- **状态**：Accepted（首版分类任务）
- **关联**：`docs/05_INTEGRATION.md`（ModelProfile、真实模型导入）、`docs/08_DELIVERY_AND_TESTS.md`（W5/A08）、[ADR-005](005-algorithm-isolation-and-sync-mode.md)、[ADR-008](008-onnx-model-backend.md)

## 背景与外部实践调研

在补齐首版 ONNX 推理切片时参考了两类成熟实践：

1. **仿真时序一致性（CARLA Synchrony and time-step）**：固定时间步长与同步模式是传感器数据可复现的基础，传感器时间戳来自服务器时钟并与固定步长对齐；GPU 传感器可能滞后若干帧，需要按帧对齐等待。对本项目的启示：算法输入必须保留 `capture_time_ns`/`delivery_time_ns`/`frame_id`/`session_generation`，模型输出叠加必须绑定源帧 `frame_id`，不得混用其他时刻真值或伪造检测框。
2. **ONNX 视觉部署实践（OpenVisionFlow、Ultralytics 部署讨论等）**：
   - 预处理是精度错误高发区：RGB/BGR 通道顺序、mean/std、resize/letterbox 必须显式配置并记录映射参数；不同任务（分类直接 resize、检测 letterbox）不能混用。
   - 不得从 tensor shape 猜测模型布局/任务；需要显式声明 `layout`、通道顺序、标签和后处理参数。
   - 分类模型输出为 logits，softmax 应减去最大值保证数值稳定；阈值判断不得对概率重复 sigmoid。
   - 缺少配置应显式失败而非静默使用默认值；需要解析级测试（analytic + Python 参考输出对照）。

## 决策

1. **ModelProfile JSON（schema_version 1）**：`include/fogrescue/core/model_profile.hpp` 定义并严格校验：
   - 必填：`schema_version=1`（宽整型比较）、`id`、`task`（当前仅 `classification`，其他任务显式拒绝）、`input_name`、`output_name`、`input_shape`（4 维，`[1,3,H,W]` 或 `[1,H,W,3]`）、`layout`（`nchw`/`nhwc`）、`color_order`（`rgb`/`bgr`）、`resize`（`nearest`/`bilinear`）、`normalize`（`scale>0`、`mean[3]`、`std[3]>0`）、`labels`（非空）、`confidence_threshold`（`[0,1]`）。
   - 非法 JSON、未知字段、缺失/范围错误、布局与形状不匹配均抛带字段路径的 `ModelProfileError`；示例配置位于 `config/models/tiny_color_classifier.json`。
2. **图像预处理**：`include/fogrescue/core/image_preprocess.hpp` 提供 `preprocess_frame(frame, profile)`：
   - 支持 RGB8/BGR8/GRAY8 帧输入；按 profile 的 `color_order` 转换通道顺序；
   - 支持 nearest 与 bilinear（中心对齐公式）resize；
   - 归一化公式 `(raw * scale - mean[c]) / std[c]`；支持 NCHW/NHWC 输出排布。
3. **模型推理算法适配**：`include/fogrescue/algorithms/onnx_model_algorithm.hpp` 的 `OnnxModelAlgorithm` 实现 `IAlgorithm`：
   - 构造时加载 `OnnxModel` 并校验 profile 输入/输出名称、输入形状与分类输出 `[1, num_labels]` 合同；
   - `on_step` 仅读取 `ObservationBundle.frame` 像素，执行预处理→真实 ONNX Runtime 推理→稳定 softmax→top-1；
   - `DebugOutput` 通过 `make_debug_output(frame)` 绑定源帧 `frame_id`/`session_generation`，输出真实标签与置信度文字；置信度达到 `confidence_threshold` 时输出全帧检测框；不输出伪造指令，不读取世界真值；
   - 预处理/推理失败返回错误状态并在调试文本记录 `model_error`，不产生假检测。
4. **测试模型**：`tools/poc/generate_tiny_color_model.py` 生成 294 bytes `tests/models/tiny_color_classifier.onnx`（opset 13：输入 `float[1,3,8,8]` → ReduceMean → MatMul 固定权重 → logits `float[1,2]`），已用 Python ONNX Runtime 1.32.0 核对蓝/红输入的 logits 与标签。

## 后果与限制

- 当前仅支持分类任务的单输入/单输出 float32 固定形状模型；检测/分割任务、letterbox 坐标反变换、NMS、多输出解码与 GPU 后端尚未实现，后续按任务扩展 profile 并保持版本化。
- 预处理目前仅支持 nearest/bilinear 等比例直接 resize，不包含 letterbox；若后续接入检测模型需显式增加 letterbox 字段并测试参数字典/反变换。
- 推理仍需外部提供 ONNX Runtime 共享库；缺少运行库时相关测试标记 `Skipped`，不得伪装推理成功。
- 交叉验证通过对预处理张量的解析断言与固定/变化合成帧的分类结果完成；尚未在 Linux 真实运行 ONNX Runtime，也未接入图形化模型工作区或车辆闭环。

## 参考

- CARLA 时序文档：https://carla.readthedocs.io/en/latest/adv_synchrony_timestep/
- OpenVisionFlow ONNX Runtime 能力评估与接入路线：https://atomgit.com/hunyuan2026/OpenVisionFlow
- Ultralytics C++ ONNX 分类讨论：https://github.com/ultralytics/ultralytics/issues/13337
