# 2026-12-15 全面审核问题修复冲刺验证报告（FRS-39–FRS-52）

关联：[ADR-045](../adr/045-audit-fixes-sprint.md)、[ADR-044](../adr/044-system-correctness-sprint.md)、[ADR-043](../adr/043-experiment-video-export.md)、[ADR-042](../adr/042-frsq-inter-frame-compression.md)、[ADR-040](../adr/040-offline-resimulation-rerender.md)、[ADR-036](../adr/036-offline-resimulation-and-branch-execution.md)

## 1. 完成内容

| 编号 | 状态 | 实现与测试证据 |
|---|---|---|
| FRS-44 异步 Worker 跨任务队列 | PASS | `SimulationRuntime::Worker` 改为 Observation/Decision/Control 独立 latest-wins 槽 + Emergency 有界 FIFO(64) 不被普通任务覆盖；`test_runtime_async` 阻塞 Worker 同时排队 Observation/Decision/Control/Emergency，验证 frame2 仅被 frame3 替换、emergency 正常运行、各类计数正确 |
| FRS-45 按任务类型目标服务时间与过期策略 | PASS | `TargetTimingConfig` 增加四类 `*_service_time_ns` 与 `service_time_for()`、`TargetLateResultPolicy{kApply,kDrop}`；调度器/Runtime/TimingRecord/Manifest/重仿真/工作台 CLI 使用按类型服务时间；`test_target_timing` 验证 15/10/5/30/20ms 服务时间、deadline_missed 与 late-drop 不应用控制结果；`test_resimulation` 验证 Manifest 重建 |
| FRS-46 任务生命周期分离与唯一 ID、取消事件 | PASS | `AlgorithmTaskStats` 增加 `computed/delivered/completed/cancelled/result_dropped`；Result Latency 覆盖计为 `computed+result_dropped`；epoch 切换逐项取消/丢弃并触发 `AlgorithmTaskEvent`；`ObservationBundle/AlgorithmTimingRecord` 带跨代唯一 `task_id`，工作台写 `task_event`/`algorithm_timing.task_id` 与完整 `task_stats`；`test_target_timing`/`test_runtime_async`/`test_workbench` 验证计数、事件与唯一 ID |
| FRS-47 Invalid Display 任务规则有效性 | PASS | `MissionEngine::update(..., virtual_pose_valid)`：无效时区域规则冻结/复位停留与连续性，超时与（物理）碰撞继续；Runtime 不再跳过 MissionEngine；`test_mission` 验证失效间隔不累计停留、超时/物理碰撞仍触发、恢复后重新计时且不伪造离开；`test_runtime_control` 验证 Invalid Display 下超时事件仍记录 |
| FRS-39 固定输入/闭环重仿真一致性 | PASS（API 与 core 测试） | observation 事件记录 `sensor_inputs`/`localization_input`；固定输入模式由 Runtime `observation_input_synthesizer` 注入录制传感器/定位快照（不混入新轨迹合成值）；新增 `ResimulationMode::kClosedLoop` + `ClosedLoopFrameProvider` 由新快照生成视觉观测；`test_resimulation` 验证替换算法收到与录制快照完全一致的传感器值、闭环模式按捕获计划生成新帧与不可比报告、无 provider 显式报错 |
| FRS-40 算法/模型切换资产身份 | PASS（实现与编译） | `WorkbenchSession` 切换 Demo/Plugin/Model 及修改参数时按实际路径重算 SHA-256 资产、移除旧算法/模型资产、更新 `algorithm_id/model_id/algorithm_config` 与 state `model_id`；`WorkbenchController::update_metadata` 刷新 Manifest/日志；`test_workbench` 验证 metadata 更新与导出；GUI 目标编译通过 |
| FRS-41 generation 级 Manifest | PASS | `ExperimentRecorder`/`ExperimentLog` 支持 `generation_manifests`；`WorkbenchController` 构造/reset/更新时登记当前与后续代际 Manifest；重仿真按目标 generation 选择 Manifest 并拒绝全局 metadata 与最新代际不一致；`test_workbench` 与 `test_resimulation` 验证 gen1/gen2 不同算法身份与选择 |
| FRS-42 异步录制不阻塞仿真 | PASS（单侧车后台 writer/compaction） | `ExperimentFrameStore` 支持 `async_writes`（工作台默认开启）：不可变快照 + 有界队列 + 后台 CRC/压缩/写盘/淘汰重写线程，`flush/close/save` 排空；`drop_new` 入队预算拒绝、`kDroppedQueue`、统计快照；`test_frame_store`/`test_workbench_frame_store` 验证顺序、压缩链、预算拒绝、析构排空；说明：仍为单 FGFS 文件后台重写而非多段文件 |
| FRS-43 文件替换事务安全 | PASS | 新增 `replace_file_safely`：先写完整临时文件再原子替换，Windows `MoveFileExW` 失败时备份-回滚保留原文件；压缩重写与视频导出共用；`test_frame_store` 验证成功替换与缺失临时文件失败保留原文件 |
| FRS-48 视频导出 generation/帧引用筛选 | PASS | `fogrescue_video_export --generation=N`；实验 JSON 输入默认最新 generation 并使用日志 observation 精确 `frame_store.record_index` 顺序（校验存在性/generation/frame_id）；侧车直出可整档或按 generation 过滤；`test_video_export_cli` 进程级验证日志 gen2/gen1 与侧车 gen2/全部帧数及时间轴 |
| FRS-49 HTML 原始时间轴与速度控制 | PASS | 播放器按 `times[]` 二分推进，支持 0.25×/0.5×/1×/2×、循环与抽样真实时长显示；`test_video_export_cli` 检查 times 数组、speed 控件、`frameAt` 与不再使用 `interval=1000/fps` |
| FRS-50 HTML PNG 压缩 | PASS | `encode_rgb8_png` 实现固定 Huffman LZ77 DEFLATE 并与 stored 取小；`test_video_export` 用独立 C++ inflate 解码平缓/噪声图并断言 4x+ 收缩与回退上界；手动 Python `zlib.decompress` 校验 64×48 合成帧 poster.png 2530B vs raw 9216B 逐字节一致；`test_video_export_cli` HTML < raw 总字节 |
| FRS-51 帧间模糊测试多块/边界尺寸 | PASS | `fuzz_parsers.cpp` 尺寸覆盖 1–65 及 15/16/17/31/32/33，新增 17×16 多块 inter 与 33×32 intra 种子；`core.fuzz_smoke` 通过 |
| FRS-52 FFmpeg 生命周期与输出保护 | PASS | `H264Pipe` 后台写线程+有界队列、POSIX fork/exec 管道忽略 SIGPIPE、写失败返回 false、Windows/Linux 等待超时杀子进程返回 124；导出全文件 temp+原子替换，失败/超时/空输出不删除已有 `video.mp4`；`test_video_export` 直接验证 ok/early-exit/hang(124)，`test_video_export_cli` 验证 exit-early/hang/empty 保留原文件、ok 原子替换与无 tmp 残留 |

