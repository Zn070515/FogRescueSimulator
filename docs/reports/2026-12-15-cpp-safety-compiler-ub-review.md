# 2026-12-15 C++ 内存安全、异常安全与编译器优化系统性 Review

范围：`include/fogrescue/`、`src/core/`、`src/algorithms/`、`src/renderer/`、`src/workbench_ui/`、`tests/`、`poc/` 中全部 C/C++ 代码。除业务逻辑外，重点审查对象生命周期/悬垂引用、资源与句柄泄漏、异常路径、C/C++ ABI 边界、并发同步、未定义行为（UB）、整数溢出/窄化、编译器优化相关假设（严格别名、数学优化、函数指针转换）以及 RAII 一致性。

## 1. 审查方法与自动化证据

- **ASan + UBSan（WSL GCC 13.3）**：`pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize`，36 项测试中 32 passed、4 skipped（Linux 无 ONNX/LiteRT 运行库），无 ASan/LSan/UBSan 报告。
- **Windows MSVC Debug**：`pwsh -NoProfile -File tools/build.ps1`，36/36 passed；默认构建已配置本机 ONNX Runtime 与 LiteRT，真实模型推理测试实际执行。
- **cppcheck**（WSL，`--enable=warning,performance,portability --std=c++20`）：项目源码无 warning/portability 缺陷；第一轮 performance 建议均为按值传递小型 `Vec3`/`Pose2D` 等无所有权的风格提示（16–24 字节值类型，非安全问题）；唯一 portability/error 输出来自 `third_party/onnxruntime` 头文件宏。说明：cppcheck 对复杂模板/宏只展开有限配置（`toomanyconfigs`），结论与人工推理、Sanitizer、测试共同使用。
- **编译器告警即错误**：CI/本地 MSVC `/W4 /WX`、GCC `-Wall -Wextra -Wpedantic -Wconversion -Werror` 均通过。
- **人工逐类推理**：对象成员声明/析构顺序、原始指针所有权、`dlopen`/`LoadLibrary` 卸载顺序、C ABI 回调跨语言异常、RAII 资源在异常路径的释放、有符号整数边界、NaN/Inf 与优化假设、锁/条件变量生命周期、`shared_ptr` 引用环与线程退出。

## 2. 本轮发现并修复的问题

