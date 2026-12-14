# 2026-12-14 W5 任意合法 TFLite 模型导入、多 IO 与动态形状验证报告

关联：`docs/05_INTEGRATION.md`、`docs/08_DELIVERY_AND_TESTS.md`（W5/A08）、[ADR-011](../adr/011-litert-tflite-backend.md)、[ADR-012](../adr/012-litert-arbitrary-legal-models.md)

## 1. 背景与修正目标

用户明确：上传模型文件的形状无法预先确定，**只要是合法模型文件就不能拒绝导入**。ADR-011 的首版 `TfliteModel` 存在单输入/单输出、固定正形状、仅 float32/int8/uint8 与仅 per-tensor 量化等导入期限制，会拒绝形状或 IO 形态不同但合法的模型。本次据此泛化 `TfliteModel`：

- 仅当运行库无法加载或 LiteRT 判定模型文件非法（`LiteRtCreateModelFromFile` 失败）时构造抛错；
- 任意输入/输出数量、动态维度（负数）、元素类型与量化种类均能导入并读取元数据；
- 编译失败/自定义算子等执行限制通过 `ready() == false` + `readiness_error()` 或运行期 `TfliteModelError` 报告，不拒绝导入；
- 提供 `resize_input(index, shape)` 与多输入/多输出原始字节 `run_raw()` 接口。

## 2. 改动

| 模块 | 变更 |
|---|---|
| `include/fogrescue/core/litert_model.hpp`、`src/core/litert_model.cpp` | `TfliteModel` 泛化：`input_count/output_count/inputs/outputs/input_info(index)/output_info(index)`；`TensorDataType` 对齐 LiteRT 0–23 全部元素类型；`TensorQuantizationKind` 支持 none/per-tensor/per-channel/block-wise/unsupported 并复制参数；保留动态维度；构造时尝试将负维度默认解析为 1（失败不拒绝）；`resize_input` 支持任意正 int32 形状并刷新输出布局与重建缓冲区；`run_raw` 接收/返回 `vector<vector<uint8_t>>`；`ready()` / `readiness_error()` 显式报告可执行状态；LiteRT 编译失败与自定义算子模型仍保留元数据并允许导入 |
| `tests/test_litert_model.cpp` | 新增多 IO 动态夹具测试、动态 batch resize 到 2 的复杂模型测试、可选自定义算子模型导入测试；保留 mybike 复杂模型与 Python TFLite 参考逐字节对照 |
| `tests/models/tiny_dynamic_multi_io.tflite`（940 bytes） | 动态多 IO 夹具：2 个 float32 输入 `[None,3]`，输出 `diff=a-b` 与 `sum=a+b`（Python TFLite 2.11 参考顺序） |
| `tools/poc/generate_dynamic_tflite_model.py` | 夹具生成脚本（仅测试夹具生成，需本地 TensorFlow，不参与运行时或训练流程） |

## 3. 执行结果

- Windows MSVC Debug（warnings-as-errors，ONNX Runtime 1.32.0 + LiteRT 2.4.1 本地配置）：
  - `core.litert_model`：**PASS**，默认 **89 checks**；设置 `FOGRE_TFLITE_CUSTOM_OP_MODEL` 指向 mybike `*_with_post_processing.tflite` 后 **93 checks PASS**（该合法模型可导入并读取元数据；执行时因自定义算子 `YOLO_Detection_PostProcess` 在本机 CPU 运行库上无法准备而按预期由运行期错误报告）。
  - 全量 CTest：**22/22 tests passed**。
- 复杂 mybike 5 类 INT8 模型：
  - 动态 batch 默认解析为 `[1,160,160,3]`，全零/梯度棋盘格输入输出与 Python TensorFlow Lite 2.11 参考 FNV-1a 哈希一致（`0x31d2795f301fccd1` / `0xf65e42f01659ee95`）；
  - 执行 `resize_input(0, {2,160,160,3})` 后输出形状为 `[2,20,20,30]`，batch 2 输出的第一批与 batch 1 全零输出哈希一致。
- 动态多 IO 夹具：
  - 初始形状自动解析为 `[1,3]`，resize 两个输入为 `[2,3]` 后两输出形状同步为 `[2,3]`；
  - 输出 0 = `a-b`、输出 1 = `a+b`，与参考数值一致；
  - 非法 rank/维度/索引、错误输入数量与字节数均显式抛 `TfliteModelError`。
- `tools/lint_cpp.py`：PASS（72 C/C++ files，0 reviewed aggressive constructs）；clang-format：PASS；`tools/check_docs.py`：PASS；`tools/verify_baseline.py`：15 files PASS。
- WSL Linux GCC Sanitizer（ASan+UBSan+LSan，warnings-as-errors）：**19 passed，3 skipped**（3 个运行库相关测试因本地 Linux 缺少运行库/模型跳过），无 sanitizer 报告。

## 4. 已知限制

- 仅使用默认签名/subgraph 0，多签名选择尚未提供。
- 字符串/资源/变体及子字节张量无法作为原始字节缓冲执行：模型仍可导入并查看元数据，但 `ready()` 为 false。
- 自定义算子或本机运行库不支持的算子：导入成功，执行阶段按运行库能力报错。
- 仅 CPU 加速与同步执行；GPU/NPU 与异步执行未接入。
- Linux 下 LiteRT 实际推理仍未本地验证；CI 中运行库相关测试默认 `Skipped`。
