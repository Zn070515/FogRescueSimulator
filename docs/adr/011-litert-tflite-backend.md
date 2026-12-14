# ADR-011: LiteRT（TFLite）动态加载后端与复杂 INT8 模型推理切片

- **日期**：2026-12-14
- **状态**：Accepted（首版单输入/单输出限制已由 [ADR-012](012-litert-arbitrary-legal-models.md) 放宽为任意合法模型）
- **关联**：`docs/05_INTEGRATION.md`（真实模型直接导入）、`docs/08_DELIVERY_AND_TESTS.md`（W5/A08）、[ADR-008](008-onnx-model-backend.md)

## 背景

团队实际边缘视觉模型（`mybike` 项目 `models/5class/top1/`）为 TFLite 格式的 YOLOv3-MobileNetV2 5 类检测模型（160×160，INT8 量化，输出 20×20×30），比此前 ONNX 合成小模型复杂得多：

- 基础模型 `yolo3_5class_distill_clean_final.tflite`（145,480 bytes）：输入 `int8 [1,160,160,3]`，量化参数 `scale=0.0384887755, zero_point=0`（模型文件中 batch 维为动态 `-1`，需在加载后解析为 1）；输出 `int8 [1,20,20,30]`，量化参数 `scale=0.113638125, zero_point=46`；单头网格 20×20、3 anchors（`8,9 / 14,16 / 25,26`）、5 类、stride 8。
- `*_with_post_processing.tflite` 变体依赖自定义算子 `YOLO_Detection_PostProcess`，在标准 TensorFlow Lite / LiteRT 运行库中无法直接准备，需要专用板端运行时；因此模拟器应优先支持基础模型 + 主机侧后处理。

本机具备 Python `ai-edge-litert` 2.4.1 的 LiteRT 运行库（`libLiteRt.dll` / `libLiteRt.so`），其导出了 LiteRT Next C API，可像 ONNX Runtime 一样在运行时动态加载而不引入构建期强依赖。

## 决策

1. **固定 LiteRT C API 头文件**：将 LiteRT v2.4.1 的 C API 头文件（`litert/c/**` 与 `litert/build_common/**`）及 Apache-2.0 许可证置于 `third_party/litert/`；补充与 CMake 模板等价的 `build_config.h`（GPU/NPU 开关置 0，与发行运行库一致）。不链接运行库。
2. **动态加载后端 `fogrescue::core::TfliteModel`**（`include/fogrescue/core/litert_model.hpp`、`src/core/litert_model.cpp`）：
   - 通过平台 API 加载 `libLiteRt`/`libLiteRt.dll` 并解析所需 30 个 C API 符号；
   - 创建 `LiteRtEnvironment`、CPU 加速选项、模型与 `LiteRtCompiledModel`；
   - 读取单输入/单输出张量的形状、元素类型（支持 float32/int8/uint8）与 per-tensor 量化参数；
   - 对 `-1` 动态维度调用 `LiteRtCompiledModelResizeInputTensor` 解析为 batch=1，并用 `LiteRtGetCompiledModelOutputTensorLayouts` 刷新输出具体形状；
   - 通过 LiteRT 托管张量缓冲（锁定/读写/解锁）执行同步推理，`run_raw()` 输入/输出为紧凑字节缓冲，显式拒绝尺寸不匹配与不支持的模型；
   - 对象移动后访问器安全；析构按“缓冲→编译模型→模型→环境”顺序释放并卸载库。
3. **测试策略**：`core.litert_model` 在缺少 `FOGRE_LITERT_LIBRARY` / `FOGRE_TFLITE_MODEL`（或 CMake 缓存变量 `-DFOGRE_LITERT_LIBRARY=... -DFOGRE_TFLITE_MODEL=...`）时返回 `Skipped`（77），不得伪装通过。测试模型来自用户指定的 `mybike` 路径，不随本公开仓库提交；测试断言输入/输出形状、数据类型、量化参数，并用两个确定性输入与 Python TensorFlow Lite 2.11 参考输出做逐字节（FNV-1a 64 哈希与首部数值）对照。

## 后果与验证

- 公开仓库无需安装 LiteRT 即可构建与运行默认测试；本机配置后可真实加载并运行复杂 INT8 TFLite 模型。
- 本地验证结果见 `docs/reports/2026-12-14-w5-litert-tflite-model.md`（Windows MSVC Debug 22/22 通过，包含 LiteRT 测试 37 项断言）。
- 测试模型 `yolo3_5class_distill_clean_final.tflite` 为用户本地团队资产，测试通过环境变量/缓存变量指向，不提交到公开仓库，避免未确认的模型分发授权。

## 已知不足与后续

- 仅支持单签名单输入/单输出模型；动态空间维、多 batch、多输出、多签名阶段尚未支持。
- 仅使用 CPU 加速；GPU/NPU 加速器与异步执行尚未接入。
- 尚未把 INT8 量化预处理（输入 scale/zero_point 映射）、YOLO 网格解码/NMS 后处理与 `ModelProfile` 检测任务接入 `IAlgorithm`；`with_post_processing` 变体的自定义算子未支持。
- 尚未在 Linux 下验证 LiteRT 运行（本地仅 Windows 验证）；CI 中该测试默认 `Skipped`。
