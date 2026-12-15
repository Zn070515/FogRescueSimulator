# ADR-041: FGFS v2 与 FRSQ 面向仿真帧的无损压缩

- **日期**：2026-12-15
- **状态**：Accepted（扩展 [ADR-035](035-binary-frame-store-and-replay.md) 的侧车格式；v1 保持只读兼容）
- **关联**：[ADR-035](035-binary-frame-store-and-replay.md)、`docs/06_WORKBENCH.md`、`docs/DEVELOPER_PREVIEW.md`

## 背景

FGFS v1 侧车逐帧写入未压缩原始像素：`720×540×3` RGB8 单帧约 1.17 MB，长时录制或多实验分支会持续放大磁盘写入、预算淘汰重写与归档压力。仿真帧有明显的自身特点：渲染器/虚拟显示屏/拍屏链路产生大量平坦纯色区域（路面、雾背景、UI 面板），雾/渐变/边缘/径向畸变表现为局部小幅颜色变化，而 QR 码、棋盘格与噪声区域为高熵数据。通用压缩（如 zlib/DEFLATE）对这类合成图像压缩率很高，但逐帧随机访问需要独立的流/索引，且通用 LZ+Huffman 在逐帧写入路径上的吞吐低于轻量像素编码器。

本决策在不改变“世界状态唯一权威”与“侧车只保存已交付观测像素”的前提下，引入结合上述数据特点的轻量无损帧编码 FRSQ 与 FGFS v2 逐记录 codec 元数据；保持预算上限、CRC 校验、索引与 v1 兼容，不引入外部压缩依赖。

## 决策

### 1. FRSQ 无损帧编码（`core/frame_codec`）
- 新增 `include/fogrescue/core/frame_codec.hpp` / `src/core/frame_codec.cpp`：`FrameCodec { kRaw = 0, kFrsq = 1 }`、`FrameCodecError`、`frsq_compress()`、`frsq_decompress()`。无第三方依赖、无隐式全局状态，支持打包布局的 RGB8/BGR8（保持 3 通道存储顺序）与 GRAY8。
- 字节流为单帧自包含 QOI 风格编码：
  - 3 通道：`00` INDEX（64 项运行颜色表，hash `(c0*3+c1*5+c2*7)&63`）、`01` DIFF（每通道 2 bit，差值 `[-2,1]`）、`10` LUMA（`dg ∈ [-32,31]` + 第二字节 `dr-dg`/`db-dg ∈ [-8,7]`）、`11` RUN 内联长度 1..62（`0xC0..0xFD`）、`0xFE` + 3 字节 RGB raw、`0xFF` + u32 LE 长 RUN（长度 ≥311，覆盖大块平坦区域）。
  - GRAY8：`00` INDEX（hash `(v*17)&63`）、`01` DIFF 有符号 6 bit 差值 `[-32,31]`、`11` RUN（同内联/`0xFE` raw 字节/`0xFF` 长 RUN）；`10` 保留并拒绝。
  - 颜色表与 previous 在前向/解码两侧以相同规则更新（RUN 不更新表，INDEX 不写表，DIFF/LUMA/RAW 写表），BGR8 按存储顺序原样编码，不交换通道。
- **绝不膨胀**：编码器输出上限为 `raw.size()-1`，一旦输出达到或超过原始大小即中止并返回 `std::nullopt`；非法维度/格式/缓冲区大小抛 `std::invalid_argument`。
- **严格解码**：`frsq_decompress()` 校验维度/格式/`raw_bytes` 与期望一致，解码时检查截断、畸形操作码、零长/超长长 RUN、输出越界、保留操作码与尾随字节，失败抛 `FrameCodecError`；输出长度始终精确等于 `raw_bytes`。

