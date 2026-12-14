# 2026-12-14 W5 首版真实模型推理切片验证报告

关联：`docs/05_INTEGRATION.md`（真实模型直接导入）、`docs/08_DELIVERY_AND_TESTS.md`（W5/A08）、[ADR-008](../adr/008-onnx-model-backend.md)

## 1. 新增内容

| 模块 | 文件 | 能力 |
|---|---|---|
| ONNX Runtime C API 头文件（vendored） | `third_party/onnxruntime/onnxruntime_c_api.h`、`onnxruntime_ep_c_api.h`、`onnxruntime_error_code.h`、`LICENSE` | ONNX Runtime v1.32.0 MIT 头文件与许可，不链接运行库 |
| ONNX 模型后端 | `include/fogrescue/core/onnx_model.hpp`、`src/core/onnx_model.cpp` | `OnnxModel`：动态加载 ONNX Runtime（Windows `LoadLibraryW`/Linux `dlopen`）；解析 `OrtGetApiBase` 与 `ORT_API_VERSION`；从模型文件字节创建 session；校验单输入/单输出 float32 固定形状；`run()` 真实推理并返回输出；坏库/坏模型/输入尺寸不匹配/运行时错误抛 `OnnxModelError` |
| 测试模型生成器与模型 | `tools/poc/generate_tiny_onnx_model.py`、`tests/models/tiny_add.onnx` | 纯 Python 生成 124 bytes ONNX 模型（opset 13，`Y = X + [10, 20, 30, 40]`，输入输出 `float[1,4]`） |
| 推理测试 | `tests/test_onnx_model.cpp` | 无运行库时返回 SKIP（CTest `Skipped`）；缺失/错误运行库与坏模型文件拒绝；加载测试模型校验输入/输出名称与形状；固定输入 `[1,2,3,4]` 输出 `[11,22,33,44]`；变化输入 `[0,-1,2.5,100]` 输出 `[10,19,32.5,140]`；错误输入长度拒绝；移动后仍可推理；记录 `runtime_version` |

## 2. 参考输出（Python ONNX Runtime 1.32.0，CPUExecutionProvider）

模型由 `tools/poc/generate_tiny_onnx_model.py` 生成，生成后先经 Python ONNX Runtime 加载核对：

```text
inputs: [('X', [1, 4], 'tensor(float)')]
outputs: [('Y', [1, 4], 'tensor(float)')]
y = [array([[11., 22., 33., 44.]], dtype=float32)]
```

## 3. 执行结果

- **Windows MSVC Debug（配置了本地 ONNX Runtime 共享库）**：
  - 配置：`cmake --preset windows-msvc-debug -DFOGRE_ORT_LIBRARY=<path-to-onnxruntime.dll>`（仅写入本地构建缓存，不入库）
  - 执行：`pwsh -NoProfile -File tools/build.ps1`
  - 结果：**18/18 tests passed**，其中 `core.onnx_model` 实际加载并运行 ONNX Runtime 1.32.0，通过全部断言（约 0.15 s）。
- **WSL Linux GCC Debug（未安装 ONNX Runtime 运行库）**：
  - 执行：`pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-debug`
  - 结果：**17 passed, 1 skipped**（`core.onnx_model` 返回 77 标记 `Skipped`；未伪装通过）。
- 默认未配置 `FOGRE_ORT_LIBRARY`/`FOGRE_ORT_LIBRARY` 环境变量的构建同样跳过该测试，CI 不因缺少外部运行库而失败。
- `clang-format --dry-run --Werror`、Python 语法检查通过。

## 4. 已知不足与未完成项

- 仅支持单输入单输出 float32 固定正形状模型；未支持多输入/输出、动态 shape、INT8/FP16、GPU/CUDA 执行提供者。
- 尚未实现 `ModelProfile` 配置的文件化解析、输入预处理（resize/letterbox/归一化/颜色顺序）、后处理（分类/检测/NMS）与 `DebugOutput` 叠加绑定 `frame_id`；当前 `OnnxModel` 是推理后端切片，未接入图形化模型工作区。
- 未在 Linux/WSL 上验证真实 ONNX Runtime 运行（本地无 `.so`），相关测试为 Skipped；跨平台二进制与运行库版本兼容矩阵未建立。
- 模型错误处理覆盖了缺失库、错误模型字节、输入尺寸与输出类型等基础情形；算子不支持等细节错误由运行库错误消息透传，尚未分类为结构化诊断项。
- 图形化工作台（W4）、车辆运动闭环（W6/A11/A12）仍未完成。