| # | 类别 | 位置 | 问题与后果 | 修复 |
|---|---|---|---|---|
| 1 | 异常/线程终止 | `src/workbench_ui/latest_wins_task_runner.hpp` | 后台线程直接执行 `task_(*frame)`；任务若抛出意外异常（如结果装配/分配失败）会调用 `std::terminate`，整个进程崩溃且无法清理 | worker 内 `try/catch(std::exception)/catch(...)`；对带 `ok/error` 字段的结果类型（`ModelWorkspace`/`AlgorithmWorkspace::RunResult`）合成失败结果并包含错误文本，对简单结果类型返回默认值；新增回归测试验证 worker 不终止且可继续提交 |
| 2 | 成员析构顺序/悬垂 `this` | `include/fogrescue/core/workbench.hpp`、`src/core/workbench.cpp` | `SimulationRuntime runtime_` 声明在 `ExperimentRecorder recorder_` 之前，析构时 `recorder_` 先销毁而 `runtime_` 仍持有捕获 `this` 的回调；若未来运行时析构/回调触发记录器访问即 use-after-free | 将 `recorder_` 声明在 `runtime_` 之前并同步初始化列表，保证 `runtime_` 先析构、回调对象在其生命周期内始终有效 |
| 3 | 悬垂引用窗口 | `src/core/runtime.cpp` `reset()` | 旧 `SensorSuite` 持有指向 session RNG 注册表的 `RandomStream*`，`session_.reset()` 会清空并失效这些流，旧 suite 到之后赋值时才销毁（虽当前析构不解引用，但违反生命周期契约） | 在 `session_.reset()` 前显式 `sensor_suite_.reset()`，与 `observation_pipeline_`/`command_channel_`/`localization_pipeline_` 一致 |
| 4 | C ABI 异常边界 | `src/core/c_algorithm_adapter.cpp` | debug sink 回调（`emit_text_callback`/`emit_detection_callback`）由外部 C 插件经函数指针调用，内部 `std::string`/`vector::emplace_back/push_back` 可能抛 `bad_alloc`；C++ 异常将穿越 C ABI/C 编译单元栈帧（未定义/终止风险） | 回调改为 `noexcept` 并内部捕获全部异常（失败时丢弃该条调试数据），确保异常不返回插件代码；主 `on_step` 的 C++ 异常捕获保持不变 |
| 5 | 资源/状态一致性 | `src/core/litert_model.cpp` `refresh_output_layouts()` / `resize_input()` | `refresh_output_layouts` 逐项修改 `output_infos`，中途失败会留下部分新/部分旧元数据；`resize_input` 在底层已 resize 后若刷新输出布局失败会抛出，但旧 `buffers_ready=true` 与旧 buffer 仍被保留，后续 `run_raw` 可能使用与模型形状不匹配的缓冲区 | `refresh_output_layouts` 先完整校验并把新形状构建到临时数组，全部成功后再提交；`resize_input` 失败时销毁 buffer、写入 `buffer_error` 并确保 `ready()==false` 后再抛错 |
| 6 | UB/空指针 | `src/core/litert_model.cpp` `run_raw()` | `LiteRtLockTensorBuffer` 返回 OK 但 host 为 null 时 `std::memcpy(host, ...)` 为 UB；错误路径也未先解锁 | 输入/输出锁定后检查 `host != nullptr`，空指针时先解锁再抛出 `TfliteModelError`；尺寸/字节数校验保持原样 |
| 7 | UB/空指针 | `src/core/onnx_model.cpp` `Impl::check()` | `api->GetErrorMessage(status)` 若返回 null，`std::string message = nullptr` 为 UB | 先判空，null 时使用 `"unknown error"`，并在读取消息后释放 `OrtStatus` |
| 8 | 异常安全/资源泄漏 | `src/renderer/world_renderer.cpp` | `render_camera_image` 在 `BeginTextureMode`/`BeginMode3D` 之后调用 `draw_entity`，缺少 QR 纹理等异常会跳过 `EndMode3D`/`EndTextureMode`，污染 raylib/OpenGL 模式栈；`LoadImageFromTexture` 返回空 data 未检查且像素转换分配异常会泄漏 raylib `Image`；QR `emplace` 抛异常会泄漏已创建 `Texture2D` | 增加 `RenderModeGuard` RAII 成对结束 3D/纹理模式；增加 `ImageGuard` 与空/尺寸检查；`qr_textures.emplace` 失败时 `UnloadTexture` 后重抛 |
| 9 | 窄化/实现定义转换 | `src/core/model_profile.cpp` 访问器 | `input_shape` 为 `int64_t`，`static_cast<int>` 对超过 `INT_MAX` 的维度窄化为实现定义值（可能变负/截断），污染预处理尺寸 | 新增 `shape_dim_as_int` 统一检查 4 维、正值且 `<= INT_MAX`，否则返回 0；新增超范围维度回归测试 |
| 10 | 有符号整数溢出 UB | `src/core/sensors.cpp`、`src/core/localization.cpp` | 采样调度 `while (next <= now) next += period;` 在仿真时间接近 `int64_t` 最大值时可能造成有符号溢出（UB，优化器可假设不发生）；定位目标 `now - latency` 在极端负时间下也可能下溢 | 引入 `advance_periodic_schedule` 饱和推进（溢出前钳制到 `INT64_MAX` 不再回绕/进入死循环）；定位目标差值增加非负前提保护；新增近最大值时间戳测试在 UBSan 下运行 |

## 3. 已检查并确认安全的方面（含推理依据）

