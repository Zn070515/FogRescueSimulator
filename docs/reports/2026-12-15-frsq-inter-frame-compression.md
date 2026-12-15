# 2026-12-15 FRSQ 帧间预测（I/P 帧）与 FGFS v3 验证报告

关联：[ADR-042](../adr/042-frsq-inter-frame-compression.md)、[ADR-041](../adr/041-frsq-lossless-frame-compression.md)、[DEVELOPER_PREVIEW.md](../DEVELOPER_PREVIEW.md)

## 1. 完成内容

| 编号 | 状态 | 实现与测试证据 |
|---|---|---|
| FI-01 FRSQ 帧间 P 帧编码 | PASS | `core/frame_codec` 新增 `kFrsqInter=2`、`frsq_compress_inter/decompress_inter`：16×16 块、SKIP 块游程（1..128）、±8 整数 MV 两阶段 SAD 运动估计/无损运动补偿、零 MV/MV 残差/精确 MV/INTRA raw 块模式；残差 COPY run + 预测基准 QOI 风格 DIFF/LUMA/INDEX/RAW；输出 ≤ raw-1 否则 nullopt；解码严格校验命令/MV/游程/保留码/尾随字节 |
| FI-02 FGFS v3 链式侧车 | PASS | 文件/记录格式版本 3；v2/v3 112B 记录头 `codec=2` 表示 P 帧依赖前一条记录；Reader 兼容 v1/v2/v3，拒绝 v2 中的 inter、首记录 inter、前驱格式不匹配；顺序/随机链解码带最近帧缓存并校验 stored/raw CRC |
| FI-03 写入策略、GOP 与淘汰链完整性 | PASS | `FrameStoreCompression::kAutoFrsqInter` 默认，`max_inter_frames` 默认 30（0 禁用）；同时计算 intra/inter 选更小且严格小于 raw，否则回退 raw；尺寸/格式变化/GOP 超限/参考缺失强制独立关键帧；`drop_oldest` 淘汰按独立关键帧边界截断，参考将被全部淘汰时改独立编码；压缩重写保留链完整性 |
| FI-04 工作台/Manifest/CLI/统计 | PASS | Manifest `format_version=3`、`compression=auto_frsq_inter|auto_frsq|raw`、`max_inter_frames`；state 导出 `frames_inter`/`compression`/`max_inter_frames`；CLI `--frame-store-compression` 与 `--frame-store-gop=N`；Replay/Resim 透明读取链式侧车 |
| FI-05 测试/模糊/基准 | PASS | `test_frame_codec` 增加 inter 往返、SKIP/MV/残差/索引/INTRA 回退/部分块/全畸形/全变异扫描；`test_frame_store` 增加 GOP 码型、顺序/随机链读取、intra-only、v2 拒绝 inter、首记录 inter 拒绝、淘汰后链解码、v1/v2 兼容；`fuzz_parsers` 增加 inter 模式；`fogrescue_frame_codec_bench` 镜像 intra/inter 选择并支持 `--gop/--rewrite` |
| FI-06 文档与实测 | PASS | 新增 ADR-042/本报告，更新 README/DEVELOPER_PREVIEW/索引/`verify_workbench_gui.py`；真实录制与 GUI 端到端验证通过 |

## 2. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug 全量 CTest | PASS | 47/47 passed |
| Windows MSVC Release 全量 CTest | PASS | 47/47 passed |
| WSL Ubuntu-24.04 ASan+UBSan | PASS | `tools/build-wsl.ps1 -Preset linux-gcc-sanitize`：47/47 passed，无 sanitizer 报告 |
| LoongArch64 交叉编译 + QEMU CTest | PASS | `tools/build-wsl.ps1 -Preset linux-loongarch64-cross`：43 Passed，4 个模型运行库测试按预设 Skipped，0 failed |
| WSL clang-tidy（src/core + src/algorithms） | PASS | `run_clang_tidy.py --build-dir build/linux-gcc-debug --paths src/core --paths src/algorithms`：41 files clean |
| 真实 GUI 录制 + 校验（FGFS v3） | PASS | 7 帧 8,164,800 原始字节 → 侧车 40,073 字节（payload 39,273，207.90x；较 intra-only 171,158 字节缩小 4.36x，较 FGFS v2 文件 171,958 字节缩小 4.29x）；`frames_inter=6/7`；`verify_workbench_gui.py --expect-frame-store` RESULT PASS |
| 真实 GUI Replay 回放 | PASS | `verify_replay_workspace.py --expect-frame-store --expect-frame-source store` RESULT PASS，链式 inter 侧车帧解码成功 |
| 压缩侧车重仿真 | PASS | `fogrescue_resim --algorithm=demo`：`matches_original=true`，34 事件匹配/0 不匹配，2 尾随 pending 帧按既有语义告警跳过 |
| 基准（真实录制 8 组） | PASS | `fogrescue_frame_codec_bench`：全部 `decode_failures=0 roundtrip_failures=0`；总压缩比 71.19x–207.90x（相对 intra-only 缩小 1.61x–4.36x）；`--rewrite` 实测 v3 文件大小与估算一致 |
| lint / clang-format / docs / baseline / review rules | PASS | `lint_cpp.py`、`check_docs.py`、`verify_baseline.py`、`check_review_rules.py` 全部 PASS |
| 全量 GUI 构建（Render 目标） | PASS | `build/render-poc` 构建 `fogrescue_workbench_gui` 成功并运行 |
| A11 车辆闭环 / A12 真实性标定 | BLOCKED | 未标定状态保持不变 |

