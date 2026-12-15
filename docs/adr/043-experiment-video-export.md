# ADR-043: 实验录制视频导出（离线浏览器 HTML 播放器与 H.264 MP4）

- **日期**：2026-12-15
- **状态**：Accepted
- **关联**：`docs/06_WORKBENCH.md`、[ADR-035](035-binary-frame-store-and-replay.md)、[ADR-041](041-frsq-lossless-frame-compression.md)、[ADR-042](042-frsq-inter-frame-compression.md)、`docs/DEVELOPER_PREVIEW.md`

## 背景

录制的观测帧保存在 FGFS 侧车（v1/v2/v3，含 FRSQ 帧内/帧间压缩链）中，虽可被 Workbench Replay 与重仿真工具读取，但不能直接在普通播放器、浏览器或视频平台浏览/分享；用户需要一个不依赖特定桌面工作台环境、可在常见平台直接打开的“视频”产物。要求不破坏现有无损存储：FGFS 侧车继续作为权威无损帧记录，导出仅作为可分享的播放副本。

## 决策

### 1. `fogrescue_video_export` CLI（默认构建并安装到 `bin/`）
- 新增 `poc/video_export` 目标，仅依赖 `FogRescue::Core`（不依赖 raylib/OpenGL/ONNX/模型运行库），Windows/Linux 可用，随 Developer Preview 安装。
- 输入：`<experiment.json | frames.bin>`：
  - 检测输入文件头 `FGFS` 时直接作为侧车使用（支持 v1/v2/v3）。
  - 否则解析 Experiment Manifest JSON，从 `metadata.recording.frame_store.file`（或回退扫描 observation 事件的 `frame_store.file`）定位同目录侧车；严格拒绝路径分隔符/`..`/冒号等非法文件名；侧车缺失/无效显式报错。
  - 通过 `FrameStoreReader` 读取并校验 sidecar（含 FRSQ 帧内/帧间链式解码与 stored/raw CRC），把 RGB8/BGR8/GRAY8 帧统一转成 RGB8；不同尺寸的帧显式拒绝（不能在单视频中混合分辨率）。
  - 选项：`--out-dir=<dir>`（必填）、`--fps=<F>`（默认按所选帧 `capture_time_ns` 中位间隔自动推导并限制在 [1,120]，否则 25）、`--stride=<N>`（抽帧）、`--title=<text>`、`--html-max-frames=<N>`（HTML 预览嵌入帧数上限，默认 30，0 表示全部）、`--crf=<0..51>`（默认 18）、`--ffmpeg=<path>`、`--no-mp4`。

### 2. 离线浏览器 HTML 播放器 `preview.html`（始终生成）
- 单文件自包含 HTML5 播放器，不请求网络/服务器/第三方 JS；内嵌每帧的 PNG data URI（Base64），可在 Edge/Chrome/Firefox/Safari 中直接双击 `file://` 打开，也可拷贝到任意 PC/手机浏览器。
- 内置轻量 PNG 编码器（`poc/video_export/png_writer.*`）：RGB8、filter 0、zlib 存储型 DEFLATE 块（不依赖 zlib，含 CRC-32/adler-32 校验），保证纯标准 PNG 可被浏览器与图像库解码；Base64 使用 RFC 4648 标准实现。
- 播放器功能：播放/暂停、上一帧/下一帧、帧滑块、循环开关、当前位置/帧时间显示、响应式画面、空格播放/暂停与左右方向键逐帧；显示标题、分辨率、fps、总帧数；有 MP4 时提供“下载/打开 video.mp4”链接。长录制超过 `--html-max-frames` 时等距抽样并在页面与 summary 中显式标注（`html_sampled=true`），不冒充完整时间线；完整视频由 MP4 提供。
- 生成 `poster.png`（首帧 PNG）与 `video_export.json` 摘要（只写相对文件名，不写个人绝对路径）。

### 3. H.264 MP4 导出 `video.mp4`（外部 ffmpeg 可选）
- 默认在 PATH 中查找 `ffmpeg`（Windows 查 `ffmpeg.exe`/`ffmpeg`，POSIX 查 `ffmpeg`）或使用 `--ffmpeg=<path>`；找不到时若未显式指定则不失败：跳过 MP4、输出明确警告，HTML 播放器仍可浏览；显式指定但不存在/ffmpeg 执行失败则返回非零并在 HTML 保留已生成内容。
- 通过跨平台 stdin 管道把 RGB24 原始帧直接写入 ffmpeg（Windows 用 `CreateProcessW` + 匿名管道避免 cmd 引号/路径空格问题；POSIX 用 `popen`），编码参数：
  `-f rawvideo -pix_fmt rgb24 -s WxH -r fps -i - -an -c:v libx264 -preset medium -crf <crf> -pix_fmt yuv420p -movflags +faststart -f mp4`。
  输出 H.264 High / yuv420p / faststart MP4（奇数尺寸在导出时右侧/底部补黑边到偶数，summary 记录 `mp4_width/mp4_height`），可被浏览器 `<video>`、Windows Media Player、移动播放器及常见视频平台（如 Bilibili/YouTube 上传）接受。
- 先写 `video.mp4.tmp`，成功后再重命名为 `video.mp4`；失败清理临时文件并报告错误。ffmpeg 只是可选外部工具，不进入仓库依赖/许可范围。

### 4. 测试与验证
- 新增 CTest `core.video_export`（`tests/test_video_export.cpp`）：校验 PNG 签名/IHDR/IDAT/IEND、块 CRC、stored DEFLATE 多块（>64KB）往返、adler32、Base64 RFC 4648 向量与错误参数。
- 新增 `tools/poc/verify_video_export.py`：检查 `video_export.json`、`poster.png` 尺寸/非空、HTML 控件/嵌入帧数/大小/标题、MP4 存在及 OpenCV 逐帧解码、帧数/尺寸/首帧与 poster 的 MAD 容差；`--require-mp4` 强制要求 MP4。
- 真实端到端：对 FGFS v3 GUI 录制（7 帧）、v1 `rec2`（17 帧）、v2/v3 其它侧车（22 帧）和直接侧车输入 + `--stride/--html-max-frames` 均导出成功；OpenCV/ffprobe 验证 H.264 High yuv420p 720×540、fps=50、帧数匹配；Edge headless 截图验证 `preview.html` 实际渲染首帧与控件。

## 后果与已知限制

- MP4 导出依赖外部 ffmpeg 且需要其包含 libx264；未安装时只能使用 HTML 预览（或用户自行安装 ffmpeg / 指定 `--ffmpeg`）。CI 无 ffmpeg 时验证脚本可只检查 HTML/poster；本机已验证带 MP4 路径。
- HTML 内嵌 PNG 使用不压缩 DEFLATE，体积约 1.55 MB/帧（720×540 RGB8），因此默认最多嵌入 30 帧对长录制抽样；完整视频请使用 MP4 或 `--html-max-frames=0` 嵌入全部（文件会很大）。
- 导出是固定 fps 的恒定帧率视频（默认按录制时间戳中位间隔推导），不保留可变帧间隔、不导出音频、不包含传感器/调试叠加；画面是已交付观测帧（算法所见），不是任意 3D 视角（任意视角请用 `fogrescue_rerender` 的输出）。
- H.264 是有损播放编码（默认 CRF18），只作为浏览/分享副本；FGFS 侧车仍是逐比特无损权威记录。导出不修改世界状态/实验日志。
- 仅支持同尺寸连续侧车帧导出单一视频；混尺寸/混多场景录制需按目录或过滤拆分（待后续工作台 GUI 集成）。
