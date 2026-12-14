# 2026-12-14 C++ 内存安全与资源管理审查报告

范围：`include/fogrescue/`、`src/core/`、`src/algorithms/`、`tests/`、`poc/` 中全部 C/C++ 代码。重点检查野指针、悬垂引用、内存/句柄泄漏、未定义行为、异常路径资源释放与对象生命周期。

## 1. 自动化检查

- **Linux GCC 13.3 + AddressSanitizer + UndefinedBehaviorSanitizer**（WSL Ubuntu-24.04）：
  - 构建目录 `build/sanitize`，`CMAKE_CXX_FLAGS/CMAKE_C_FLAGS` 为 `-fsanitize=address,undefined -fno-omit-frame-pointer -g`，可执行文件链接 `-fsanitize=address,undefined`。
  - 结果：**18 passed, 2 skipped**（两个 ONNX 测试因 Linux 无 ONNX Runtime 共享库跳过）；日志中无 AddressSanitizer / LeakSanitizer / UBSan 报告。
- **Windows MSVC Debug（配置本地 ONNX Runtime 1.32.0）**：`pwsh -NoProfile -File tools/build.ps1` → **20/20 tests passed**（覆盖全部 ONNX 路径）。
- `clang-format --dry-run --Werror` 通过。

## 2. 发现并修复的问题

| # | 位置 | 问题 | 处理 |
|---|---|---|---|
| 1 | `src/core/onnx_model.cpp` `OnnxModel::runtime_version()/input_info()/output_info()` | 对象被移动后 `impl_` 为空，调用这些访问器解引用空指针（UB） | 空 `impl_` 时返回空字符串/静态空 `OnnxTensorInfo`；`operator=(OnnxModel&&)` 增加自赋值检查 |
| 2 | `src/core/onnx_model.cpp` 读取输入/输出名称 | `OrtApi::AllocatorFree` 返回的 `OrtStatus*` 被忽略，失败时会泄漏状态对象 | 统一通过 `Impl::check` 检查并释放状态对象 |
| 3 | `src/core/model_profile.cpp` `input_height()/input_width()/input_channels()` | 默认构造或非法 `input_shape`（非 4 维）时直接下标访问 `operator[]` 越界（UB） | 增加 `input_shape.size() != 4` 保护，返回 0；对应新增测试 |
| 4 | `include/fogrescue/core/delay_queue.hpp` `enqueue()` | `now_ns + base_delay_ns + jitter_ns` 有符号整数溢出（UB） | 使用 `std::numeric_limits` 显式检查 `base+jitter` 与 `now+total` 溢出，抛出 `std::overflow_error` 且不修改队列；新增溢出测试 |
| 5 | `src/core/runtime.cpp` `SimulationRuntime::reset()` | session RNG 清空后、重建前，旧 `ObservationPipeline`/`CommandChannel` 仍持有旧 `RandomStream` 指针（虽析构不访问，但存在悬垂引用窗口） | 先释放旧 IO 对象，再 `session_.reset()`，最后重建 IO |
| 6 | 文档/注释 | `SimulationRuntime` 持有非拥有 `IAlgorithm*`；`SceneDefinition` 返回实体裸指针 | 在头文件明确算法对象生命周期须长于运行时、实体指针在 `entities` 修改后失效；运行期实现无隐式所有权 |

新增回归测试：`test_delay_queue`（溢出不改队列）、`test_model_profile`（默认/短形状访问器安全）、`test_onnx_model`（移动后访问器安全）。

## 3. 审计确认无问题的方面

