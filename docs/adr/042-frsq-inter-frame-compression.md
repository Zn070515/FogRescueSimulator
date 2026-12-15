# ADR-042: 参考 H.264/H.265 的 FRSQ 帧间预测（I/P 帧、块跳过、运动补偿）与 FGFS v3

- **日期**：2026-12-15
- **状态**：Accepted（扩展 [ADR-041](041-frsq-lossless-frame-compression.md) 的 FRSQ 与 FGFS 侧车；v1/v2 保持只读兼容）
- **关联**：[ADR-041](041-frsq-lossless-frame-compression.md)、[ADR-035](035-binary-frame-store-and-replay.md)、`docs/06_WORKBENCH.md`、`docs/DEVELOPER_PREVIEW.md`

## 背景

ADR-041 的 FRSQ 是逐帧独立（intra-only）编码，真实渲染场景帧已达 44–48x；但连续仿真帧之间存在极强的时间冗余：对实际录制 `rec2` 侧的相邻 720×540 RGB8 帧统计，零运动下约 **96.7%** 像素完全相同，约 87% 的 16×16 块完全相同（静态 QR/标牌/棋盘纹理/UI 在每帧 intra 中重复付费）；其余变化主要是移动物体与道路/雾边缘。参考 H.264/H.265 的 I/P 帧结构、宏块跳过（SKIP/CBP 思路）、运动估计/运动补偿（ME/MC）与预测残差编码，可在保持**逐比特无损**、零外部依赖与现有引用协议的前提下进一步降低写入与存储压力。

## 决策

### 1. FRSQ 帧间编码器（`FrameCodec::kFrsqInter = 2`，无损 P 帧）
- 在 `core/frame_codec` 新增 `frsq_compress_inter()` / `frsq_decompress_inter()`，输入 `raw` 与 `reference`（上一已解码帧）要求相同尺寸/像素格式且均为打包布局；非法参数抛 `std::invalid_argument`，畸形流抛 `FrameCodecError`。
- **块划分与帧结构**：固定 16×16 块按光栅顺序处理（边缘块使用实际残余宽高，支持任意分辨率）；整帧为链式 P 帧，解码必须持有上一参考帧。
- **块命令流**：
  - `0x00..0x7F`：跳过连续 `cmd+1`（1..128）个与参考帧同位置逐像素相同的块（相当于 P 帧 SKIP/大块 CBP=0，支持长串）。
  - `0x80`：INTER 零运动矢量 + 残差块。
  - `0x81` + `int8 dx/dy`：INTER 带运动矢量 + 残差块。
  - `0x82` + `int8 dx/dy`：INTER 带运动矢量且整块与参考匹配（无残差，mv-only）。
  - `0x83` + 原始像素：INTRA raw 块回退（残差编码不划算或高熵新内容时使用；每块成本有上界）。
  - 其余命令保留并拒绝。
- **运动估计/补偿（无损整数 MV）**：搜索窗口 ±8 像素；两阶段块匹配：先按 2 像素采样 SAD 在偶数候选 MV 上粗搜（保留零 MV 基线），再在粗最优邻域 ±1 用全像素 SAD 精搜；代价相同按 `|dx|+|dy|`、dx、dy 确定性打破平局（全零平局保持 0）。编码器与解码器均校验 MV 源块完全位于参考帧内，不越界、不插值、不做亚像素/变换量化（保持无损）。未做全帧率 H.264 级 RDO/亚像素搜索/多参考/B 帧/变换/CABAC。
- **残差像素编码**：在运动补偿预测块上逐像素扫描：
  - 与预测相同的像素用 COPY run 编码：短 run 1..62 内联 1 字节（`0x00..0x3D`）；63..124 拆两个内联 run；≥125 用 `0x3E` + u16 LE 长度；`0x3F` 保留拒绝。
  - 变化像素以**预测像素**为基准使用 QOI 风格像素操作：`01xxxxxx`（`0x40..0x7F`）3 通道 2-bit/通道小差值或 GRAY8 6-bit 有符号差值；`11` 区间（3 通道 `0xC0..0xFD`）LUMA 差值（`dg ∈ [-32,29]` + 第二字节 `dr-dg`/`db-dg ∈ [-8,7]`），GRAY8 保留拒绝；`10xxxxxx`（`0x80..0xBF`）64 项运行颜色索引命中；`0xFE` 原始 RGB/GRAY 像素；`0xFF` 保留拒绝。64 项索引表只在实际编码像素（DIFF/LUMA/RAW）时更新，COPY/SKIP/INTRA raw 不更新，编码/解码严格同步。
  - 每块优先尝试 INTER 残差写入临时有界缓冲；若超过块原始像素字节数则回退 INTRA raw 块，避免局部高熵区域放大整帧。