| 方面 | 结论与依据 |
|---|---|
| 动态库/插件卸载顺序 | `DynamicAlgorithm::Impl::~Impl` 先 `shutdown_current()`，再 `adapter.reset()`，最后 `library.reset()`；构造函数失败时局部 `LoadedPlugin` 逆序销毁（adapter 先于 library）；`SharedLibraryHandle` 不可拷贝；`reload` 在切换前完成候选 `on_init` 与旧插件 `on_shutdown`。无卸载后调用插件函数指针路径 |
| ONNX/LiteRT 函数表与库生命周期 | `OnnxModel::Impl` / `TfliteModel::Impl` 中 `library` 声明在最前（最后析构）；析构函数体使用已解析 C API 释放 env/session/buffer/model，此时库仍加载。移动后 `impl_ == nullptr` 的访问器已有空保护 |
| 严格别名与函数指针转换 | `symbol_as` 使用 `static_assert(sizeof(fn)==sizeof(void*))` + `std::memcpy`，不进行函数指针/对象指针的直接 `reinterpret_cast`；`reinterpret_cast` 仅用于 `HMODULE`/`void*` 与 `GetProcAddress` 结果，符合平台约定 |
| 编译器优化/浮点 | 构建未启用 `-ffast-math`/`/fp:fast`，NaN/Inf 检查（`std::isfinite`）不会被优化删除；`std::clamp` 前预算、整数回绕检查保留；未发现依赖未初始化变量的读取（`-Wuninitialized`/MSVC `/W4` + ASan/UBSan 覆盖） |
| RAII 与 GPU/窗口资源 | `WorkbenchSession` 先销毁 `source_`/`renderer_` 再销毁 `controller_`；`main` 退出路径先 `clear()` 纹理、卸载字体、销毁工作区与 session 才 `CloseWindow()`；`TextureSlot`/`FontHandle` 析构幂等且 `clear()` 后 id 归零不会二次卸载；`WorldRenderer::Impl` 先卸载模型/纹理/渲染目标再关闭自建窗口 |
| 异步工作区生命周期 | `ModelWorkspace`/`AlgorithmWorkspace` 析构先 `async_.reset()`（停止并 join worker）再 `on_shutdown`/卸载后端；`reload()` 与同步 `run_on_frame()` 先 `cancel_and_wait()`；worker 只读后端，UI 只写状态，避免后端并发访问 |
| 运行时线程与算法槽 | `SimulationRuntime::Worker` 析构/停止 join 线程；`AlgorithmSlot` 通过 `shared_ptr<Entry>` 让旧后端在其 `on_step/on_reset` 全部返回后才在 `Entry` 析构中 `on_shutdown`；`dynamic_algorithm.cpp` 所有生命周期/step/reload 由互斥量保护 |
| 容器/历史有界 | Runtime 观测/调试/命令/时序/错误/碰撞历史均经 `push_bounded` 或字节预算裁剪；Mission/碰撞事件有界；ObservationPipeline/CommandChannel/DelayQueue 容量校验；`Frame` 通过不可变 `shared_ptr<const vector>` 共享像素，`with_delivery_time` 不复制也无可变别名 |
| C ABI 边界 | `CAlgorithmAdapter` 构造校验 `struct_size`/`abi_version`/必需回调；`on_step` 将命令/观测转换为 POD 视图；异常在调用回调的 C++ 侧捕获，不穿过 C 接口；debug sink 已加 `noexcept` 保护 |
| 图像/几何索引 | `preprocess_frame`/`demo_vision`/`screen_camera` 在访问像素前校验 frame 尺寸、像素格式及 stride；`decode_yolo_grid_detections` 校验 raw 指针/非有限值/期望长度；`capture_screen_pixels` 校验曝光/行时间溢出与 history 非空；`Frame` 构造校验像素缓冲大小匹配 |

## 4. 剩余风险与建议（未改动或需后续讨论）