- 所有 ONNX Runtime 对象（`OrtEnv`/`OrtSession`/`OrtSessionOptions`/`OrtMemoryInfo`/`OrtTypeInfo`/`OrtTensorTypeAndShapeInfo`/`OrtValue`/`OrtStatus`）均有释放路径；构造函数异常时通过 `Impl` 析构与 `unique_ptr` deleter 回收。
- 动态库句柄：`DynamicAlgorithm` 成员声明与析构顺序保证先销毁适配器、再卸载库；`reload` 候选失败时旧插件保持不变；`SharedLibraryHandle` 不可拷贝。
- 观察帧像素缓冲通过 `shared_ptr<const vector<uint8_t>>` 共享，`with_delivery_time` 不复制像素且保持不可变；`ObservationPipeline` 有界队列按值/共享指针管理。
- 命名随机流与 `GaussianChannel`/`CommandNoiseModel` 均以引用/指针引用调用方提供的流；运行时在 `reset` 后重建，未发现悬垂使用。
- `Frame`、`ObservationBundle`、`CommandChannel`、`EventScheduler`、`CorrelatedGaussianSource` 的容器与拷贝/移动路径在 ASan/UBSan 测试中无越界或泄漏报告。

## 4. 剩余风险与建议（未改动或需后续关注）

- `SimulationRuntime` 以非拥有引用接收 `IAlgorithm&`：调用方若先销毁算法对象会导致悬垂；当前已在头文件注明生命周期要求，后续可评估 `shared_ptr` 或拥有式包装。
- `RngRegistry::reset()` 会使已返回的 `RandomStream&` 失效；直接使用 `SimulationSession` 构造管线/通道的调用方必须在 reset 后重建（运行时已处理）。
- ONNX Runtime 路径只在 Windows 下做了真实运行验证，Linux ASan 构建中相关测试跳过；ONNX Runtime 库内部行为不在本仓库审计范围。
- `SimClock::now_ns()` 与 `Frame` 像素尺寸乘积的极端值溢出尚未做全面防护（正常仿真时间/分辨率范围内不触发）；`CAlgorithmAdapter` 未拒绝 NaN/Inf 指令数值（非内存安全问题）。
- 可选渲染 PoC 的 `LoadImageFromTexture`/`ExportImage` 返回失败未全部检查；正常路径资源释放完整，异常路径的崩溃防护可在后续 PoC 加固中处理。

## 5. 自动化固化（CI / lint）

将上述一类问题抽象为可重复检查，纳入本地脚本与 GitHub Actions：

- **`tools/lint_cpp.py`**：不禁止底层/激进写法（原始 `new`/`delete`、`malloc/calloc/realloc/free`、`strcpy/strcat/sprintf/gets/scanf/sscanf` 等），但扫描到这些写法时要求在同一行或上一行提供带非空理由的处理说明 `// fogre-lint: handled <rule>: <处理方式>`，否则 lint 失败；已注明的写法输出 `REVIEWED` 记录并继续接受 ASan/UBSan/LeakSanitizer 与测试验证。同时执行 `clang-format --dry-run --Werror`。测试中读取环境变量已抽象到 `tests/test_env.hpp`（Windows `_dupenv_s` + RAII 释放，POSIX 回退）。
- **CMake `FOGRE_WARNINGS_AS_ERRORS=ON`**：Windows `/WX`、GCC/Clang `-Werror`；CI 的 Windows/Linux 构建任务均已启用。
- **`linux-gcc-sanitize` preset**（`CMakePresets.json`）：GCC Debug + `-fsanitize=address,undefined -fno-omit-frame-pointer -g`，同时开启 warnings-as-errors；`tools/build-wsl.ps1 -Preset linux-gcc-sanitize` 可在 Windows 本地复现。
- **CI 新任务**（`.github/workflows/ci.yml`）：
  - `lint-cpp`：固定 `clang-format==22.1.8`，运行 `python tools/lint_cpp.py`；
  - `sanitize-linux`：`linux-gcc-sanitize` configure/build/ctest，环境设置 `ASAN_OPTIONS=detect_leaks=1:halt_on_error=1` 与 `UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1`。
- PR 模板新增 C++ 安全 lint 与 Sanitizer 验证行；README 持续集成章节补充本地复现命令。
