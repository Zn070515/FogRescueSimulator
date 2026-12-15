# 2026-12-15 系统正确性冲刺验证报告（FRS-35/36/37/38）

关联：[ADR-044](../adr/044-system-correctness-sprint.md)、[ADR-033](../adr/033-system-semantics-sprint.md)、[ADR-038](../adr/038-c-abi-v3-multirate-task-kinds.md)、[ADR-039](../adr/039-experimental-entity-behaviors.md)、[DEVELOPER_PREVIEW.md](../DEVELOPER_PREVIEW.md)

## 1. 完成内容

| 编号 | 状态 | 实现与测试证据 |
|---|---|---|
| SC-01 按任务类型执行服务调度（FRS-35） | PASS | `TargetTimingScheduler` execution-service 模式：Observation latest-wins 独立槽；Decision/Control 独立等待槽+绝对 deadline+加权公平 credits+EDF/优先级/释放时间确定性平局；Emergency 有界(64)粘性 FIFO 不被普通任务覆盖，满时显式 `accepted=false`；事件/结果携带 task_kind、release/deadline/deadline_missed；result-latency legacy 行为保持 |
| SC-02 任务生命周期统计与 TimingRecord 元数据（FRS-36） | PASS | 新增 `AlgorithmTaskStats` 与 `SimulationRuntime::algorithm_task_stats(kind)`：released/started/completed/dropped/deadline_missed 分离（同步、异步 worker 原子 started、execution-service、result-latency、Emergency 拒绝/替换）；`AlgorithmTimingRecord` 增加 `task_kind/release_time_ns/start_time_ns`，无帧任务 `observation_time_ns=release_time_ns`；旧 task_steps 保留为释放计数；Workbench `algorithm_timing` 事件与 `telemetry.task_stats` 导出 |
| SC-03 双域实体行为位姿（FRS-37） | PASS | `EntityDynamicsEngine::update_step(time,dt,physical_vehicle_pose,virtual_vehicle_pose)`；物理实体用物理位姿、虚拟实体用虚拟任务位姿；旧单姿态重载保留；Runtime 将定位采样提前，先计算虚拟任务位姿再更新实体/碰撞/任务；构造/reset 先后顺序修正并传双域初始位姿；Invalid Display 下虚拟行为收到 NaN 不推断真值 |
| SC-04 定位缺失/失效回退策略（FRS-38） | PASS | `RuntimeConfig.localization_pose_policy` 与渲染策略一致（默认 Hold Last）；VirtualObservedPose 无有效样本时 Hold Last 用上次有效或初始虚拟位姿、Initial Pose 用初始、GroundTruthFallback 仅显式调试、Invalid Display 抑制虚拟碰撞/任务（物理碰撞继续）；WorkbenchSession 透传；Manifest `run_config.localization_pose_policy` 记录与 `fogrescue_resim` 重建（旧 Manifest 默认 hold_last） |
| SC-05 跨子系统反例测试 | PASS | `test_target_timing` 新增直接调度策略/覆盖/截止时间测试与 Runtime 25ms 服务/20ms Decision/5ms Control/Emergency 统计与时间戳测试；`test_entity_dynamics` 新增双域单元测试与非恒等 `offset_x_m=5` Runtime 集成测试；`test_runtime_control` 新增 Hold Last/Initial Pose/Invalid Display/GroundTruthFallback 启动窗口反例 |
| SC-06 文档与索引 | PASS | 新增 ADR-044/本报告，更新 README/DEVELOPER_PREVIEW/`docs/README.md`/`docs/adr/README.md` |

## 2. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug 全量 CTest | PASS | 48/48 passed（新增断言全部通过，既有测试无回归） |
| Windows MSVC Release 全量 CTest | PASS | 48/48 passed |
| WSL Ubuntu-24.04 ASan+UBSan | PASS | `tools/build-wsl.ps1 -Preset linux-gcc-sanitize`：48/48 passed，无 sanitizer 报告 |
| LoongArch64 交叉编译 + QEMU CTest | PASS | `tools/build-wsl.ps1 -Preset linux-loongarch64-cross`：44 Passed，4 个模型运行库测试按预设 Skipped，0 failed |
| WSL clang-tidy（src/core + src/algorithms） | PASS | `run_clang_tidy.py --build-dir build/linux-gcc-debug --paths src/core --paths src/algorithms`：41 files clean |
| FRS-35 调度验证 | PASS | `core.target_timing`：Emergency 不被普通任务覆盖且优先服务；Observation 仅替换 Observation；Decision/Control 独立等待并最终获得服务；deadline_missed 正确标记 |
| FRS-36 指标验证 | PASS | `core.target_timing` Runtime 用例：Decision/Control released/started/completed/dropped/deadline_missed 关系成立且算法调用数==started；Emergency released/started/completed=1/1/1、dropped=0，TimingRecord 类型/释放/开始/应用/目标时间一致；reset 清零 |
| FRS-37 双域验证 | PASS | `core.entity_dynamics`：虚拟行人只响应虚拟近邻；物理障碍只响应物理近邻；Runtime `offset_x_m=5` 下虚拟行人停让；旧单姿态测试保持通过 |
| FRS-38 启动/失效验证 | PASS | `core.runtime_control`：无样本窗口 Hold Last/Initial/Invalid Display 均不进入任务区域，显式 GroundTruthFallback 才触发；有效样本 observed pose 既有测试通过 |
| lint / clang-format / docs / baseline / review rules | PASS | `lint_cpp.py`、`check_docs.py`、`verify_baseline.py`、`check_review_rules.py` 全部 PASS |
| A11/A12 | BLOCKED | 未标定状态保持不变 |

## 3. 复现命令（仓库根目录）

```powershell
pwsh -NoProfile -File tools/build.ps1
pwsh -NoProfile -File tools/build.ps1 -Preset windows-msvc-release -Clean
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-loongarch64-cross
# 在 WSL 仓库根目录运行 clang-tidy
cmake --preset linux-gcc-debug && python3 tools/run_clang_tidy.py --build-dir build/linux-gcc-debug --paths src/core --paths src/algorithms --jobs 2

uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
uv run --no-sync python tools/review/check_review_rules.py
```

## 4. 已知限制

- 调度权重（Observation 1 / Decision 1 / Control 2）与 Emergency 队列上限 64 为内部实验常数，未暴露 CLI/Manifest 配置；目标服务时间仍是未标定工程假设。
- Result-latency 模式仍为 legacy 单 latest-wins 结果槽，不提供 execution-service 的多类型等待策略。
- Invalid Display 下虚拟任务判定/虚拟碰撞被抑制且任务引擎该步不推进（物理碰撞继续）；官方失效期间规则未确认。
- 双域实体行为仍只覆盖实验脚本化 dwell/yield，不是完整行人行为机；A11/A12 保持 BLOCKED。