- **绝不膨胀/一致性**：帧级输出上限 `raw.size()-1`，否则返回 nullopt；`frsq_compress_inter()` 对相同输入确定性输出相同字节流。解码器严格校验所有块命令、SKIP 数量、MV 越界、COPY run 越界/零长、截断、保留操作码与尾随字节，输出精确等于原始图像。

### 2. FGFS v3 侧车与链式读取
- 文件格式版本 `kFrameStoreFormatVersion = 3`（保留 `V1=1`、`V2=2` 常量）；文件头与 112 字节记录头结构不变，`codec` 字段新增 `2 = kFrsqInter`（仅 v3 允许；v2 解码器/读取器拒绝 inter codec）。
- **依赖语义**：`kFrsqInter` 记录引用文件顺序中的**前一条记录**（要求尺寸/格式/通道/stride 完全相同）；`kRaw`/`kFrsq` 是独立关键帧并重置链。读取器加载时拒绝首条记录为 inter 或前驱格式不匹配的文件；`read_payload()` 从最近关键帧顺序解码到目标，并在 Reader 内缓存最近解码帧（顺序读取时每帧仅解码一次；随机访问最多回溯一个 GOP）。
- **写策略与 GOP**：`FrameStoreCompression` 新增 `kAutoFrsqInter` 并设为 `FrameStoreConfig` 默认；`max_inter_frames`（默认 30，0 禁用帧间）限制连续 inter 记录数达到后强制独立 intra 关键帧。写入器保留上一成功存储的打包 `Frame`（共享不可变像素缓冲，不复制 1.17 MB）作为参考；对每帧计算 intra 候选（FRSQ）与（满足条件时）inter 候选，选择严格小于 raw 且**更小**者；否则回退 raw（独立）。尺寸/格式/打包 stride 变化、参考不可用或 GOP 超限时自动退化 intra 关键帧；编码异常回退 raw。
- **有界淘汰与链完整性**：`drop_oldest` 先在活动记录副本上规划淘汰：按预算一半回收、满足新记录尺寸，并从队首淘汰到下一个独立关键帧边界（不留下没有参考的 inter 头部，也保留新 inter 记录依赖的上一记录）。若参考帧将被全部淘汰，则新记录自动改用独立 intra/keyframe 重新规划；若压缩后仍不可行按预算丢弃。`compact_survivors()` 按记录实际字节复制，存活链从独立记录开始保持可解码。
- **读取兼容**：`FrameStoreReader` 接受 v1（88B raw 记录）/v2（112B，codec raw/FRSQ）/v3；stored CRC 先于解码校验，解码后校验原始 CRC。v1/v2 旧侧车仍可读，旧引用协议（`record_index`/原始 `payload_bytes`/原始 `crc32`）不变，Replay 与 `fogrescue_resim` 无需修改即可透明读取 inter 链。
- **统计/配置/工作台**：`FrameStoreStats` 新增 `frames_inter`（`frames_compressed` 计入 intra+inter）；Manifest `recording.frame_store` 记录 `format_version=3`、`compression=auto_frsq_inter|auto_frsq|raw`、`max_inter_frames`；`workbench_state.json.frame_store` 导出 `frames_inter`、`compression`、`max_inter_frames`；工作台 CLI 新增 `--frame-store-compression=auto_frsq_inter|auto_frsq|raw`（默认 `auto_frsq_inter`）与 `--frame-store-gop=N`（0..100000，0 禁用 inter）。

### 3. 验证、模糊测试与基准
- `test_frame_codec` 扩展：相同帧 1 字节 SKIP、RGB/BGR/GRAY8 混合纹理/移位块/小差值/颜色索引/高熵 INTRA fallback 往返、非 16 倍数分辨率、BGR 存储顺序；高熵无关帧不膨胀；参数/畸形命令/MV 越界/COPY 越界/保留操作码/尾随字节拒绝；inter 流全截断与单字节翻转变异。
- `test_frame_store` 扩展：GOP 选择（`max_inter_frames=2` 产生 `kFrsq/kFrsqInter/kFrsqInter/kFrsq/kFrsqInter`）、随机与顺序链解码、intra-only 模式、v2 文件拒绝 inter codec、首记录 inter 拒绝、`drop_oldest` 淘汰后链仍可解码且首记录独立、v1/v2/v3 兼容；`fuzz_parsers` 新增 inter 解码/重编码模式与种子。
- `fogrescue_frame_codec_bench` 更新为镜像写入器策略：逐帧比较 intra/inter、校验所选流位级往返、统计 GOP/帧类型/耗时，并支持 `--gop N --rewrite` 产出实测 FGFS v3 文件大小。

