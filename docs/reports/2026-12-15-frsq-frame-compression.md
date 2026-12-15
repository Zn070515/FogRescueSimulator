# 2026-12-15 FRSQ 无损帧编码与 FGFS v2 侧车验证报告

关联：[ADR-041](../adr/041-frsq-lossless-frame-compression.md)、[ADR-035](../adr/035-binary-frame-store-and-replay.md)、[DEVELOPER_PREVIEW.md](../DEVELOPER_PREVIEW.md)

## 1. 完成内容

| 编号 | 状态 | 实现与测试证据 |
|---|---|---|
| FC-01 FRSQ 无损编解码 | PASS | 新增 `include/fogrescue/core/frame_codec.hpp` / `src/core/frame_codec.cpp`：QOI 风格 INDEX/DIFF/LUMA/RUN（内联 1..62 + 0xFF 长 RUN）/RGB raw；支持打包 RGB8/BGR8/GRAY8；输出上限 `raw.size()-1`，不可压缩返回 nullopt；解码严格校验截断/操作码/溢出/尾随字节并抛 `FrameCodecError` |
| FC-02 FGFS v2 格式与 v1 兼容 | PASS | `frame_store` 记录头 88→112 字节（追加 codec/stored_crc32/stored_bytes/reserved）；文件版本 2；writer 默认 `kAutoFrsq` 每记录选择 raw 或 FRSQ；读取器兼容 v1（88B raw）与 v2，校验 stored/raw 双 CRC、codec、reserved、压缩 stride 与边界；压缩淘汰按 stored 字节复制并保留 record_index |
| FC-03 配置/统计/工作台集成 | PASS | `FrameStoreCompression`、`FrameStoreStats.frames_compressed/stored_payload_bytes_written`、`FrameStoreRecordInfo.codec/stored_bytes/stored_crc32`；Manifest `recording.frame_store.compression` + `format_version=2`；`workbench_state.json` 导出新统计；CLI `--frame-store-compression=auto_frsq|raw`；Replay/Resim 透明读取压缩侧车 |
| FC-04 测试、模糊测试与基准工具 | PASS | 新增 `tests/test_frame_codec.cpp`（`core.frame_codec`，含 RUN 边界、高熵回退、畸形流、全截断/单字节翻转变异）；`tests/test_frame_store.cpp` 增加压缩往返、噪声回退、坏头字段、stored/raw CRC 损坏、v1 兼容夹具；`tests/fuzz_parsers.cpp` 增加 FRSQ 模式；新增 `poc/frame_codec_bench` 基准工具 |
| FC-05 文档与实测 | PASS | 新增 ADR-041/本报告，更新 README/DEVELOPER_PREVIEW/文档索引/verify_workbench_gui.py；真实录制打包与基准见下 |

## 2. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug 全量 CTest | PASS | 47/47 passed（新增 `core.frame_codec`） |
| Windows MSVC Release 全量 CTest | PASS | 47/47 passed |
| WSL Ubuntu-24.04 ASan+UBSan | PASS | `tools/build-wsl.ps1 -Preset linux-gcc-sanitize`：47/47 passed，无 sanitizer 报告 |
| WSL Linux clang-tidy（src/core） | PASS | `run_clang_tidy.py --build-dir build/linux-gcc-debug --paths src/core`：35 files clean |
| LoongArch64 交叉编译 + QEMU CTest | PASS | `tools/build-wsl.ps1 -Preset linux-loongarch64-cross`：43 passed，4 个模型运行库测试按预设 Skipped |
| 真实 GUI 录制 + 校验 | PASS | `fogrescue_workbench_gui --frame-store=on --frame-store-stride=1 --auto-steps=80`：7 帧 8,164,800 原始字节 → 侧车 171,958 字节（47.70x）；`verify_workbench_gui.py --expect-frame-store` 全部 PASS（FGFS v2、compressed≤stored、stored≤raw、Manifest 身份、无 Base64 重复） |
| 真实 GUI Replay 回放 | PASS | `verify_replay_workspace.py --expect-frame-store --expect-frame-source store` RESULT PASS，压缩侧车帧解码成功 |
| 压缩侧车重仿真 | PASS | `fogrescue_resim --algorithm=demo`：`matches_original=true`，34 事件匹配/0 不匹配，2 尾随 pending 帧按既有语义告警跳过 |
| FRSQ 基准（真实录制） | PASS | 7 个既有侧车/真实录制数据集全部 0 往返失败；主要合成渲染帧压缩比 44.7–47.7x，压缩 ~2.3–2.8 GB/s、解压 ~1.4–1.6 GB/s（Release） |
| lint / clang-format / docs / baseline / review rules | PASS | `lint_cpp.py`、`check_docs.py`、`verify_baseline.py`、`check_review_rules.py` 全部 PASS |
| 全量 GUI 构建（Render 目标） | PASS | `build/render-poc` 构建 `fogrescue_workbench_gui` 成功并运行 |
| A11 车辆闭环 / A12 真实性标定 | BLOCKED | 未标定状态保持不变 |

