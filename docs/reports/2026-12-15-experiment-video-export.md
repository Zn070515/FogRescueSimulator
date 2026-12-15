# 2026-12-15 实验录制视频导出（HTML 浏览器预览 + H.264 MP4）验证报告

关联：[ADR-043](../adr/043-experiment-video-export.md)、[ADR-041](../adr/041-frsq-lossless-frame-compression.md)、[ADR-042](../adr/042-frsq-inter-frame-compression.md)、[DEVELOPER_PREVIEW.md](../DEVELOPER_PREVIEW.md)

## 1. 完成内容

| 编号 | 状态 | 实现与测试证据 |
|---|---|---|
| VE-01 `fogrescue_video_export` CLI | PASS | 新增 `poc/video_export`（仅依赖 Core，默认构建/安装）：支持 `experiment.json`（解析 `recording.frame_store.file` 并做安全文件名检查，兼容旧观测事件引用回退）与直接 FGFS v1/v2/v3 侧车输入；通过 `FrameStoreReader` 解码帧内/帧间链与 CRC，RGB8/BGR8/GRAY8→RGB8；支持 `--fps --stride --title --html-max-frames --crf --ffmpeg --no-mp4` |
| VE-02 单文件离线 HTML 播放器 | PASS | 内置 PNG 编码器（RGB8、filter0、zlib stored DEFLATE、CRC32/adler32）与 RFC4648 Base64；输出自包含 `preview.html`（数据 URI 帧、播放/暂停、上一帧/下一帧、滑块、循环、键盘控制、时间/状态、MP4 链接、长录制抽样显式标注）、`poster.png`、`video_export.json`（仅相对文件名） |
| VE-03 H.264 MP4 导出 | PASS | 跨平台管道 `H264Pipe`（Windows `CreateProcessW` + 匿名管道；POSIX `popen`）将 RGB24 帧写入外部 ffmpeg：libx264/High/yuv420p/CRF18/faststart；奇数尺寸补偶；PATH 自动发现或 `--ffmpeg` 显式指定；无 ffmpeg 时跳过 MP4 并给警告且 HTML 仍可用；先写 `.tmp` 后 rename |
| VE-04 单元测试与验证脚本 | PASS | 新增 `tests/test_video_export.cpp`（CTest `core.video_export`：PNG 分块/CRC/adler/stored-DEFLATE 多块往返/Base64 向量/错误参数）；新增 `tools/poc/verify_video_export.py`（summary/poster/HTML 控件与嵌入帧数/MP4 逐帧解码/尺寸/MAD 容差） |
| VE-05 真实端到端与平台浏览验证 | PASS | FGFS v3 GUI 录制（7 帧）、v1 `rec2`（17 帧）、22 帧侧车与直接侧车 + `--stride/--html-max-frames` 均导出成功；`verify_video_export.py --require-mp4` 全部 PASS；ffprobe 验证 H.264 High 720×540 yuv420p 50fps 帧数匹配；Edge headless 实际渲染 `preview.html` 截图成功（首帧、标题、控件正常显示） |
| VE-06 文档与索引 | PASS | 新增 ADR-043/本报告，更新 README/DEVELOPER_PREVIEW/`docs/README.md`/`docs/adr/README.md` |