1. **非拥有生命周期契约**：`SimulationRuntime` 持有非拥有 `IAlgorithm*`/`IVehicleModel*`，`RenderObservationSource` 持有 `WorldRenderer*`，`SceneDefinition::find_entity` 返回裸指针；当前头文件已说明并要求调用方保证生命周期，但仍可能被误用。后续可评估 `shared_ptr`/owner wrapper 或在 debug 构建加入生命周期断言。
2. **C ABI 字符串与调试输出上限**：`emit_text`/`emit_detection` 的 `const char*` 仍隐含“有效空终止 UTF-8 字符串”的契约，且未限制单次 step 可追加的文本/检测数量；恶意或错误插件可能越界读取或耗尽内存。建议 ABI v2 讨论时改为 `(ptr, len)` 并提供上限；当前仅对异常边界做了隔离。
3. **极大尺寸乘法**：`Frame` 构造、图像合成、屏幕相机与预处理中有 `width * height * channels` 形式的 `size_t` 乘法，参数来自可信配置/测试且实际尺寸合理，但缺少统一的 checked pixel-count 工具；若未来开放不受信任的图像尺寸输入，应集中校验溢出与内存上限。
4. **raylib 内部资源语义**：`LoadModelFromMesh` 在模型构造失败时的内部 mesh 释放语义取决于 raylib 实现；本轮增加了异常保护与空检查，但未对 raylib 自身做内存审计。
5. **LiteRT 解锁失败**：`run_raw` 若 `LiteRtUnlockTensorBuffer` 返回错误仍会经 `check` 抛错，此后 locking 状态由外部运行库决定，无法安全强制恢复；已消除空 host memcpy 与部分失败后旧 buffer 复用。
6. **模型运行库内部**：ONNX Runtime/LiteRT 自身线程池、内存分配与图优化不在本仓库源码审计范围；Linux CI 因不安装运行库仍跳过 4 个真实推理测试（Windows 本地真实运行库测试已通过）。
7. **静态分析覆盖**：本仓库未配置 clang-tidy（build 使用 MSVC/GCC 编译数据库，跨平台告警配置不统一）；cppcheck 因 `#ifdef` 配置上限只覆盖有限分支，仍建议后续在 Linux CI 增加 clang-tidy 的 selected checks（若评估噪声可控）作为补充，但不能替代 ASan/UBSan/测试。

## 5. 复现命令（仓库根目录）

```powershell
pwsh -NoProfile -File tools/build.ps1
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-coverage
# WSL 内覆盖率门禁（参数同 ci.yml）

cmake --build build/render-poc --target fogrescue_workbench_gui test_workbench_logic
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/cpp_safety_verify "ES1-142-B-P4=build/render_poc/verify_final/qr.png" --auto-steps=80 --collisions=on --screenshot=build/cpp_safety_verify/workbench.png --hidden
uv run --extra poc python tools/poc/verify_workbench_gui.py build/cpp_safety_verify --screenshot build/cpp_safety_verify/workbench.png

# WSL cppcheck
# cppcheck --enable=warning,portability --std=c++20 --language=c++ --inline-suppr --suppress=missingIncludeSystem --suppress=missingInclude --quiet -Iinclude -Ithird_party -Ithird_party/litert -Iinclude/fogrescue/c_api src/core src/algorithms src/renderer src/workbench_ui

uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
uv run --no-sync python tools/review/check_review_rules.py
```

## 6. 本轮验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug + CTest（真实 ONNX/LiteRT） | PASS | 36/36 tests passed（含新增异常 worker / 近最大值调度 / 窄化保护测试） |
| WSL Linux GCC ASan+UBSan | PASS | 36 项中 32 passed、4 skipped，无 sanitizer 报告 |
| WSL Coverage 三重门禁 | PASS | lines 4425/4957 (89.27%)、functions 516/551 (93.65%)、单文件 ≥70% |
| GUI renderer 自动验证 | PASS | `fogrescue_workbench_gui` 隐藏运行 + `verify_workbench_gui.py` 全部 PASS；覆盖新增 RAII 渲染路径 |
| C++ lint / clang-format | PASS | `lint_cpp.py`：133 文件，1 reviewed aggressive construct，格式化 PASS |
| cppcheck（warning/portability） | PASS（源码无发现） | 仅第三方 ONNX Runtime 头文件 portability 提示；项目源码无 warning/portability 缺陷 |
| 审阅架构门禁 / 自测 / 文档 / 基线 | PASS | 14 条规则（含新增 C++ 安全测试锚点）；规则/覆盖率自测、文档门禁、基线校验通过 |