## 2. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug 全量构建 + CTest | PASS | `cmake --build --preset windows-msvc-debug` + `ctest --preset windows-msvc-debug`：49/49 passed |
| Windows MSVC Release 全量构建 + CTest | PASS | `cmake --build --preset windows-msvc-release` + `ctest --preset windows-msvc-release`：49/49 passed |
| 图形工作台 GUI 目标编译 | PASS | `cmake --build build/render-poc --target fogrescue_workbench_gui` 成功 |
| WSL Ubuntu-24.04 ASan+UBSan | PASS | `tools/build-wsl.ps1 -Preset linux-gcc-sanitize`：49/49 passed（含 Linux POSIX H264Pipe 与视频导出 CLI 进程测试） |
| WSL Ubuntu-24.04 ThreadSanitizer | PASS | `tools/build-wsl.ps1 -Preset linux-gcc-tsan`：49/49 passed，无 TSan 报告 |
| WSL Ubuntu-24.04 clang-tidy | PASS | `tools/run_clang_tidy.py --build-dir build/linux-gcc-debug --paths src/core --paths src/algorithms`：42/42 clean |
| WSL Ubuntu-24.04 LoongArch64 交叉 + QEMU | PASS | `tools/build-wsl.ps1 -Preset linux-loongarch64-cross`：44 passed，5 skipped（4 个模型运行库 + `core.video_export_cli` 交叉模拟器无法直接 exec 子进程故跳过），0 failed |
| C++ 安全 lint / clang-format | PASS | `uv run python tools/lint_cpp.py`：177 文件 PASS，3 项 reviewed c-alloc |
| Review 架构规则门禁 | PASS | `uv run --no-sync python tools/review/check_review_rules.py`：14 规则 PASS（1 reviewed exception） |
| 文档链接与基线校验 | PASS | `uv run python tools/check_docs.py` PASS；`uv run python tools/verify_baseline.py` 15/15 PASS |
| Python 外部 PNG zlib 校验 | PASS | 手动脚本创建 64×48 FGFS 侧车并导出：`poster.png` 2530B，`zlib.decompress` 解码与原始 RGB 逐字节一致，HTML 嵌入 base64 与 poster 相同 |
| A11 实车闭环 / A12 真实性标定 | BLOCKED | 未标定状态保持不变，不假定车辆/舵机/官方规则参数 |

## 3. 复现命令（仓库根目录）

```powershell
cmake --build --preset windows-msvc-debug
ctest --preset windows-msvc-debug --output-on-failure
cmake --build --preset windows-msvc-release
ctest --preset windows-msvc-release --output-on-failure
cmake --build build/render-poc --target fogrescue_workbench_gui

uv run python tools/lint_cpp.py
uv run --no-sync python tools/review/check_review_rules.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
```

## 4. 已知限制

- 异步帧存储仍写单一 FGFS v3 侧车文件；淘汰在后台 writer 内压缩重写存活记录，而非多段文件删除整段。
- 固定输入重仿真对旧日志（无 `sensor_inputs`/`localization_input`）在配置了传感器时提供空传感器输入，保持“全固定、不掺新轨迹”语义；闭环重仿真的视觉生成需调用方提供 `ClosedLoopFrameProvider`，core-only `fogrescue_resim` 明确拒绝 `--mode=closed-loop`。
- `--target-*-service-ms` 与 `late_result_policy` 仍是未标定工程配置；`kDrop` 会丢弃迟到结果（仍记录 TimingRecord）。
- POSIX `H264Pipe`、`replace_file_safely` 路径已在 WSL Linux ASan+UBSan/TSan 中实际执行通过；LoongArch64/QEMU 下因用户态模拟器无法直接 exec 目标架构子进程，`core.video_export_cli` 与 `core.video_export` 的子进程段按设计跳过/仅跑编解码单元测试。
- 未改动 `MANIFEST.json` 基线文档文件；新增 ADR/报告仅追加。