## 2. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug 全量 CTest | PASS | 48/48 passed（新增 `core.video_export`） |
| Windows MSVC Release 全量 CTest | PASS | 48/48 passed |
| WSL Ubuntu-24.04 ASan+UBSan | PASS | `tools/build-wsl.ps1 -Preset linux-gcc-sanitize`：48/48 passed，无 sanitizer 报告 |
| LoongArch64 交叉编译 + QEMU CTest | PASS | `tools/build-wsl.ps1 -Preset linux-loongarch64-cross`：44 Passed，4 个模型运行库测试按预设 Skipped，0 failed |
| WSL clang-tidy（src/core + src/algorithms） | PASS | `run_clang_tidy.py --build-dir build/linux-gcc-debug --paths src/core --paths src/algorithms`：41 files clean |
| GUI 录制导出（7 帧，FGFS v3） | PASS | `preview.html` 10,896,640 B / 7 帧嵌入、`video.mp4` 10,883 B（H.264 High yuv420p 720×540 50fps 7 帧 0.14s）、`poster.png` 1.2 MB；`verify_video_export.py --require-mp4 --expect-frames 7 --expect-fps 50 --expect-title demo_fog_rescue` RESULT PASS（首帧与 poster MAD=2.07） |
| `rec2` 录制导出（17 帧，FGFS v1 兼容） | PASS | `preview.html` 26,458,223 B / 17 帧、`video.mp4` 31,841 B（ffprobe 17 帧 0.34s 50fps）、OpenCV 解码 17 帧 |
| 22 帧侧车导出 | PASS | `preview.html` 34,239,039 B / 22 帧、`video.mp4` 28,052 B（ffprobe 22 帧 0.44s 50fps）；verify PASS |
| 直接侧车 + `--stride=2 --html-max-frames=3` | PASS | 4 帧选中、HTML 抽样 3 帧（`html_sampled=true`）、MP4 4 帧 25fps；verify RESULT PASS |
| Edge 浏览器实机预览 | PASS | `msedge --headless --screenshot` 打开 `file://.../preview.html` 成功渲染标题/首帧画面/播放与逐帧控件/进度条/循环开关 |
| lint / clang-format / docs / baseline / review rules | PASS | `lint_cpp.py`、`check_docs.py`、`verify_baseline.py`、`check_review_rules.py` 全部 PASS |
| `fogrescue_video_export` 全量构建（Release/Loong） | PASS | 默认 build 与交叉 build 通过 |
| A11 车辆闭环 / A12 真实性标定 | BLOCKED | 未标定状态保持不变 |

## 3. 复现命令（仓库根目录）

```powershell
# 全量测试与静态检查
pwsh -NoProfile -File tools/build.ps1
pwsh -NoProfile -File tools/build.ps1 -Preset windows-msvc-release -Clean
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-loongarch64-cross
uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
uv run --no-sync python tools/review/check_review_rules.py

# 导出浏览器预览 + MP4（示例：真实 GUI 录制）
build/windows-msvc-debug/poc/video_export/fogrescue_video_export.exe build/inter_final_gui_out/experiment.json --out-dir=build/video_export_gui
uv run --extra poc python tools/poc/verify_video_export.py build/video_export_gui --require-mp4 --expect-frames 7

# 直接侧车输入 + 抽帧/HTML 抽样
build/windows-msvc-debug/poc/video_export/fogrescue_video_export.exe build/behavior_run/experiment.frames.bin --out-dir=build/video_export_behavior --title="FogRescue behavior recording"
uv run --extra poc python tools/poc/verify_video_export.py build/video_export_behavior --require-mp4 --expect-frames 22

# 浏览器打开（或双击文件管理器）
start build/video_export_gui/preview.html
start build/video_export_gui/video.mp4
```

导出产物：`preview.html`（离线浏览器播放器）、`video.mp4`（H.264/yuv420p/faststart，可上传视频平台或本地播放器）、`poster.png`（首帧）、`video_export.json`（摘要）。

## 4. 已知限制

- MP4 依赖外部 ffmpeg（需 libx264）；未安装时输出 `mp4=skipped` 警告，HTML 仍可直接浏览；显式 `--ffmpeg` 缺失或编码失败返回非零。
- HTML 帧为未压缩存储型 DEFLATE PNG，约 1.55 MB/帧；默认最多嵌入 30 帧对长录制等距抽样（页面与 summary 明确标注）；`--html-max-frames=0` 可嵌入全部但文件很大，完整视频建议 MP4。
- 恒定帧率导出（默认按录制时间戳中位间隔推导）、无音频、无传感器/调试叠加；输出为算法观测帧而非任意 3D 视角；混尺寸帧拒绝。
- H.264 为有损播放副本，FGFS 侧车仍是逐比特无损权威存储；导出不修改世界状态或日志。
- 仍为同步逐帧写盘+同步淘汰重写（FRS-42/FRS-43 仍开放）。
