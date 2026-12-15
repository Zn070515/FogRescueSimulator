# 2026-12-15 本地 CI 环境补全与无跳过测试报告

关联：[ADR-032](../adr/032-local-ci-model-runtime-environment.md)、[ADR-008](../adr/008-onnx-model-backend.md)、[ADR-011](../adr/011-litert-tflite-backend.md)、[ADR-027](../adr/027-loongarch-cross-build-and-behavior-probe.md)

## 1. 本机环境补全

| 项目 | 处理 | 结果 |
|---|---|---|
| WSL Linux ONNX Runtime | 在 WSL 用户 Python 3.12 环境安装 `onnxruntime==1.32.0`（`~/.local/lib/python3.12/site-packages/onnxruntime/capi/libonnxruntime.so.1.32.0`），原 conda 环境的 1.23.2 未采用以保持与 Windows/CI 一致 | PASS |
| WSL Linux LiteRT | 安装 `ai-edge-litert==2.4.1`（`libLiteRt.so`），真实加载并执行 tiny 动态多 IO 与 5 类 INT8 复杂模型 | PASS |
| WSL 测试工具链 | 安装 clang/clang-tidy 18.1.3、shellcheck 0.9.0、qemu-user-static 8.2.2、LoongArch64 GCC/G++ 13.3 工具链；apt 源临时/本地切换至清华镜像以解决官方源下载过慢 | PASS |
| WSL 持久环境变量 | `/etc/profile.d/fogrescue-ci-env.sh` 导出 `FOGRE_ORT_LIBRARY`、`FOGRE_LITERT_LIBRARY`、`FOGRE_TFLITE_MODEL`、`FOGRE_TFLITE_CUSTOM_OP_MODEL` | PASS |
| Windows 运行库路径 | 为 Python 3.12 安装同版本两套 wheels，并把稳定路径与本地 mybike TFLite 模型路径写入用户级 `FOGRE_*` 环境变量（不写入仓库） | PASS |
| CI 自动化 | 新增 `tools/poc/emit_model_runtime_env.py`；8 个测试 job 安装 Python 3.12 + 两套运行库并注入 `GITHUB_ENV`；coverage 仅保留不可得检测模型相关排除；`build-wsl.ps1` 对 LoongArch cross 清除宿主机模型环境变量 | PASS |

## 2. 验证结果（本地复现 CI jobs）

| CI Job | 状态 | 本地实测证据 |
|---|---|---|
| Windows MSVC Debug + CTest | PASS | 41/41 tests passed；`core.onnx_model` 28 checks、`core.litert_model` 93 checks（含本地复杂模型与自定义算子模型）、ONNX/TFLite 算法测试真实推理通过 |
| Windows 模型工作区 GUI | PASS | ONNX 与 TFLite 模型工作区自动截图/状态验证均 RESULT: PASS（真实后端推理） |
| Linux GCC Debug | PASS | 41/41 tests passed，**0 skipped**（含 4 项真实模型测试，`core.litert_model` 93 checks） |
| Linux GCC Release | PASS | 41/41 tests passed，0 skipped |
| Linux ASan+UBSan | PASS | 41/41 tests passed，0 skipped；无 sanitizer 报告；直接运行 LiteRT 93 checks 通过 |
| Linux TSan（`setarch -R`） | PASS | 41/41 tests passed，0 skipped，无 TSan 报告 |
| Linux Release + UBSan | PASS | 41/41 tests passed，0 skipped |
| Coverage（CTest + 门禁） | PASS | 模拟 CI（不提供本地复杂/自定义模型）：41/41 tests passed；coverage gate 87.84% lines / 93.67% functions，所有未排除文件 ≥70%；仅排除 `tflite_model_algorithm.cpp` 与 `model_workspace.cpp` |
| clang-tidy（Linux GCC compile db，clang-tidy 18） | PASS | `run_clang_tidy.py --build-dir build/linux-gcc-debug --paths src/core --paths src/algorithms --jobs 2`：37 files clean |
| libFuzzer parser smoke（Clang 18 ASan+UBSan） | PASS | `fogre_fuzz_parsers -max_total_time=30 -rss_limit_mb=2048 -dict=tests/fuzz_json.dict`：1,655,661 runs in 31 s，无崩溃 |
| LoongArch64 交叉编译 + QEMU CTest | PASS（4 skipped） | 41 项中 37 passed、4 skipped（无 LoongArch64 ONNX/LiteRT 运行库）；`tools/build-wsl.ps1 -Preset linux-loongarch64-cross` 通过 |
| 原生 vs LoongArch64 行为差异 | PASS | 232 fields / 68 floats：max_abs=0.000e+00，max_rel=0.000e+00 |
| 工作流 lint / 审阅门禁 | PASS | actionlint 1.7.7 0 findings；14 条 review rules + 自测 PASS；docs gate 100 markdown；baseline 15 files PASS；Python compileall PASS |

## 3. 复现命令示例（仓库根目录）

```bash
# Linux/WSL：安装两套运行库并生成环境变量
python3 -m pip install --user --break-system-packages --no-deps \
  onnxruntime==1.32.0 ai-edge-litert==2.4.1
python3 tools/poc/emit_model_runtime_env.py >> "$GITHUB_ENV"
# 之后各 Linux preset ctest 将真实运行模型测试

# 本机 WSL 已安装工具
sudo apt-get install -y clang clang-tidy shellcheck qemu-user-static \
  gcc-13-loongarch64-linux-gnu g++-13-loongarch64-linux-gnu \
  binutils-loongarch64-linux-gnu libc6-dev-loong64-cross

pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-loongarch64-cross
```

## 4. 已知限制

- LoongArch64/QEMU 下 4 项模型测试仍需 LoongArch64 版 ONNX Runtime / LiteRT 运行库，当前无可用官方包，因此保持 SKIP；其余 37 项在 QEMU 下真实运行。
- 远端 GitHub Actions 尚未实际运行；工作流新增的 Python/pip 安装步骤已通过 actionlint 与本地同名命令验证。
- Windows GUI CI 仍排除 `core.render_observation_source`（OpenGL 依赖 runner 环境，属工作流既有策略，本轮本地已通过该渲染测试）。
- 本地复杂 TFLite/custom-op 模型与工具路径属于用户环境，不进入公开仓库；Windows 用户变量需新终端/重启后对新建进程生效。
