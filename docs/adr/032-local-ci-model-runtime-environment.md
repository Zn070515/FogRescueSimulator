# ADR-032: 本地/CI 模型运行库环境自动接入

- **日期**：2026-12-15
- **状态**：Accepted
- **关联**：[ADR-008](008-onnx-model-backend.md)、[ADR-011](011-litert-tflite-backend.md)、[ADR-027](027-loongarch-cross-build-and-behavior-probe.md)、[ADR-031](031-experiment-manifest-v2-and-replay-workspace.md)、`docs/08_DELIVERY_AND_TESTS.md`（A08）

## 背景

此前 `FOGRE_ORT_LIBRARY` / `FOGRE_LITERT_LIBRARY` 未在本机或 CI 测试任务中统一提供，导致 4 个真实模型测试（`core.onnx_model`、`core.onnx_model_algorithm`、`core.litert_model`、`core.tflite_model_algorithm`）在 Linux 预设与干净 CI 环境里以返回码 77 跳过；同时 LoongArch64 QEMU 测试不能加载宿主机 x86_64 运行库，若环境变量泄漏会导致 QEMU 子进程尝试加载错误架构库而异常。

## 决策

1. **运行库来源**：使用官方 Python 包 `onnxruntime==1.32.0`（标准动态库 `onnxruntime.dll` / `libonnxruntime.so*`）与 `ai-edge-litert==2.4.1`（LiteRT Next C API 动态库 `libLiteRt.dll` / `libLiteRt.so`），仍通过运行时 `dlopen/LoadLibraryExW` 动态加载，不引入编译期强依赖。
2. **环境发射脚本**：新增 `tools/poc/emit_model_runtime_env.py`，不导入原生模块，仅根据 `importlib.util.find_spec` 定位包目录并输出 `FOGRE_ORT_LIBRARY=` / `FOGRE_LITERT_LIBRARY=` 行；供 `$GITHUB_ENV`/本地 shell 使用，缺失包时返回非零。
3. **CI 工作流**：`.github/workflows/ci.yml` 的 `build-windows`、`build-linux`、`build-linux-release`、`build-windows-gui-release`、`coverage`、`sanitize-linux`、`tsan-linux`、`ubsan-release` 统一使用 pinned `actions/setup-python`（3.12）安装两套运行库并写入 `GITHUB_ENV`；`coverage` 去掉已可真实运行的 ONNX/LiteRT 源文件排除（仅保留本地复杂检测模型不可得的 `tflite_model_algorithm.cpp` 与工作区 UI `model_workspace.cpp` 排除）。
4. **本地持久环境**：
   - WSL 安装 clang/clang-tidy 18、shellcheck、qemu-user-static、LoongArch64 交叉 GCC 13.3 工具链，并在 `/etc/profile.d/fogrescue-ci-env.sh` 提供模型运行库与可选本地复杂/自定义算子 TFLite 模型路径；
   - Windows 用户环境变量提供对应的 `onnxruntime.dll`、`libLiteRt.dll` 与本地 TFLite 模型路径（不写入仓库）；
   - `tools/build-wsl.ps1` 为 `linux-loongarch64-cross` 的 CTest 显式 `env -u` 清除宿主机模型环境变量，避免错误架构库导致 QEMU 异常，保持 4 项 LoongArch 模型测试按既定规则跳过。

## 理由与替代方案

- 不在仓库中提交二进制运行库（体积、许可与跨平台分发问题）；通过 CI/本机环境注入路径。
- 不把测试改为强制失败：缺少运行库时仍允许显式 SKIP（77），但本机与 CI 测试 job 现在默认安装运行库，使真实模型测试实际执行。
- 不做 LoongArch64 运行库交叉编译（目前无官方 LoongArch 运行库包）；QEMU 模型测试保持 SKIP 并在报告中标注。

## 后果与已知限制

- 原生 Windows 与 Linux 各测试预设均无模型跳过；LoongArch64/QEMU 仍有 4 项模型测试跳过。
- CI 每个测试 job 增加一次 Python/pip 安装步骤（约 35 MB wheels），依赖 PyPI 可用性；运行库版本固定为 `onnxruntime==1.32.0`、`ai-edge-litert==2.4.1`。
- 本机 Windows/WSL 的可选复杂模型路径属于用户本地数据，不进入公开仓库；CI 只运行仓库内夹具测试。
