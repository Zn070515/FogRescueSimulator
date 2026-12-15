# 2026-12-15 业务逻辑 / 生命周期 / RAII / 崩溃隐患审阅与加固报告

审阅范围：本轮二进制帧侧车存储（`core/frame_store`）、`WorkbenchController` / `WorkbenchSession`、`ReplayWorkspace`、GUI 自动/交互生命周期、双视角渲染器，以及工作台异步 workspace（`LatestWinsTaskRunner` / `AlgorithmWorkspace` / `ModelWorkspace`）的指针与资源所有权。重点检查异常输入、生命周期顺序、野指针/悬空引用、资源泄漏与潜在崩溃路径。

## 1. 发现并修复的问题

| 编号 | 位置 | 问题 | 修复与验证 |
|---|---|---|---|
| RH-01 | `replay_workspace.cpp` `format_lines` | 对日志 `metadata` 使用 `Json::value("run_config", object)` 等嵌套取值；当字段存在但类型错误（如 `run_config` 为字符串/数组、`vehicle` 为数组）时 `value()` 会抛 `type_error`，`reload()` 未捕获，可导致交互式 Reload 终止 GUI | 新增类型安全 `object_or()`，`run_config/vehicle/mission/recording/sensors/localization/collisions/target_timing` 全部通过类型检查后再访问；`reload()` 对元数据格式化加异常隔离；补反例测试（错误类型元数据日志可正常加载并显示） |
| RH-02 | `replay_workspace.cpp` `int_or` / 宽度高度解析 | 超大无符号整数（> `INT64_MAX`）或浮点/异常数值经 `get<int64_t>()` 可能抛出/截断；宽高直接 `static_cast<int>` 可能实现定义窄化 | `int_or` 显式区分 unsigned/integer/float 并做范围检查，超范围返回 fallback；宽高先以 `int64` 校验 `(0, 65536]` 再转换；反例测试覆盖 `record_index = UINT64_MAX` 的引用（返回明确 `frame store reference invalid` 而非异常） |
| RH-03 | `replay_workspace.cpp` 侧车文件名校验 | 仅拒绝 `/`、`\`、`.`、`..`；在 Windows 上 `C:sidecar.bin` 带盘符 root_name 可绕过同目录约束 | 增加 `:` 拒绝并要求 `std::filesystem::path(file).filename().string() == file`；补反例测试 `bad:sidecar.bin` 被标记 invalid 且不加载 |
| RH-04 | `replay_workspace.cpp` 预览缓存/解析 | 预览缓存只比对 `frame_id`，未确认 `state_.frame` 身份/来源；读取引用大小/CRC 使用 `get<int64_t>`，异常超范围值可能抛出 | 缓存命中额外校验 `state_.frame` 的 `frame_id/generation/from_frame_store/rgb`；新增 `json_number_matches_u64()` 安全比较引用字段（无符号/有符号/浮点/错误类型） |
| RH-05 | `replay_workspace.cpp` 侧车发现与像素计数 | `load_frame_store_sidecar` 与 `rebuild_generation` 对所有 observation payload 做 JSON 解析；旧日志含大块 Base64 时会在大日志重载时产生明显内存/CPU 峰值 | 侧车发现先用 `"frame_store"` 子串筛选再解析；`frames_with_pixels` 用标记子串快速计数，避免重载时解析全部 Base64 payload；保持既有计数/预览行为 |
| RH-06 | `core/frame_store.cpp` 写入器 | `current_bytes + record_total`、`kFileHeaderSize + record_total` 在极端预算/超大载荷下可能无符号溢出；`drop_oldest` 在压缩失败前已累加 `frames_evicted`，统计与文件状态不一致 | 使用 `record_total > max_bytes - current_bytes` 等安全减法判断；`payload_bytes` 增加 header 加法溢出防护；淘汰计数在 `compact_survivors()` 成功后再提交；补截断/单字节变异鲁棒性扫描测试 |
| RH-07 | `workbench_session.cpp` `save_experiment_json` | `WorkbenchSession` API 将实验 JSON 保存到其他目录时，侧车仍留在 `output_dir`，而 Manifest 记录的 `experiment.frames.bin` 相对于新日志目录不存在，回放找不到侧车 | 保存 JSON 后若目标目录与 `output_dir` 不同，flush 后将侧车复制到目标目录（同文件/equivalent 路径跳过），复制失败抛明确错误由调用方报告 |
| RH-08 | `workbench_ui/main.cpp` `summarize_event` | 时间线摘要对事件 payload 使用 `Json::value(...)`，字段类型意外变化时可抛异常，存在 GUI 交互路径崩溃隐患 | 改为 `unsigned_field/int_field/bool_field` 类型检查访问器（兼容 unsigned/signed、范围限制、浮点/类型不匹配回退默认值） |

## 2. 审阅结论（未发现需修改的问题）

- **RAII / 所有权**：`ExperimentFrameStore`、`FrameStoreReader`、`ReplayWorkspace` frame store reader、`WorkbenchController` frame store 均以 `std::unique_ptr<Impl>` / 值成员管理，禁用拷贝；`WorkbenchController` 成员声明顺序保证 `SimulationRuntime`（回调捕获 `this`）先于 `recorder_`/`frame_store_` 析构；`WorkbenchSession` 成员析构顺序保证 `source_`、`renderer_`、`controller_` 先于 `algorithm_slot_`/`vehicle_` 析构，未发现悬空回调。
- **文件/资源生命周期**：`std::fstream`/`std::ifstream`/`std::ofstream` 均 RAII 局部或成员持有；`compact_survivors()` 失败路径关闭流、清理临时文件（若原文件已被替换且 rename 失败则保留临时副本以免丢数据并标记 unhealthy，不继续写入）；`FrameStoreReader::read_payload` 每次局部打开读取，异常安全。
- **工作台异步运行时**：`LatestWinsTaskRunner` 线程在 `task_`/互斥量/条件变量之后声明并最后构造；`stop()/cancel_and_wait()` 通过互斥与 join 回收；`AlgorithmWorkspace`/`ModelWorkspace` 析构先 `async_.reset()` 等待 worker 线程结束，再销毁算法/模型后端（`onnx_`/`tflite_`、`DynamicAlgorithm`），未发现 UAF/泄漏；TSan/sanitizer 既有测试通过。
- **Renderer 双视角**：`render_scene_pass` 每次读回图像由 `ImageGuard` 释放，`RenderModeGuard` 保证异常时退出 3D/纹理模式；第二遍渲染复用同一 `RenderTexture` 顺序执行；`Impl` 部分初始化失败由 `Impl` 析构回收纹理/窗口；`compose_dual_view_image` 像素写入有边界检查与配置校验。
- **残留设计说明（非内存安全问题）**：`AlgorithmSlot` 旧后端 `on_shutdown` 由 `Entry` 析构触发，异步模式下若 worker 仍持有在途 `on_step` 的 `shared_ptr`，析构可能发生在 worker 线程（共享引用保证串行、无 UAF）；如插件依赖 GUI/主线程上下文，后续可考虑引入主线程延迟回收队列。`drop_oldest` 压缩为同步重写，高帧率下可能有 IO 抖动。

## 3. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug CTest | PASS | 45/45 passed（含新增元数据/载荷反例与 FGFS 截断/字节变异扫描） |
| WSL Ubuntu-24.04 ASan + UBSan | PASS | `tools/build-wsl.ps1 -Preset linux-gcc-sanitize`：45/45 passed，无 sanitizer 报告 |
| Renderer/GUI 构建与回放逻辑测试 | PASS | `build/render-poc` 构建 `fogrescue_workbench_gui`、`test_workbench_logic` 并运行 `core.workbench_logic` |
| GUI 侧车录制/回放回归 | PASS | 复用 `verify_workbench_gui.py --expect-frame-store` 与 `verify_replay_workspace.py --expect-frame-store --expect-frame-source store` |
| lint / clang-format / docs / baseline / review rules | PASS | `lint_cpp.py`、`check_docs.py`、`verify_baseline.py`、`check_review_rules.py` 全部 PASS |
| A11 车辆闭环 / A12 真实性标定 | BLOCKED | 维持未标定状态 |

## 4. 已知限制

- 本轮加固针对异常输入与资源生命周期，不改变 A11/A12 未标定状态与官方规则未确认事实。
- `drop_oldest` 压缩替换在 Windows 上仍可能在 `rename` 失败时回退 `remove + rename`，异常掉电瞬间不保证原子性；损坏/截断侧车由读取器拒绝并显式报错。
- Replay 仍为离线证据查看器，不支持世界状态重建、重渲染或分支重仿真。
