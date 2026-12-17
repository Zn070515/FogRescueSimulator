# 2026-12-17 龙芯目标芯片画像与目标时序频率缩放冲刺验证报告

关联：[ADR-051](../adr/051-loongson-target-chip-profile.md)、[ADR-028](../adr/028-target-timing-service-model.md)

## 1. 公开资料检索结论（2026-12-17）

- 赛题组别公开问答/赛题说明：雾境驰援（龙芯）使用龙芯 **2K0300（K300）/2K0301（K301）** 平台，K300/K301 均可；2K3000 系列今年暂未开放；公开问答提及官方将使用龙芯中科指定开发板/核心板，具体板卡与规则以最新官方细则为准。来源摘要：[雾境驰援提问与回答](http://www.0539edu.com/news/637437/)、[第22届比赛规则](https://zhuoqing.blog.csdn.net/article/details/171017946)、[雾境驰援赛题的建议](https://zhuoqing.blog.csdn.net/article/details/172163226)。
- 龙芯官方产品页与 2K0301 数据手册公开摘要：单核 64 位 LA264（LoongArch64），最高 1.0 GHz，L1I/L1D 各 32 KiB、L2 512 KiB（ECC），16 位 DDR4-1600 控制器（硬件 ECC），2K0301 合封 4Gb（512 MiB）DDR4（2K0300 外置内存）；4×PWM、3 组 TIMER、8 通道 12 位 ADC、2×USB2.0、1×LCD/DVO、2×GMAC、4×CAN-FD、4×SPI、4×I²C、10×UART、106×GPIO；无 NPU/GPU/MIPI-CSI。来源：[2K0300 产品页](https://www.loongson.cn/product/show?id=33)、[2K0300/2K0301 产品页](https://loongson.cn/product/show?id=45)、[2K0301 数据手册 V1.0 PDF](https://loongson.cn/uploads/images/2026072010343717211.%e9%be%99%e8%8a%af2K0301%e5%a4%84%e7%90%86%e5%99%a8%e6%95%b0%e6%8d%ae%e6%89%8b%e5%86%8c_V1.0.pdf)。
- 开发资源参考：[龙邱 2K300/2K301 软件库](https://gitee.com/lq-tech/Loongson_2k300_301_Library)（外设例程；2K301 与 2K300 基本通用）。
- **检索限制**：当前工具环境对 loongson.cn / gitee.com / csdn / 0539edu 的页面正文抓取被域名校验或访问限制阻止，以上数值来自搜索引擎返回的页面摘要并做了多来源交叉核对；第三方资料存在“双核/4GB 内存”等与官方口径不一致的说法，本实现按官方产品页/数据手册口径（单核、4Gb=512 MiB）记录，正式规则仍以官方最新原文为准。

## 2. 完成内容

| 编号 | 状态 | 实现与测试证据 |
|---|---|---|
| C1 目标芯片参考画像 | PASS | 新增 `include/fogrescue/core/target_chip.hpp` / `src/core/target_chip.cpp`：`loongson_2k0300`、`loongson_2k0301` 画像（LA264 单核 1 GHz、L1 32KiB×2、L2 512KiB、DDR4-1600、2K0301 512MiB 合封 RAM、外设容量、无 NPU/GPU/MIPI-CSI、证据状态/来源/核验日期）；未知型号返回空；`core.target_chip` 95 项检查通过 |
| C2 芯片资源/能力校验 | PASS | `ChipResourceRequirements` + `check_chip_resources` 覆盖 PWM/TIMER/ADC/USB/LCD/GMAC/CAN-FD/SPI/I²C/UART/GPIO、RAM 上限（仅 2K0301 合封）与 NPU/GPU/MIPI-CSI 能力拒绝 |
| C3 目标时序频率缩放 | PASS | `TargetTimingConfig.target_chip/effective_frequency_hz/reference_frequency_hz`；`scale_target_service_time` 按 `ceil(service*ref/eff)` 缩放默认/分任务服务时间；未知芯片、超频、孤立频率字段、溢出错显式拒绝；`TargetTimingScheduler` 解析后返回缩放配置与完成时刻；`core.target_timing` 扩充测试通过 |
| C4 CLI / Workbench / Manifest / 重仿真 | PASS | CLI `--target-chip`、`--target-chip-freq-hz`、`--target-service-reference-hz`（要求 `--target-service-ms>0`）；遥测/`workbench_state.json` 导出目标芯片频率字段，界面显示 `vendor specs, not cycle-accurate`；Manifest `run_config.target_timing` 记录芯片字段与完整 `chip_profile` 摘要；`fogrescue_resim` 解析重建并复现（参考实验启用 2K0301、1GHz→500MHz 缩放） |
| 文档 | PASS | README、`docs/DEVELOPER_PREVIEW.md`、ADR-051、`docs/README.md`、`docs/adr/README.md` 更新；基线 `docs/01–09` 与 `MANIFEST.json` 未改动 |

## 3. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug 全量构建 + CTest | PASS | 52/52 passed |
| Windows MSVC Release 全量构建 + CTest | PASS | 52/52 passed |
| WSL Ubuntu-24.04 `linux-gcc-debug` 构建 + CTest | PASS | 52/52 passed（GCC warnings-as-errors） |
| 图形工作台构建与自动冒烟（`--target-chip=loongson_2k0301 --target-chip-freq-hz=500000000 --target-service-reference-hz=1000000000 --target-service-ms=1`） | PASS | 构建通过；运行 rc=0，`workbench_state.json` 导出 `target_chip_id=loongson_2k0301`、max=1GHz、eff=500MHz、ref=1GHz；Manifest `run_config.target_timing` 含芯片字段与 `chip_profile`（core_count=1、max_frequency_hz=1e9、pwm_channels=4、has_npu=false、not_cycle_accurate=true、evidence_status=vendor_published_not_cycle_accurate） |
| C++ 安全 lint / clang-format | PASS | `tools/lint_cpp.py` 通过 |
| 文档 / 基线 / 审阅规则门禁 | PASS | `check_docs.py`、`verify_baseline.py`（15/15）、`check_review_rules.py` 与自测通过 |
| WSL Sanitizer / TSan / Release+UBSan / gcov 覆盖率 / clang-tidy / LoongArch | NOT RUN | 由 CI 复验 |
| A11 实车闭环 / A12 真实性标定 | BLOCKED | 未标定状态不变 |

## 4. 复现命令（仓库根目录）

```powershell
cmake --build --preset windows-msvc-debug
ctest --preset windows-msvc-debug --output-on-failure
cmake --build --preset windows-msvc-release
ctest --preset windows-msvc-release --output-on-failure
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-debug
cmake --build build/render-poc --target fogrescue_workbench_gui
uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
uv run --no-sync python tools/review/check_review_rules.py
uv run --no-sync python tools/review/test_check_review_rules.py -v
```

## 5. 已知限制

- 芯片规格来自公开搜索摘要且无法在本环境直接打开官方 PDF 全文；板卡型号、竞赛允许范围与正式规则细则需以官方最新发布为准，不将公开问答硬编码为竞赛事实。
- 仅实现静态参考画像、资源容量检查与单核频率线性缩放；不含微架构/周期精确仿真、缓存/带宽/温度降频/动态调频建模，也不包含板卡级引脚复用与驱动。
- 未实现数字/光学 HIL 协议或龙芯板卡联调；A11/A12 仍 BLOCKED。