## 实测数据（Windows MSVC Release，真实录制侧车）

| 数据集（相对路径） | 帧数 | 原始字节 | 仅 intra FRSQ | 帧间 FRSQ + I/P | 总压缩比 | 相对 intra 缩小 | 压缩 ms | 解压 ms |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `build/resim_run/rec2/experiment.frames.bin` | 17 | 19,828,800 | 443,517 (44.71x) | 269,133 | 73.68x (-98.64%) | 1.65x | 33.63 | 4.78 |
| `build/behavior_run/experiment.frames.bin` | 22 | 25,660,800 | 573,694 (44.73x) | 149,370 | 171.79x (-99.42%) | 3.84x | 26.07 | 5.01 |
| `build/kinematic_run/rec/experiment.frames.bin` | 12 | 13,996,800 | 304,012 (46.04x) | 112,090 | 124.87x (-99.20%) | 2.71x | 15.49 | 3.06 |
| `build/resim_run/rec/experiment.frames.bin` | 10 | 11,664,000 | 263,266 (44.31x) | 163,842 | 71.19x (-98.60%) | 1.61x | 19.16 | 3.15 |
| `build/review_run/rec/experiment.frames.bin` | 6 | 6,998,400 | 147,922 (47.31x) | 55,102 | 127.01x (-99.21%) | 2.69x | 5.92 | 1.87 |
| `build/framestore_run/rec/experiment.frames.bin` | 5 | 5,832,000 | 125,914 (46.32x) | 65,268 | 89.36x (-98.88%) | 1.93x | 6.48 | 1.58 |
| `build/framestore_run/ring/experiment.frames.bin` | 3 | 3,499,200 | 75,482 (46.36x) | 42,352 | 82.62x (-98.79%) | 1.78x | 3.24 | 1.23 |
| 真实 GUI 录制（FGFS v3，7 帧） | 7 | 8,164,800 | 171,158 (47.70x) | 39,273 | 207.90x (-99.52%) | 4.36x | 6.29 | 1.80 |

- 真实 GUI 侧车文件大小：FGFS v2 intra-only 为 171,958 字节；FGFS v3 inter P 帧为 **40,073 字节**（约 4.29x 更小；`--rewrite` 实测文件大小与基准估算 `16 + 112*N + Σstored` 完全一致）。6/7 帧为 `kFrsqInter`，1 帧独立 intra 关键帧。
- 吞吐（Release 单线程）：帧间模式压缩约 560–1139 MB/s（约 1.0–2.0 ms/帧，含写入器同时计算的 intra+inter 候选；inter 估计本身约 1–1.6 ms/帧），解压约 2.7–4.9 GB/s；相比仅 intra 的 ~0.4 ms/帧压缩，换取 1.6–4.4x 存储下降。
- 所有基准数据 `decode_failures=0 roundtrip_failures=0`。

## 后果与已知限制

- 帧间记录有链式依赖：随机访问需从关键帧解码（Reader 缓存上一帧，顺序读取达每帧一次；GOP 默认 30，可调小改善随机访问/抗淘汰粒度但降低压缩率）；首记录必须独立；文件外部单条 inter 记录脱离链不可解码。
- 块运动搜索为 ±8 整数像素两阶段 SAD，**不含** H.264/H.265 的亚像素插值、可变块划分、多参考/B 帧、整数变换/量化（无损场景通常不做量化）、CABAC 等熵编码或去块滤波；残差编码是 QOI 风格字节码，未做上下文自适应算术编码。高运动/高熵帧自动退化 intra/raw。
- 仅对打包 stride 帧启用 inter；padding stride 帧回退 raw。无损模式不引入有损量化。
- 仍为同步逐帧写盘+flush 与同步淘汰重写；压缩降低了写入/重写字节量但未消除仿真线程 IO 阻塞（Review FRS-42/FRS-43 仍开放）。
- 写入器需保留上一帧引用（共享 `Frame` 像素，约 1.17 MB/帧），Reader 缓存一帧解码结果；不缓存整条链。
- 所有编码输入仅来自已交付观测帧，不接触世界真值；A11/A12 仍 BLOCKED。
