# ADR-051: 龙芯 2K0300/2K0301 目标芯片参考画像与目标时序频率缩放

- **日期**：2026-12-17
- **状态**：Accepted（扩展 [ADR-028](028-target-timing-service-model.md)、[ADR-034](034-developer-preview-and-experimental-scenes.md)、[ADR-046](046-experiment-integrity-sprint.md)）
- **关联**：`docs/02_EVIDENCE.md`、`docs/04_TIME_AND_FIDELITY.md`、`docs/05_INTEGRATION.md`、`docs/DEVELOPER_PREVIEW.md`

## 背景

项目面向「雾境驰援（龙芯）」组，已有 LoongArch64 交叉编译与行为探针、以及通用的 `TargetTimingScheduler` 单服务台目标时序模型，但没有记录具体目标芯片的公开规格，也没有芯片画像与目标时序/Manifest/工作台展示的衔接。按用户要求检索公开资料后确认：

- 公开问答/赛题说明显示本届雾境驰援组使用龙芯 **2K0300（K300）/2K0301（K301）** 平台（K3000 系列暂未开放；具体允许板卡与细则仍以官方最新规则为准）。
- 龙芯官方产品页与公开数据手册信息：**单核 64 位 LA264（LoongArch64）最高 1.0 GHz**，L1I/L1D 各 32 KiB、共享 L2 512 KiB（支持 ECC），16 位 DDR4-1600 控制器（支持硬件 ECC）；**2K0301 合封 4Gb（512 MiB）DDR4**，2K0300 使用外部内存；外设包括 **4 路 PWM、3 组 TIMER、8 通道 12 位 ADC、2 路 USB2.0（OTG+HOST）、1 路 LCD/DVO、2 路 GMAC、4 路 CAN-FD、4 路 SPI、4 路 I²C、10 路 UART、106 个 GPIO**；**无 NPU、无 GPU、无 MIPI-CSI 摄像头接口**（摄像头通常经 USB2.0 UVC 等外接）。
- 检索过程说明：当前环境无法直接抓取 loongson.cn / gitee.com / csdn 页面正文（域名安全校验或访问限制），以上规格来自搜索引擎对官方产品页/数据手册/公开问答的摘要并做了多来源交叉核对；不同第三方资料对核数/内存容量存在偏差（例如误写双核或 4 GB），本 ADR 以官方产品页/数据手册口径为准（单核、4Gb=512 MiB）。证据等级视为公开厂商资料与公开问答整理，不替代最新官方竞赛规则；`docs/02_EVIDENCE.md` 的基线索引保持不变。

## 决策

### 1. 目标芯片参考画像（`core/target_chip`）
- 内置两个版本化参考画像 `loongson_2k0300` / `loongson_2k0301`（`TargetChipProfile`）：厂商、ISA（LoongArch64）、核心（LA264 单核）、最高频率 1 GHz、L1I/L1D 32 KiB、L2 512 KiB、内存描述、合封 RAM（2K0301 = 512 MiB；2K0300 = 0 表示外部内存）、外设容量（PWM 4、TIMER 3、ADC 8/12-bit、USB2.0 2、LCD 1、GMAC 2、CAN-FD 4、SPI 4、I²C 4、UART 10、GPIO 106）、`has_npu=false`/`has_gpu=false`/`has_mipi_csi=false`，以及证据状态 `vendor_published_not_cycle_accurate`、来源文档/URL、核验日期。
- `find_target_chip_profile(id)` 对未知型号返回空，不静默回退到其他芯片。
- `check_chip_resources(profile, ChipResourceRequirements)` 按显式需求检查 PWM/TIMER/ADC/USB/LCD/GMAC/CAN-FD/SPI/I²C/UART/GPIO 容量、NPU/GPU/MIPI-CSI 能力与 2K0301 合封 RAM 上限（2K0300 外部内存不做固定合封上限检查），返回具体超限项；用于拒绝不切实际的板上资源/加速器假设。
- 不包含板卡级引脚复用、厂商核心板差异、内存带宽/缓存行为、指令吞吐或微架构周期模型；也不硬编码官方指定板卡型号或规则结论。

