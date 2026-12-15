# 2026-12-15 实体行为 / C ABI v3 / 重仿真 / 生命周期审阅补充报告

审阅范围：新增动态实体行为引擎、运动学测试车辆、C ABI v3 适配与动态加载、离线重仿真、帧存储/回放以及工作台异步 workspace 的所有权与异常路径。重点检查业务逻辑、状态生命周期、RAII/野指针、内存泄漏与崩溃隐患。

## 1. 发现并修复的问题

| 编号 | 位置 | 问题 | 修复与验证 |
|---|---|---|---|
| R2-01 | `src/core/dynamic_algorithm.cpp` | `DynamicAlgorithm::accepts_task_kind()` 为查询 ABI v3 能力获取 `Impl::mutex`，而异步 worker 在插件 `on_step` 执行期间持有同一互斥锁；Runtime 主线程在多速率调度/观察步骤查询能力时可能被在途插件阻塞，形成 wall-clock 卡顿 | 在 `Impl` 中保存 `std::atomic<uint32_t> task_kind_mask` 能力快照（构造、成功 reload 后 release-store）；`accepts_task_kind` 改为 acquire-load，不再等待插件互斥锁；失败 reload 不改变旧 mask（旧插件保持生效能力）；测试覆盖 v2→v3→v2 热重载与失败 reload 后 capability 正确 |
| R2-02 | `src/core/entity_dynamics.cpp` | `validate_behavior_spec` 未校验 `path_mode` 枚举值；通过 C++ 直接构造的非法枚举会被当 pingpong 分支处理 | 增加 `path_mode ∈ {kLoop, kPingPong}` 校验；`core.entity_dynamics` 补充非法枚举拒绝测试 |
| R2-03 | `src/core/resimulation.cpp` | `parse_entity_dynamics` 对 `behaviors` 中未知 `path_mode` 静默回退 loop；`motions/paths/behaviors` 字段类型错误时 `array_or` 静默当空数组，可能悄悄丢失行为并生成错误基线 | 未知 behavior mode/path_mode 显式失败；对三者若存在但非数组显式失败；`core.resimulation` 补充错误类型 metadata 拒绝测试 |
| R2-04 | `src/core/entity_dynamics.cpp` 行为状态/所有权复查 | 行为状态与实体索引对齐、reset 重建默认状态、构造 PreparedBehavior 局部容器只在成员构造期使用；未发现悬空引用/UAF | 复查确认；`core.entity_dynamics`/`core.resimulation` 与 ASan/UBSan 测试通过 |
| R2-05 | 最近功能生命周期复查（`ExperimentFrameStore`、`ReplayWorkspace`、`WorkbenchSession` 车辆 `unique_ptr`、`CAlgorithmAdapter` 值类型 ops、`ResimulationPlan` 共享 `FrameStoreReader`、`LatestWinsTaskRunner`） | 核查流/纹理/插件句柄/唯一所有权与析构顺序 | 未发现新的泄漏、野指针或悬空回调；`WorkbenchSession` 先销毁 controller（含 runtime/worker）再销毁 vehicle；`DynamicAlgorithm::Impl` 先 shutdown 后释放 adapter/library；帧存储/读取器析构关闭句柄 |

## 2. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug CTest | PASS | 46/46 passed（含 v3 热重载 capability、行为 path_mode 校验、重仿真错误 metadata 拒绝） |
| WSL Ubuntu-24.04 ASan + UBSan | PASS | `tools/build-wsl.ps1 -Preset linux-gcc-sanitize`：46/46 passed，无 sanitizer 报告 |
| Windows MSVC Release CTest | PASS | 46/46 passed（配置本地模型运行库后） |
| lint / clang-format / docs / baseline / review rules | PASS | `lint_cpp.py`（162 files）、`check_docs.py`、`verify_baseline.py`、`check_review_rules.py` 全部 PASS |
| A11 车辆闭环 / A12 真实性标定 | BLOCKED | 维持未标定状态 |

## 3. 已知限制/说明

- `DynamicAlgorithm` capability 快照更新与 `Impl::mutex` 下 adapter 交换之间存在极短窗口；reload 仍应在 runtime 暂停时执行（既有文档约定），窗口期间主线程最多看到旧/一致能力位，不会产生 UAF 或错误调用数据竞争。
- `AlgorithmSlot` 异步模式下旧后端 `Entry` 析构可能发生在 worker 线程（共享引用保证串行与内存安全，无 UAF）；插件若依赖主线程销毁上下文需注意此前已记录的设计说明。
- 帧存储 `drop_oldest` 的 Windows rename 回退仍非掉电原子；行为引擎/重仿真等仍为未标定实验实现，A11/A12 保持 BLOCKED。