## 3. 基准明细与复现命令（仓库根目录）

```powershell
# 全量测试 / 静态检查
pwsh -NoProfile -File tools/build.ps1
pwsh -NoProfile -File tools/build.ps1 -Preset windows-msvc-release -Clean
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-loongarch64-cross
uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
uv run --no-sync python tools/review/check_review_rules.py

# 帧间编解码基准与真实写入
build/windows-msvc-release/poc/frame_codec_bench/fogrescue_frame_codec_bench.exe build/resim_run/rec2/experiment.frames.bin --rewrite build/inter_rewrite_check.frames.bin
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/inter_gui_out "ES1-142-B-P4=build/render_poc/qr.png" --frame-store=on --frame-store-budget-mb=64 --frame-store-stride=1 --auto-steps=80 --screenshot=build/inter_gui_out/workbench.png --hidden
uv run --extra poc python tools/poc/verify_workbench_gui.py build/inter_gui_out --screenshot build/inter_gui_out/workbench.png --expect-frame-store
build/windows-msvc-debug/poc/resim/fogrescue_resim.exe build/inter_gui_out/experiment.json --algorithm=demo --out=build/inter_resim_out.json --report=build/inter_resim_report.json
```

真实录制基准明细：

| 数据集 | 帧数 | 原始字节 | intra-only 字节 | inter 选择后字节 | 总压缩比 | 相对 intra | 压缩 ms（含 intra+inter 候选） | 解压 ms |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `build/resim_run/rec2/experiment.frames.bin` | 17 | 19,828,800 | 443,517 | 269,133 | 73.68x | 1.65x | 33.63 | 4.78 |
| `build/behavior_run/experiment.frames.bin` | 22 | 25,660,800 | 573,694 | 149,370 | 171.79x | 3.84x | 26.07 | 5.01 |
| `build/kinematic_run/rec/experiment.frames.bin` | 12 | 13,996,800 | 304,012 | 112,090 | 124.87x | 2.71x | 15.49 | 3.06 |
| `build/resim_run/rec/experiment.frames.bin` | 10 | 11,664,000 | 263,266 | 163,842 | 71.19x | 1.61x | 19.16 | 3.15 |
| `build/review_run/rec/experiment.frames.bin` | 6 | 6,998,400 | 147,922 | 55,102 | 127.01x | 2.69x | 5.92 | 1.87 |
| `build/framestore_run/rec/experiment.frames.bin` | 5 | 5,832,000 | 125,914 | 65,268 | 89.36x | 1.93x | 6.48 | 1.58 |
| `build/framestore_run/ring/experiment.frames.bin` | 3 | 3,499,200 | 75,482 | 42,352 | 82.62x | 1.78x | 3.24 | 1.23 |
| 真实 GUI v3 录制 `build/inter_gui_out/experiment.frames.bin` | 7 | 8,164,800 | 171,158 | 39,273 | 207.90x | 4.36x | 6.29 | 1.80 |

## 4. 已知限制

- P 帧依赖前一记录：随机访问需从关键帧顺序解码（Reader 仅缓存最近一帧；GOP 默认 30 可通过 `--frame-store-gop` 调小）；首条记录必须独立；单条 inter 记录脱离链不可解码。
- 运动搜索为 ±8 整数像素两阶段 SAD，未实现 H.264/H.265 的亚像素/可变块/多参考/B 帧/变换/CABAC/去块滤波；残差为 QOI 风格字节码，高运动/高熵帧自动退化 intra/raw。
- 压缩耗时高于仅 intra（约 1.0–2.0 ms/帧 vs 约 0.4 ms/帧，Release 单线程，因同时评估 intra 与 inter 候选），换存储下降 1.6–4.4x。
- 仍为同步逐帧 flush 与同步淘汰重写；Review FRS-42/FRS-43 仍开放；仅打包 stride 帧启用 inter，padding stride 回退 raw。
