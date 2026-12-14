# ADR-001: Python 工具链与 Linux（WSL）构建基线

- **日期**：2026-12-14
- **状态**：Accepted
- **关联**：`AGENTS.md`（Windows 开发可用、Linux 可构建/测试为目标）；`docs/adr/000-baseline.md`；本 ADR 取代 ADR-000 中「Linux 构建 NOT RUN」与依赖环境相关的未决状态

## 背景

ADR-000 记录本机为 Windows，Linux 构建未验证，Python 脚本使用系统 Python 3.13。队伍进一步明确两点约束：

1. 如需要 Python，在仓库根目录用 `uv` 管理 `.venv`（不污染全局环境）。
2. 本机已有 WSL，可用于 Linux 构建/测试验证。

## 本机探明情况

| 项 | 实测值 |
|---|---|
| WSL 发行版 | `Ubuntu-24.04`（Ubuntu 24.04.4 LTS，WSL 2） |
| Linux 编译器 | g++ (Ubuntu 13.3.0-6ubuntu2~24.04.1) 13.3.0 |
| Linux CMake | 3.28.3（满足项目 `>= 3.25`） |
| Linux Ninja | 1.11.1 |
| Linux make | GNU Make 4.3 |
| Linux git | 2.43.0 |
| 逻辑核 | 16 |
| uv | 0.13.9；`uv sync` 使用 CPython 3.14.6 创建根目录 `.venv` |

## 决策

1. **Python 环境**：仓库根目录新增 `pyproject.toml`（`[tool.uv] package = false`，当前无第三方依赖，`requires-python >= 3.10`）。开发/工具脚本统一用 `uv run python tools/...` 在项目 `.venv` 内执行；`.venv/` 由 `.gitignore` 排除，`uv.lock` 纳入版本控制以便复现。C++ 核心运行不依赖 Python。
2. **Linux 构建**：`CMakePresets.json` 增加 `linux-gcc-debug` / `linux-gcc-release`（Ninja + 系统 GCC），仅 `hostSystemName == Linux` 时可用；Windows 侧通过 `tools/build-wsl.ps1` 调用 WSL 的 `Ubuntu-24.04` 执行 configure/build/ctest。
3. **验证范围**：当前仅验证 W0 构建链 smoke test 在 Linux 下 PASS；不改变 ADR-000 中关于渲染/物理/推理 PoC 与业务待决项的结论。

## 验证记录

| 验证项 | 命令 | 结果 |
|---|---|---|
| uv 环境创建 | `uv sync`（仓库根，生成 `.venv`、`uv.lock`） | PASS，Python 3.14.6 |
| 基线校验（venv 内） | `uv run python tools/verify_baseline.py` | PASS，29/29 |
| Linux Debug 构建+测试 | `pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-debug -Clean` | PASS，1/1 tests passed（GCC 13.3.0 / CMake 3.28.3 / Ninja 1.11.1） |
| Linux Release 构建+测试 | `pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-release -Clean` | PASS，1/1 tests passed |

完整环境与输出摘要见 [`docs/reports/2026-12-14-wsl-linux-build.md`](../reports/2026-12-14-wsl-linux-build.md)。

## 已知不足与待决项

- WSL 构建目录位于 `/mnt/c/...`（跨文件系统），性能低于 WSL 原生 ext4；当前项目规模无影响，大型构建可后续迁到 Linux 文件系统内的构建目录。
- Linux 下仅验证了 smoke test 与 g++；尚未在 Linux 上验证第三方依赖（Catch2 / OpenCV / Eigen 等）与引擎 PoC。
- `.venv` 当前无第三方包；引入研究/分析依赖时通过 `uv add` 写入 `pyproject.toml` 与 `uv.lock`，不手工 pip 安装。
- `tools/probe_toolchain.ps1` 暂未自动探测 WSL 内工具链，如需可后续补充。
