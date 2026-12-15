# 2026-12-15 LoongArch64 交叉编译测试与跨架构行为差异验证报告

关联：[ADR-027](../adr/027-loongarch-cross-build-and-behavior-probe.md)、`docs/01_SCOPE.md`、`docs/05_INTEGRATION.md`

## 1. 完成内容

| 能力 | 状态 | 证据 |
|---|---|---|
| LoongArch64 交叉工具链文件 | PASS | `cmake/toolchains/loongarch64-linux-gnu.cmake` 使用 `loongarch64-linux-gnu-gcc-13/g++-13`，支持 env 覆盖与 qemu 测试仿真器 |
| 交叉编译 preset | PASS | `linux-loongarch64-cross`（Debug + warnings-as-errors，默认 core/algorithms/tests，无 GUI/渲染器） |
| 交叉编译全部默认目标 | PASS | 交叉构建成功；`core`、`algorithms`、C ABI 插件共享库、全部 tests 与 `fogre_behavior_probe` 均生成 LoongArch64 ELF |
| QEMU 运行全部测试 | PASS | `ctest --preset linux-loongarch64-cross --output-on-failure --no-tests=error`：38 项中 34 passed、4 skipped（模型运行库测试），含异步 worker、动态库热重载、C ABI、传感器/定位/碰撞/雾/模糊解析器 smoke |
| 行为探针 | PASS | `fogre_behavior_probe` 输出固定 JSON：时间/延迟队列/RNG/雾光学/JSON 解析/YOLO 解码/C ABI/DemoVision/闭环 Runtime |
| 行为差异比较器 | PASS | `tools/check_arch_behavior.py` 精确比较离散/结构字段，浮点按 abs/rel 容差；自测 5 tests OK |
| 原生 vs LoongArch64 行为对比 | PASS | 后续 ADR-028 增加 target_timing 段后为 232 字段（68 浮点）全部等价，max_abs=0.000e+00 / max_rel=0.000e+00；`RESULT: PASS` |
| CI 接入 | PASS（本地配置；远端待下次 push 验证） | `.github/workflows/ci.yml` 新增 `loongarch64-cross` job；RA-013/RA-010/PR 模板更新 |
| Windows 默认测试 | PASS | 38/38 tests passed（新增 `core.behavior_probe`） |

## 2. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| LoongArch64 交叉编译（GCC 13.3.0 + warnings-as-errors） | PASS | `cmake --preset linux-loongarch64-cross && cmake --build --preset linux-loongarch64-cross` |
| LoongArch64 QEMU CTest | PASS | 38 项：34 passed、4 skipped |
| 跨架构行为比较 | PASS | `python3 tools/check_arch_behavior.py --native build/behavior-native.json --target build/behavior-loongarch.json`：232 fields / 68 floats，max diff 0 |
| 行为比较器自测 | PASS | `uv run --no-sync python tools/test_check_arch_behavior.py -v`：5 tests OK |
| Windows MSVC Debug CTest | PASS | 38/38 tests passed |
| WSL ASan+UBSan（native） | PASS | 38 项中 34 passed、4 skipped，无 sanitizer 报告 |
| 文档门禁 / 基线 / 审阅规则 / actionlint | PASS | `check_docs.py`（92 markdown files）、`verify_baseline.py`（15 files, 0 failed）、14 条规则与 10+6+5 项自测、actionlint 0 findings |
| C++ lint / clang-format | PASS | `lint_cpp.py` 136 文件通过 |
| GitHub Actions 远端运行 | NOT RUN | 新 `loongarch64-cross` job 待推送后首次验证 |

## 3. 复现命令

CI / 标准 Ubuntu 24.04 环境：

```bash
sudo apt-get install -y cmake g++ ninja-build \
  gcc-13-loongarch64-linux-gnu g++-13-loongarch64-linux-gnu \
  binutils-loongarch64-linux-gnu libc6-dev-loong64-cross qemu-user-static
cmake --preset linux-gcc-debug -DFOGRE_WARNINGS_AS_ERRORS=ON
cmake --build --preset linux-gcc-debug --target fogre_behavior_probe
build/linux-gcc-debug/tests/fogre_behavior_probe --output build/behavior-native.json
cmake --preset linux-loongarch64-cross
cmake --build --preset linux-loongarch64-cross
ctest --preset linux-loongarch64-cross --output-on-failure --no-tests=error
qemu-loongarch64-static -L /usr/loongarch64-linux-gnu \
  build/loongarch64-cross/tests/fogre_behavior_probe --output build/behavior-loongarch.json
python3 tools/check_arch_behavior.py --native build/behavior-native.json --target build/behavior-loongarch.json
```

本机 WSL 无 sudo 时，可在本机解包同一批 Ubuntu 24.04 LoongArch 交叉包并通过 `LOONGARCH_CC`/`LOONGARCH_CXX`/`LOONGARCH_SYSROOT`/`LOONGARCH_CROSS_EMULATOR` 指向解包根目录，复用同一 preset。

## 4. 已知限制

- QEMU 用户态仿真是对 ABI/语义/浮点行为的验证，不代表 2K0300/2K0301 真实性能、内存或外设行为，也不能替代实车/HIL 与 A12 标定。
- 交叉构建不包含图形工作台/renderer；LoongArch ONNX Runtime/LiteRT 运行库未提供，4 项真实模型运行测试在 QEMU 下 Skipped。
- CI 使用 Ubuntu LoongArch64 GCC 13.3，比赛板卡实际工具链版本（官方 GCC 8.3/逐飞等）需在真实硬件/板卡环境复核。
- 行为探针覆盖核心数学、解析、C ABI、算法与典型闭环，不等于所有 GUI/外部模型/硬件驱动路径的跨架构证明；新增依赖非确定性/平台差异路径时应扩展探针。
