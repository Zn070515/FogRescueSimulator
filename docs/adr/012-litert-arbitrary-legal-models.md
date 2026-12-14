# ADR-012: 任意合法 TFLite 模型文件不得因形状/IO 形态被拒绝

- **日期**：2026-12-14
- **状态**：Accepted（细化并放宽 [ADR-011](011-litert-tflite-backend.md) 的输入输出限制）
- **关联**：`docs/05_INTEGRATION.md`、`docs/08_DELIVERY_AND_TESTS.md`（W5/A08）、[ADR-011](011-litert-tflite-backend.md)

## 背景

用户上传的模型文件形状、输入输出数量、数据类型在导入前无法假定。ADR-011 的首版 `TfliteModel` 仅支持单输入/单输出、固定正形状、float32/int8/uint8 以及 per-tensor 量化，且会在构造阶段因这些限制抛错——这会拒绝形状或 IO 形态不同、但本身合法的 `.tflite` 模型。用户明确要求：**只要是合法模型文件，就不能拒绝**。

## 决策

1. **导入与执行能力分离**：
   - `TfliteModel` 构造函数仅当运行库无法加载，或 LiteRT `LiteRtCreateModelFromFile` 判定模型文件本身非法时抛出 `TfliteModelError`。
   - 模型编译失败（例如本机运行库不支持的算子）、张量无法按原始字节拷贝（字符串/资源等）、动态形状未解析、缓冲区无法分配等情况不再拒绝导入：仍然读取并暴露全部输入/输出元数据，`ready() == false` 且 `readiness_error()` 给出原因；`run_raw()` 随之拒绝并说明原因。
   - LiteRT 能编译但执行时才发现算子不可用（如自定义算子 `YOLO_Detection_PostProcess`）时，导入与元数据仍成功，执行错误在 `run_raw()` 阶段抛出。
2. **任意 IO 数量与张量元数据**：
   - 枚举 subgraph 0 的全部输入与输出，不限制数量；移除单输入/单输出限制。
   - `TensorDataType` 对齐 LiteRT 元素类型编号（0–23 全部可表示，未知值记为 `kUnknown`）；`TensorQuantizationKind` 区分 none/per-tensor/per-channel/block-wise/unsupported，并复制 per-tensor 与 per-channel 参数。
   - 形状保留 LiteRT 报告的动态维度（负数），不在元数据读取阶段拒绝。
3. **动态形状与多 IO 原始推理 API**：
   - `input_count()` / `output_count()` / `inputs()` / `outputs()` / `input_info(index)` / `output_info(index)`。
   - `resize_input(index, shape)`：接受任意正 int32 具体形状，调用 `LiteRtCompiledModelResizeInputTensor` 刷新全部输出布局（`LiteRtGetCompiledModelOutputTensorLayouts`）并重建缓冲区。
   - 构造时对动态输入维度尝试默认解析为 1（覆盖常见动态 batch 模型）；失败不影响导入，调用方可通过 `resize_input()` 指定实际形状。
   - `run_raw(vector<vector<uint8_t>>)` 接收每个输入一份紧凑字节缓冲，返回每个输出一份紧凑字节缓冲；逐输入校验字节数。
   - `ready()` / `readiness_error()` 显式暴露缓冲区与形状就绪状态。
4. **测试夹具与回归**：
   - 新增仓库内动态多 IO 夹具 `tests/models/tiny_dynamic_multi_io.tflite`（940 bytes，生成脚本 `tools/poc/generate_dynamic_tflite_model.py`）：2 输入（float32 `[None,3]`）、2 输出（`a-b`、`a+b`），测试 resize 到 `[2,3]` 后与参考数值对照，以及非法 resize/字节/索引错误。
   - 复杂 mybike INT8 5 类模型继续对照 Python TFLite 参考输出，并新增动态 batch resize 到 2 的输出验证。
   - 可选环境变量 `FOGRE_TFLITE_CUSTOM_OP_MODEL` 指向含自定义算子的合法模型（如 `*_with_post_processing.tflite`）时，验证其能导入并读取元数据且不因运行失败而影响导入。

## 后果与验证

- 合法模型文件不会因形状、输入输出数量、数据类型或量化种类被 `TfliteModel` 拒绝导入；调用方可以像真实模型平台一样先读取元数据再决定如何 resize/运行。
- 本地验证见 `docs/reports/2026-12-14-w5-litert-arbitrary-models.md`。
- 已知限制：当前仅使用默认签名/subgraph 0；字符串/资源/变体张量及子字节类型无法作为原始字节缓冲执行；自定义算子执行依赖运行库；GPU/NPU 与异步执行未接入。
