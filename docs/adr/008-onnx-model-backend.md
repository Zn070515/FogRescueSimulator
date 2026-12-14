# ADR-008: ONNX Runtime 动态加载与首版真实模型推理切片

- **日期**：2026-12-14
- **状态**：Accepted（首版单输入/单输出 float32 推理切片）
- **关联**：`docs/05_INTEGRATION.md`（真实模型直接导入、ModelProfile）、`docs/08_DELIVERY_AND_TESTS.md`（W5/A08）、[ADR-004](004-scene-json-and-nlohmann.md)

## 背景

W5/A08 要求系统可以加载实际模型文件、对输入执行真实推理并验证输出，同时拒绝坏文件、不伪造检测结果。本机环境中存在 Python `onnxruntime` 1.32.0 的 CPU 运行库（`onnxruntime.dll`），但没有 C++ 开发包、pkg-config 或系统级 ONNX Runtime 安装。项目需要一种不增加构建期强依赖、可在缺少运行库时优雅跳过推理测试的接入方式。

## 决定

1. **固定 C API 头文件**：从 ONNX Runtime v1.32.0 获取并随仓库保存 MIT 许可的头文件（`third_party/onnxruntime/`）：
   - `onnxruntime_c_api.h`：SHA-256 `4a8df643e1667147db6a9de16570aac452cc17fb2423984530c964363d6ff5f8`
   - `onnxruntime_ep_c_api.h`：SHA-256 `7ca769301114baeb8cb7e0aed901b44a0b3726079fd908daada68fb47bd33bb2`
   - `onnxruntime_error_code.h`：SHA-256 `5ce3b054e798eced8d14f5b86e98692fd33470463f96194ce0700a2d53dd8721`
   - `LICENSE`：SHA-256 `2f07c72751aed99790b8a4869cf2311df85a860b22ded05fa22803587a48922c`
2. **运行时动态加载**：`fogrescue::core::OnnxModel`（`include/fogrescue/core/onnx_model.hpp`）在构造时通过平台 API（Windows `LoadLibraryW`/`GetProcAddress`，Linux `dlopen`/`dlsym`）加载指定的 ONNX Runtime 共享库，解析 `OrtGetApiBase` 并按 `ORT_API_VERSION` 获取 C API 函数表；构建与核心 CTest 不链接 ONNX Runtime，缺少库时推理测试标记为 `Skipped`（退出码 77），不得伪装通过或伪造结果。
3. **首版切片能力边界**：仅支持单输入、单输出 float32 张量且形状为固定正值的模型；支持从模型文件字节创建 session（`CreateSessionFromArray`），校验输入/输出名称、形状、元素类型，固定单线程执行；`run()` 对输入元素数量不匹配、坏模型文件、缺失/不兼容运行库以及运行时错误抛出 `OnnxModelError`。真实输出逐元素复制返回，不替换为占位数据。
4. **测试模型与验证**：`tools/poc/generate_tiny_onnx_model.py` 用纯 Python 生成最小 ONNX 模型 `tests/models/tiny_add.onnx`（opset 13，`Y = X + [10, 20, 30, 40]`，124 bytes），已先以 Python ONNX Runtime 1.32.0 运行核对作为参考输出；C++ 测试加载该模型并对比固定/变化输入输出、拒绝非法尺寸与坏文件。

## 后果与限制

- 模型文件仅作为推理输入；不实现训练、数据集管理、标注、转换或量化生产（符合范围约束）。
- 推理测试需通过 `-DFOGRE_ORT_LIBRARY=<onnxruntime shared library>` 或环境变量 `FOGRE_ORT_LIBRARY` 提供运行库路径；未提供时测试跳过并在报告中如实标记。
- 尚未实现多输入/多输出、动态 shape、INT8/半精度、显式 `ModelProfile` 预处理/后处理、模型输出叠加回源帧（`DebugOutput` 绑定 `frame_id`）与 `IAlgorithm` 推理适配；CUDA/GPU 后端未启用。
- 仅在 Windows 上以 ONNX Runtime 1.32.0 真实运行验证；Linux/WSL 未安装运行库，相关测试在 Linux 下为 Skipped。

## 后续更新

- 2026-12-14：完成首版 `OnnxModel` 与真实推理测试切片。