## 3. 基准与复现命令（仓库根目录）

```powershell
# 全量测试
pwsh -NoProfile -File tools/build.ps1
pwsh -NoProfile -File tools/build.ps1 -Preset windows-msvc-release -Clean
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize

# 基准与真实录制（Release/GUI 需按预设构建）
build/windows-msvc-release/poc/frame_codec_bench/fogrescue_frame_codec_bench.exe build/resim_run/rec2/experiment.frames.bin --rewrite build/frame_codec_bench_v2.bin
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/compress_gui_out "ES1-142-B-P4=build/render_poc/qr.png" --frame-store=on --frame-store-budget-mb=64 --frame-store-stride=1 --auto-steps=80 --screenshot=build/compress_gui_out/workbench.png --hidden
uv run --extra poc python tools/poc/verify_workbench_gui.py build/compress_gui_out --screenshot build/compress_gui_out/workbench.png --expect-frame-store
build/windows-msvc-debug/poc/resim/fogrescue_resim.exe build/compress_gui_out/experiment.json --algorithm=demo --out=build/compress_resim_out.json --report=build/compress_resim_report.json

uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
uv run --no-sync python tools/review/check_review_rules.py
```

真实录制基准明细：

| 数据集 | 帧数 | 原始字节 | 编码字节 | 压缩比 | 压缩 ms | 解压 ms |
|---|---:|---:|---:|---:|---:|---:|
| `build/resim_run/rec2/experiment.frames.bin` | 17 | 19,828,800 | 443,517 | 44.71x | 8.27 | 11.82 |
| `build/behavior_run/experiment.frames.bin` | 22 | 25,660,800 | 573,694 | 44.73x | 8.95 | 16.92 |
| `build/kinematic_run/rec/experiment.frames.bin` | 12 | 13,996,800 | 304,012 | 46.04x | 5.74 | 8.40 |
| `build/resim_run/rec/experiment.frames.bin` | 10 | 11,664,000 | 263,266 | 44.31x | 4.81 | 6.99 |
| `build/review_run/rec/experiment.frames.bin` | 6 | 6,998,400 | 147,922 | 47.31x | 2.76 | 4.17 |
| `build/framestore_run/rec/experiment.frames.bin` | 5 | 5,832,000 | 125,914 | 46.32x | 2.27 | 3.48 |
| `build/framestore_run/ring/experiment.frames.bin` | 3 | 3,499,200 | 75,482 | 46.36x | 1.20 | 2.28 |
| 真实 GUI v2 录制 `build/compress_gui_out/experiment.frames.bin` | 7 | 8,164,800 | 171,158 | 47.70x | 2.77 | 4.79 |

对照（同一 `rec2` 原始帧，Python `zlib.compress` 实测含调用开销）：zlib level 1 = 539,861 字节（36.73x，5.8 ms）、level 6 = 321,404 字节（61.69x，27.6 ms）、level 9 = 291,101 字节（68.12x，101.9 ms）；FRSQ = 443,517 字节（44.71x，8.27 ms）。zlib level 6 静态压缩率约高 27%，FRSQ 以更低的开销与零外部依赖、单帧随机访问保持高吞吐。高熵随机帧由 `core.frame_codec` 与 `core.frame_store` 验证为回退 raw、不膨胀。

## 4. 已知限制

- FRSQ 仅单帧像素编码，不利用帧间冗余，不是视频编码；高熵帧与 padding stride 帧回退 raw。
- 仍为同步逐帧 flush + 同步压缩淘汰重写，未实现异步写队列/分段文件/事务替换（Review FRS-42/FRS-43 仍开放）；压缩降低了写入与重写字节量，但不消除仿真线程 IO 阻塞。
- FGFS v2 记录头比 v1 多 24 字节；最小预算 `max_bytes` 需容纳 `16+112+1`。
- Manifest 仅记录压缩策略与格式版本；实时压缩比通过 `workbench_state.json` 的统计字段或基准工具查看。
- 既有基准工具输出中除公开相对路径外不写入个人路径；旧 v1 侧车保持可读但不会在原地自动升级。