### 2. 目标时序频率缩放与芯片画像衔接（`core/target_timing`）
- `TargetTimingConfig` 新增 `target_chip`、`effective_frequency_hz`、`reference_frequency_hz`：
  - 未填写 `target_chip` 时保持旧行为（频率字段非零则显式报错）。
  - 填写 `target_chip` 时校验画像存在、`effective_frequency_hz`（默认画像最高 1 GHz）位于 `(0, 画像最高频率]`、`reference_frequency_hz`（默认等于 effective）；未知芯片/超频/缺省非法显式抛 `std::invalid_argument`。
  - 当 `reference_frequency_hz != effective_frequency_hz` 时，对所有正的服务时间配置（默认与按任务类型覆盖）按 `ceil(service_ns * reference / effective)` 缩放（`scale_target_service_time`，整数运算，溢出抛 `std::overflow_error`），并把解析后的 effective/reference 写回调度器 `config()`。这仅表示单核 CPU 频率缩放，不模拟微架构/流水线/缓存/ISA 差异；`TargetTimingScheduler` 原有单服务台串行调度/任务类型公平/紧急粘滞队列语义不变。
- `TargetTimingConfig` 缩放仍为实验/未标定能力：服务时间由使用者显式提供（`--target-service-ms` 等），芯片画像仅提供频率上限与硬件约束校验。

### 3. Workbench / CLI / Manifest / 重仿真
- 图形工作台 CLI 新增 `--target-chip=loongson_2k0300|loongson_2k0301`、`--target-chip-freq-hz=N`、`--target-service-reference-hz=N`（要求同时提供 `--target-service-ms>0`）。
- Workbench 遥测与 `workbench_state.json` 导出 `target_chip_id`、`target_chip_max_frequency_hz`、`target_effective_frequency_hz`、`target_reference_frequency_hz`；主界面遥测面板显示 `chip <id> max/eff/ref GHz (vendor specs, not cycle-accurate)`。
- Manifest `run_config.target_timing` 记录 `target_chip/effective_frequency_hz/reference_frequency_hz`，并在芯片画像存在时写入完整 `chip_profile` 摘要（规格、来源、证据状态、`not_cycle_accurate=true`）；`fogrescue_resim` 解析并重建芯片字段（重仿真时由调度器执行同样的缩放，归一化事件保持可复现）。

## 验证

- Windows MSVC Debug / Release 全量构建 + CTest：52/52 PASS（新增 `core.target_chip` 95 项检查：画像规格/差异/未知型号、外设/能力/RAM 资源检查、频率缩放/上取整/溢出/非法输入；扩充 `core.target_timing` 频率缩放、默认频率、超频/未知芯片/孤立频率拒绝、任务类型服务时间与提交完成时刻；`core.resimulation` 校验 `target_chip` 字段重建与同算法复现）。
- `tools/lint_cpp.py`、`tools/check_docs.py`、`tools/verify_baseline.py`、review rules 门禁、WSL `linux-gcc-debug` 构建与 CTest、图形工作台构建与自动冒烟：见验证报告。

## 后果与已知限制

- 规格来自公开厂商产品页/数据手册摘要与公开问答，检索环境无法直接抓取官方 PDF 全文；正式比赛允许的芯片/板卡/细则仍须以最新官方规则原文为准，本 ADR 不将公开问答当作已冻结竞赛事实。
- `TargetChipProfile` 是静态参考画像与资源校验表，不是龙芯微架构/周期精确模拟器；频率缩放只线性缩放显式服务时间，不建模缓存/分支预测/内存带宽/温度降频/动态调频/指令混合。
- 仍未实现官方场外定位协议、数字/光学 HIL 传输协议、板卡级外设驱动/引脚复用或实车标定；A11/A12 仍 BLOCKED。无 NPU/GPU 的画像结论用于约束实验假设（推理按 CPU 路径评估），不代表实测性能数据。