### 2. FGFS v2 记录格式与读取兼容
- 文件头仍为 16 字节：magic `FGFS`、`u32 version=2`、`u32 header_size=16`、保留字节。写入器版本 `kFrameStoreFormatVersion = 2`，同时定义 `kFrameStoreFormatVersionV1 = 1`；`FrameStoreReader` 接受 v1 与 v2。
- 记录头由 v1 的 88 字节扩展为 112 字节（小端显式编码）：保留原有字段与偏移（`payload_crc32` 偏移 68 仍为**原始逻辑像素** CRC-32，`payload_bytes` 偏移 72 仍为**原始逻辑像素**字节数，保证引用与 API 兼容），新增 `u32 codec`（偏移 88）、`u32 stored_crc32`（偏移 92）、`u64 stored_bytes`（偏移 96）、`u64 reserved=0`（偏移 104）。
- 记录载荷按 `codec` 存储：`kRaw` 时 `stored_bytes == payload_bytes`；`kFrsq` 时载荷为 FRSQ 编码流，要求打包 stride（`stride == width*channels`）且 `stored_bytes > 0`。`payload_offset` 指向实际存储字节起点。
- v1 记录按 88 字节头解析并视为 `kRaw`、`stored_bytes = payload_bytes`。读取器对 v2 额外校验 codec 合法、reserved 为零、raw 记录 stored/raw 大小一致、压缩记录无 padding stride、stored/raw 均不超 `max_record_bytes` 且不越界文件。
- `FrameStoreReader::read_payload()` 先读取并校验 `stored_crc32`，再对 `kFrsq` 解码（异常包装为 `FrameStoreError`，含记录号/文件名），最后校验解码后原始字节的 `payload_crc32`，返回原始像素；对 `kRaw` 同时校验 stored/raw CRC。损坏的压缩流/原始 CRC 均显式失败，不返回部分像素。
- `drop_oldest` 压缩淘汰把存活记录（含 v2 头与压缩载荷）按 `total_bytes = 112 + stored_bytes` 顺序复制到新文件并写 v2 文件头，保留 `record_index`；读取器重新索引后偏移一致。

### 3. 写入策略、统计与工作台集成
- `FrameStoreCompression { kRawOnly = 1, kAutoFrsq = 2 }`；`FrameStoreConfig.compression` 默认 `kAutoFrsq`（此时仍写 v2 帧格式，但载荷保持 raw）。构造时校验枚举值。
- `kAutoFrsq` 且帧为打包布局时尝试 `frsq_compress()`；仅当返回非空且严格小于原始大小时写入 `kFrsq` 记录，否则该记录回退 `kRaw`（噪声/不可压缩帧不膨胀）；编码过程异常也回退 raw，不使运行时回调路径失败。带 padding stride 的帧直接回退 raw。
- `FrameStoreStats` 新增 `frames_compressed`、`stored_payload_bytes_written`；原有 `payload_bytes_written` 保持累计**原始**逻辑字节数以便计算压缩比，`current_bytes` 反映实际存储字节（`16 + 112*records + Σstored_bytes`）。预算判断、单帧超限与淘汰阈值均按实际存储 `record_total` 计算。
- `FrameStoreRecordInfo` 新增 `codec`、`stored_bytes`、`stored_crc32`，保留 `payload_bytes`/`payload_crc32` 语义为原始逻辑值。
- `WorkbenchFrameStoreConfig` 增加 `compression`（默认 `kAutoFrsq`），Manifest `recording.frame_store` 增加 `"compression": "auto_frsq"|"raw"` 且 `format_version=2`；`workbench_state.json.frame_store` 导出 `frames_compressed` 与 `stored_payload_bytes_written`；Replay 元数据行显示 `compression`。工作台 CLI 增加 `--frame-store-compression=auto_frsq|raw`（调参项同样要求显式 `--frame-store=on`）。
- `ReplayWorkspace` 与 `fogrescue_resim` 无需改变引用协议：二者通过 `FrameStoreReader::read_payload()` 透明读取 raw/FRSQ 与 v1/v2 侧车，引用仍使用 `record_index/payload_bytes(原始)/crc32(原始)`。

