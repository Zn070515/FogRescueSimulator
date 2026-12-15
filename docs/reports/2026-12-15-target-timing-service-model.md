# 2026-12-15 Target Timing 目标芯片算法服务时序模型验证报告

关联：[ADR-028](../adr/028-target-timing-service-model.md)、`docs/05_INTEGRATION.md`、[ADR-027](../adr/027-loongarch-cross-build-and-behavior-probe.md)

## 1. 完成内容

| 能力 | 状态 | 证据 |
|---|---|---|
| 目标时序调度器 | PASS | `TargetTimingScheduler`：单服务台 + 单 pending latest-wins、空闲间隔、重置、非法配置与时间溢出拒绝；`core.target_timing` 单元测试 |
| Runtime 集成 | PASS | 结果仅在真实可用后进入目标队列，按目标完成时间延迟应用；pending 替换丢弃；命令只在到期步提交；Reset 隔离；realtime 墙钟超预算记录 `target_deadline_missed` |
| 时序记录与遥测 | PASS | `AlgorithmTimingRecord` 新增目标开始/完成/服务时长与 miss；Workbench 实验日志、状态 JSON、遥测面板展示 |
| CLI 与 GUI 验证 | PASS | `--target-service-ms=15` 自动模式状态 `target_timing_enabled=true`、服务 15ms、目标完成/交付时序字段；`verify_workbench_gui.py --expect-target-service-ms 15` PASS |
| 跨架构行为探针扩展 | PASS | `fogre_behavior_probe` 增加 `target_timing` 调度序列；原生 x86_64 vs LoongArch64/QEMU 232 字段（68 浮点）全部等价 |
| 文档 | PASS | ADR-028、本报告、README/文档索引/审阅锚点更新 |

## 2. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug + CTest | PASS | 39/39 tests passed（新增 `core.target_timing`） |
| WSL ASan+UBSan | PASS | 39 项中 35 passed、4 skipped，无 sanitizer 报告 |
| LoongArch64 交叉编译 + QEMU CTest | PASS | 39 项中 35 passed、4 skipped，无失败 |
| 原生 vs LoongArch64 行为对比 | PASS | 232 字段 / 68 浮点，max_abs=0.000e+00、max_rel=0.000e+00 |
| GUI 自动验证（target timing 15ms） | PASS | 状态 JSON target 字段正确；`verify_workbench_gui.py --expect-target-service-ms 15` RESULT PASS |
| clang-tidy（core/algorithms） | PASS | 36 文件 clean |
| `lint_cpp.py` / clang-format | PASS | 139 文件通过 |
| 文档门禁 / 基线 / 审阅规则与自测 / actionlint | PASS | 见提交前最终门禁日志 |

## 3. 复现命令

```powershell
pwsh -NoProfile -File tools/build.ps1
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize
# LoongArch64 交叉（标准 Ubuntu 环境安装交叉 GCC/qemu-user-static 后）
cmake --preset linux-loongarch64-cross
cmake --build --preset linux-loongarch64-cross
ctest --preset linux-loongarch64-cross --output-on-failure --no-tests=error

cmake --build build/render-poc --target fogrescue_workbench_gui test_workbench_logic
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/target_timing_verify "ES1-142-B-P4=build/render_poc/verify_final/qr.png" --auto-steps=160 --target-service-ms=15 --screenshot=build/target_timing_verify/workbench.png --hidden
uv run --extra poc python tools/poc/verify_workbench_gui.py build/target_timing_verify --screenshot build/target_timing_verify/workbench.png --expect-target-service-ms 15
uv run --no-sync python tools/run_clang_tidy.py --build-dir build/windows-msvc-debug --clang-tidy "C:/Program Files/LLVM/bin/clang-tidy.exe" --paths src/core --paths src/algorithms
```

## 4. 已知限制

- `service_time_ns` 为实验配置，尚无真实 2K0300/2K0301 实测标定；不建模微架构、指令/缓存/内存带宽/外设延迟，不能作为正式性能预测。
- 结果入队时刻是 PC 真实计算完成时刻；目标时序模型模拟目标服务吞吐/延迟，不将 PC 执行周期换算成龙芯周期；不提供抢占/硬实时超时中断。
- 异步 worker 的 latest-wins 与目标时序队列 latest-wins 独立，存在两级丢弃语义；`target_timing_dropped_jobs` 统计目标队列 pending 替换数。
- 未实现数字/光学 HIL 协议，也不改变官方规则/任务判定语义。
