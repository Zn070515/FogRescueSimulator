# 外部算法插件契约（C ABI v1/v2）

本文档补充 `include/fogrescue/c_api/fogrescue_algorithm.h` 的运行期与构建期约束，面向通过共享库接入的比赛算法插件。ABI 仍是实验性草案；所有约束均为实验/开发阶段约定，不表示官方竞赛协议。

## 1. 构建与 ABI

- 只通过 C ABI 头文件交换 POD 结构；不得在边界传递 C++ 类型、STL 容器、异常对象或 `std::string`。
- v1 插件必须导出 `fogre_algorithm_get_ops_v1` 并正确填写 `ops.struct_size`（等于 `sizeof(fogre_algorithm_ops_t)`）与 `ops.abi_version`（等于 `FOGRE_ALGORITHM_ABI_VERSION`）；`on_init`/`on_step` 必须非空，`on_reset`/`on_shutdown` 可为 NULL。
- v2 插件导出 `fogre_algorithm_get_ops_v2` 并填写 `fogre_algorithm_ops_v2_t`（`struct_size` 等于 `sizeof(fogre_algorithm_ops_v2_t)`，`abi_version` 等于 `FOGRE_ALGORITHM_ABI_VERSION_V2`）。`fogre_observation_view_v2_t` 提供可选帧、IMU、编码器与距离传感器（雷达/ToF）观测；传感器类观测可在无相机帧时独立触发 `on_step`。宿主优先加载 v2，未导出 v2 时回退 v1。
- 插件与宿主应为同一平台、同一架构，并尽量使用兼容的工具链/CRT（尤其 Windows：不要跨不同 MSVC 运行库/编译器版本分配后释放内存）；Linux 下避免用 `-Bsymbolic` 等破坏 RTTI/符号唯一性的选项（虽然 ABI 不传递 C++ 异常类型）。
- 头文件字段顺序与版本由 `tests/test_c_header.c` 的 C 兼容性检查与 `core.c_algorithm_adapter` 校验；修改字段必须评估 ABI 兼容并更新版本/测试。

## 2. 生命周期与线程

- `on_init` / `on_step` / `on_reset` / `on_shutdown` 由宿主串行调用（同步模式下在仿真线程，异步模式下 `on_step` 在宿主 worker 线程，生命周期回调在主线程且等待在途 `on_step` 完成）。
- 插件**不得**把宿主传入的 `fogre_observation_view_t`/`fogre_observation_view_v2_t`、`frame.data`、`range_sensors`、`debug_sink` 指针保存到 `on_step` 返回之后使用；这些指针只在本次调用期间有效。
- 插件若自行创建线程、定时器、异步回调或全局对象：
  - 必须在 `on_shutdown` 返回前停止并 join/回收所有线程与资源；
  - `dlclose`/`FreeLibrary` 时任何线程仍在该库代码栈帧中或仍持有库内函数/数据指针属于未定义行为；
  - 无法保证可安全卸载的插件应在文档中说明，并考虑宿主使用 `RTLD_NODELETE`（Linux）或保持加载到进程结束（Windows）的策略。
- 热重载先调用旧插件 `on_shutdown`，再释放适配器与共享库句柄；初始化失败会保留旧插件并返回错误。

## 3. 异常与回调边界

- C ABI 回调（`on_init`/`on_step`/`on_reset`/`on_shutdown`）必须自行捕获所有 C++ 异常；宿主虽然也会在 C++ 调用侧捕获，但异常穿过 C 编译栈帧或跨不同 ABI/unwinder 边界仍是未定义行为。
- 宿主注入的 debug sink 回调是 `noexcept` 并在内部吞掉分配异常，不会向插件抛异常；插件的 `emit_text`/`emit_detection` 字符串必须是有效、空终止的 UTF-8 C 字符串。
- 单次 `on_step` 的调试输出受宿主上限保护：文本最多复制 256 条、检测最多 1024 条，单条字符串最多 1024 字节（超出截断，超量丢弃）。后续 ABI 版本可能改为显式长度与上限。

## 4. 加载路径与依赖

- 宿主将插件路径规范化为绝对路径后加载：Windows 使用 `LoadLibraryExW` 并限制依赖搜索为插件目录与系统默认目录（不搜索当前工作目录）；Linux 使用 `dlopen(absolute_path, RTLD_NOW | RTLD_LOCAL)`。
- 插件的依赖库应放在插件同目录或系统标准搜索路径；不要依赖当前工作目录或 `LD_LIBRARY_PATH` 的隐式查找。

## 5. 宿主保障与已知限制

- 宿主侧已有：`AlgorithmSlot` 延迟旧后端 `on_shutdown` 直到在途 `on_step` 返回；异步 worker 线程 `stop/join`；实验/运行日志与状态导出；C ABI 结构版本/大小校验；debug sink 异常与输出上限；C 头文件字段顺序静态断言。
- 未实现：ABI 长度化字符串、场外定位传输（需规则确认）、沙箱隔离、插件崩溃隔离（插件段错误会终止宿主进程）、跨编译器 ABI 兼容性自动检测。

## 6. 示例插件与 Developer Preview

- `examples/algorithms/cv_road_centering.c` 与 `examples/algorithms/sensor_fusion_speed_guard.c` 是仅依赖 C ABI 头文件与标准 C 库的 v2 示例；默认 CMake 构建生成 `fogrescue_example_cv_road_centering` / `fogrescue_example_sensor_fusion_speed_guard` 共享库，并由 `core.sdk_examples` 通过 `DynamicAlgorithm` 真实加载验证。
- Developer Preview ZIP 包将示例动态库置于 `bin/`，头文件置于 `include/fogrescue/`，配置与文档置于 `share/FogRescue/`；完整说明、命令行示例与未标定限制见 [`DEVELOPER_PREVIEW.md`](DEVELOPER_PREVIEW.md)。
