# ADR-001: Python 工具环境与 Linux（WSL）构建基线

- **日期**：2026-12-14
- **状态**：Accepted
- **关联**：`AGENTS.md`（Windows 开发可用、Linux 可构建/测试）；`docs/adr/000-baseline.md`

## 背景

项目以 Windows 为主要开发平台，同时需要保证 Linux 可构建与测试。开发环境约定如下：

1. 如需使用 Python，在仓库根目录通过 `uv` 管理 `.venv`，不污染全局环境。
2. 开发环境提供 WSL，可用于 Linux 构建与测试验证。

## 开发环境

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

## 决定

1. **Python 环境**：仓库根目录提供 `pyproject.toml`（`[tool.uv] package = false`，基础依赖为空，`requires-python >= 3.10`）。工具与验证脚本统一用 `uv run python tools/...` 在项目 `.venv` 内执行；`.venv/` 由 `.gitignore` 排除，`uv.lock` 纳入版本控制以便复现。研究/PoC 可选依赖放在 `poc` extra（如 `opencv-python`）。C++ 核心运行不依赖 Python。
2. **Linux 构建**：`CMakePresets.json` 提供 `linux-gcc-debug` / `linux-gcc-release`（Ninja + 系统 GCC），仅在 Linux 主机生效；Windows 侧通过 `tools/build-wsl.ps1` 在 WSL 的 `Ubuntu-24.04` 中执行 configure/build/ctest。
3. **验证范围**：Linux 下验证 W0 构建链 smoke test 与后续核心/算法测试；不改变渲染/物理/推理后端的选型待决状态。

## 验证记录

| 验证项 | 命令 | 结果 |
|---|---|---|
| uv 环境创建 | `uv sync`（仓库根，生成 `.venv`、`uv.lock`） | PASS，Python 3.14.6 |
| 基线校验（venv 内） | `uv run python tools/verify_baseline.py` | PASS |
| Linux Debug 构建+测试 | `pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-debug -Clean` | PASS（GCC 13.3.0 / CMake 3.28.3 / Ninja 1.11.1） |
| Linux Release 构建+测试 | `pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-release -Clean` | PASS |

完整环境与输出摘要见 `docs/reports/2026-12-14-wsl-linux-build.md`。

## 已知不足与待决事项

- WSL 构建目录位于 `/mnt/c/...`（跨文件系统），性能低于 WSL 原生 ext4；当前项目规模无影响，大型构建可迁移到 Linux 文件系统内的构建目录。
- Linux 下尚未验证需要图形/X11 依赖的 raylib 渲染路径与完整第三方库组合。
- `.venv` 基础依赖为空；引入研究/分析依赖时通过 `uv add` 写入 `pyproject.toml` 与 `uv.lock`，不手工 pip 安装到项目环境。
- `tools/probe_toolchain.ps1` 暂未自动探测 WSL 内工具链。
