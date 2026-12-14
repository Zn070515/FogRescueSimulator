# 2026-12-14 W5 复杂 TFLite 模型（LiteRT 后端）导入与推理验证报告

关联：`docs/05_INTEGRATION.md`、`docs/08_DELIVERY_AND_TESTS.md`（W5/A08）、[ADR-008](../adr/008-onnx-model-backend.md)、[ADR-011](../adr/011-litert-tflite-backend.md)

## 1. 调研对象：mybike 复杂 TFLite 模型

用户本地 `mybike` 项目（不在本仓库内）中存在更复杂的 TFLite 模型。经检查与实测（只读）：

| 项 | 基础模型 `yolo3_5class_distill_clean_final.tflite` | `*_with_post_processing.tflite` |
|---|---|---|
| 大小 | 145,480 bytes | 146,352 bytes |
| 输入 | `int8 [1,160,160,3]`，quant `(0.0384887755, 0)` | 同左 |
| 输出 | `int8 [1,20,20,30]`，quant `(0.113638125, 46)` | 自定义算子 `YOLO_Detection_PostProcess`，标准 TFLite 无法准备 |
| 网络 | YOLOv3-MobileNetV2，单头 20×20 网格，3 anchors（`8,9 / 14,16 / 25,26`），5 类（baseball/bear_brown/bear_white/sandbag_blue/sandbag_red），stride 8 | 板端 OpenART 运行时专用 |
| 注意 | 模型输入 batch 维为动态 `-1`，加载后需解析为 1 | 不可在标准 LiteRT/TFLite 直接运行 |

本机另有 Python `ai-edge-litert` 2.4.1 提供的 `libLiteRt.dll`（LiteRT Next C API），以及 WSL `~/miniconda3/envs/tf211-gpu` 中的 TensorFlow 2.11 用于独立参考对照。

## 2. 新增内容

| 模块 | 文件 | 能力 |
|---|---|---|
| LiteRT C API 头文件 | `third_party/litert/litert/c/**`、`third_party/litert/litert/build_common/**`、`LICENSE` | LiteRT v2.4.1 C API 头文件与 Apache-2.0 许可（含与 CMake 模板等价的 `build_config.h`） |
| TFLite 动态后端 | `include/fogrescue/core/litert_model.hpp`、`src/core/litert_model.cpp` | `TfliteModel`：动态加载 `libLiteRt`/`libLiteRt.dll` 并解析约 30 个符号；创建环境/CPU 选项/模型/编译模型；读取单输入/单输出形状、float32/int8/uint8 类型与 per-tensor 量化参数；对动态 batch `-1` 调用 `LiteRtCompiledModelResizeInputTensor` 解析为 1 并刷新输出布局；托管张量缓冲锁定/读写/解锁同步推理；`run_raw()` 原始字节输入输出；错误抛 `TfliteModelError`，析构顺序“缓冲→编译模型→模型→环境→库” |
| 测试 | `tests/test_litert_model.cpp` | 无运行库/模型时返回 77 标记 `Skipped`；错误库/错误模型拒绝；mybike 5 类模型输入输出形状/类型/量化参数断言；全零输入与确定性梯度/棋盘格输入的真实输出与 Python TensorFlow Lite 2.11 参考逐字节 FNV-1a 哈希一致；错误输入尺寸拒绝；移动后访问器安全 |

## 3. 执行结果

- 本地配置（不写入仓库）：`cmake --preset windows-msvc-debug -DFOGRE_LITERT_LIBRARY=<.../libLiteRt.dll> -DFOGRE_TFLITE_MODEL=<.../yolo3_5class_distill_clean_final.tflite>`
- Windows MSVC Debug（warnings-as-errors，同时配置 ONNX Runtime 1.32.0）：**22/22 tests passed**；`core.litert_model` 真实加载 mybike 复杂 INT8 模型并推理，**37 项断言通过**（约 0.15 s 量级）。
- 与 Python TensorFlow Lite 2.11 参考逐字节对照：
  - 全零输入：输出 FNV-1a `0x31d2795f301fccd1`，首值 `[62, 43, 44, 44, -39, ...]` 一致；
  - 确定性梯度+棋盘格输入：输出 FNV-1a `0xf65e42f01659ee95`，首值 `[54, 50, 46, 44, -91, ...]` 一致；
  - 输出大小 12,000 bytes 与输入 76,800 bytes 校验一致。
- 未配置 LiteRT/模型路径的默认构建（CI）：`core.litert_model` 如实 `Skipped`。
- WSL Linux GCC Sanitizer（`linux-gcc-sanitize`，ASan+UBSan+LSan + warnings-as-errors）：**19 passed，3 skipped**（`core.onnx_model`、`core.onnx_model_algorithm`、`core.litert_model` 因本地 Linux 缺运行库/模型跳过），无 sanitizer 报告。

## 4. 已知不足与未完成项

- 仅支持单签名单输入/单输出与解析后的固定形状（动态 batch 解析为 1）；动态空间维、多输出、多签名尚未支持。
- 仅 CPU 加速器；GPU/NPU 与异步调用未接入。
- 尚未实现 INT8 输入量化预处理（图像→int8 使用 input scale/zero_point）、YOLO 网格解码/NMS 后处理、`ModelProfile` 检测任务与 `IAlgorithm` 端到端接入；`with_post_processing` 变体的自定义算子未支持。
- 团队模型文件未提交公开仓库（本地/环境变量指向）；Linux 下 LiteRT 运行未验证。