### 4. 验证与基准工具
- 新增 `tests/test_frame_codec.cpp`（CMake 目标 `core.frame_codec`）：RGB8/BGR8/GRAY8 平整/渐变/场景/回绕往返；RUN 边界 1/2/3/61/62/63/64/124/125/310/311/312/1000/4096；高熵随机输入不膨胀（返回 nullopt）；参数错误；截断/尾随/零长长 RUN/越界长 RUN/截断 RGB/保留 GRAY 操作码；合法流所有截断与单字节翻转的变异健壮性。
- `tests/test_frame_store.cpp` 扩展：压缩记录往返与统计、噪声帧回退 raw、坏 codec/reserved/非法压缩模式拒绝、存储 CRC/原始 CRC 损坏检测、手工构造的 v1 兼容文件读取；原有 raw 布局/预算/淘汰/变异扫描测试显式使用 v2 112 字节头。
- `tests/fuzz_parsers.cpp` 增加 FRSQ 解码/重编码模式与种子；新增 `poc/frame_codec_bench` 工具 `fogrescue_frame_codec_bench <frames.bin> [--rewrite <out.frames.bin>]`，通过 `FrameStoreReader` 读取真实录制原始帧并测量压缩率、耗时、逐帧往返与可选重录 v2 文件大小。

## 实测数据（Windows MSVC Release 构建，实际录制侧车）

| 侧车（相对路径） | 帧数 / 格式 | 原始字节 | FRSQ 编码字节 | 压缩比 | 压缩 ms | 解压 ms | 往返失败 |
|---|---|---:|---:|---:|---:|---:|---:|
| `build/resim_run/rec2/experiment.frames.bin` | 17 × 720×540 RGB8 | 19,828,800 | 443,517 | 44.71x（-97.76%） | 8.27 | 11.82 | 0 |
| `build/behavior_run/experiment.frames.bin` | 22 × 720×540 RGB8 | 25,660,800 | 573,694 | 44.73x（-97.76%） | 8.95 | 16.92 | 0 |
| `build/kinematic_run/rec/experiment.frames.bin` | 12 × 720×540 RGB8 | 13,996,800 | 304,012 | 46.04x（-97.83%） | 5.74 | 8.40 | 0 |
| `build/review_run/rec/experiment.frames.bin` | 6 × 720×540 RGB8 | 6,998,400 | 147,922 | 47.31x（-97.89%） | 2.76 | 4.17 | 0 |
| 真实 GUI 录制（`--frame-store=on --frame-store-stride=1`） | 7 × 720×540 RGB8 | 8,164,800 | 171,158 | 47.70x（-97.90%） | 2.77 | 4.79 | 0 |

吞吐约压缩 2.3–2.8 GB/s、解压 1.4–1.6 GB/s（Release，单线程）。同一批 `rec2` 原始帧（19,828,800 字节）zlib 对照（Python `zlib.compress` 实测，含 Python 调用开销）：level 1 为 539,861 字节（36.73x，5.8 ms）、level 6 为 321,404 字节（61.69x，27.6 ms）、level 9 为 291,101 字节（68.12x，101.9 ms）；FRSQ 为 443,517 字节（44.71x，8.27 ms）。即 DEFLATE 在合成帧上静态压缩率更高（level 6 约再小 27%），但 FRSQ 吞吐更高、零依赖且逐帧定位/解码简单；当前优先低延迟逐帧写入，高熵帧自动回退 raw，codec 字段为后续接入 DEFLATE 等更强编码保留扩展位。

## 后果与已知限制

- FRSQ 是单帧像素编码，不利用帧间时间冗余，也不是视频编码；对随机噪声/高熵纹理帧不压缩（回退 raw，磁盘占用与 v1 同量级）；带行 padding 的帧不压缩。
- 压缩直接减少写入/淘汰重写/归档字节量（实测合成帧约 44–47x），但本次**未改变**写入路径的同步语义：每帧仍 `write + flush`，同步阻塞仿真线程，`drop_oldest` 仍同步全量重写存活记录并使用 rename 回退窗口（Review FRS-42/FRS-43 仍开放）；异步写队列、分段文件与事务替换留待后续存储专项。
- 压缩与小尺寸测试帧可能回退 raw（不膨胀但略增 112-88=24 字节/记录头）；`max_bytes` 预算配置需按 v2 头开销计算最低值。
- 统计 `payload_bytes_written` 为原始逻辑字节，实际写盘字节看 `stored_payload_bytes_written` 与 `current_bytes`；Manifest 只记录压缩策略，不记录每帧压缩比。
- 所有图像仅来自已交付观测帧，编码器不接触世界真值；A11/A12 仍 BLOCKED，官方规则未确认的态势保持不变。
