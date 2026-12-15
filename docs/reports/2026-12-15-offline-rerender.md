# 2026-12-15 离线确定性重仿真观察者与任意视角重渲染验证报告

关联：[ADR-040](../adr/040-offline-resimulation-rerender.md)、[ADR-036](../adr/036-offline-resimulation-and-branch-execution.md)、[ADR-017](../adr/017-formal-renderer-observation-chain.md)、[DEVELOPER_PREVIEW.md](../DEVELOPER_PREVIEW.md)

## 1. 完成内容

| 编号 | 状态 | 实现与测试证据 |
|---|---|---|
| RR-01 重仿真快照观察回调 | PASS | `run_resimulation()` 新增可选 `ResimulationStepObserver(TimeNs, WorldSnapshot const&)`，初始状态与每个物理步后回调；`core.resimulation` 验证回调时间单调、首尾覆盖 0..end、快照时间一致且同算法事件仍 100% 匹配 |
| RR-02 离线重渲染工具 | PASS | 新增 `poc/resim_rerender/main.cpp` 与可选目标 `fogrescue_rerender`（`FOGRE_BUILD_RENDERER=ON`）；支持 `--time-ms`、`--view=developer|referee|competition|vehicle`、`--generation`、demo/plugin/model 算法与 `label=qr.png` 资源；从 Manifest 重建 renderer 视图/显示/双视角/vehicle camera/fog 配置，观察者在线选取不晚于请求时间的最近快照并按视图输出 PNG 与 `rerender_report.json` |
| RR-03 安全/显式限制 | PASS | 缺 QR 纹理显式报错不造假贴图；报告标注 `pose_source=virtual_ground_truth`、`optics_calibrated=false`、`vehicle_calibrated=false`、重仿真 warnings 与 requested/snapshot 时间；沿用重仿真对异步/丢事件/缺像素/中途变更等拒绝 |
| RR-04 验证脚本与文档 | PASS | 新增 `tools/poc/verify_rerender.py`；更新 README/DEVELOPER_PREVIEW/索引并新增 ADR-040/本报告 |

## 2. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug CTest | PASS | 46/46 passed（含新增观察者断言） |
| Windows MSVC Release CTest | PASS | 46/46 passed（配置本地模型运行库后） |
| WSL Ubuntu-24.04 ASan+UBSan | PASS | `tools/build-wsl.ps1 -Preset linux-gcc-sanitize`：46/46 passed，无 sanitizer 报告 |
| `fogrescue_rerender` 构建（Render 目标） | PASS | `build/render-poc` 构建成功并运行 |
| 真实 GUI 录制日志重渲染 | PASS | 对 `build/resim_run/rec2/experiment.json`（DemoVision、64 MiB 侧车 stride=1、含传感器/定位/碰撞/任务/实体路径）执行 `--time-ms=100,250 --view=referee,vehicle,competition --algorithm=demo ES1-142-B-P4=...`：退出 0，`renders=6`，`matches_original=true`；referee/vehicle 720×540、competition 960×720；`verify_rerender.py --expect-view referee --expect-view vehicle --expect-view competition --expect-min-renders 6` RESULT PASS（图像非空、尺寸正确、快照时间不晚于请求、三视角两个时间点渲染均不同）；人工查看 `vehicle_0.png` 为正常车辆前视渲染 |
| lint / clang-format / docs / baseline / review rules | PASS | `lint_cpp.py`、`check_docs.py`、`verify_baseline.py`、`check_review_rules.py` 全部 PASS |
| A11 车辆闭环 / A12 真实性标定 | BLOCKED | 未标定状态保持不变 |

## 3. 复现命令（仓库根目录）

```powershell
pwsh -NoProfile -File tools/build.ps1
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize

# 先准备一个完整侧车录制的 GUI 实验（示例见 DEVELOPER_PREVIEW 第 7 节）
cmake --build build/render-poc --target fogrescue_rerender
build/render-poc/src/renderer/fogrescue_rerender.exe build/resim_run/rec2/experiment.json --out-dir=build/rerender_run --time-ms=100,250 --view=referee,vehicle,competition --algorithm=demo "ES1-142-B-P4=build/render_poc/qr.png"
uv run --extra poc python tools/poc/verify_rerender.py build/rerender_run --expect-view referee --expect-view vehicle --expect-view competition --expect-min-renders 6

uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
uv run --no-sync python tools/review/check_review_rules.py
```

## 4. 已知限制

- 仅支持可重仿真的实验（确定性同步、完整日志、帧像素可用、无中途参数变更/算法切换）；异步/丢事件/缺像素日志拒绝。
- 重渲染使用 Virtual Ground Truth 位姿与权威实体状态，不重放定位噪声/丢包、拍屏曝光/滚动快门/畸变或录制时显示刷新时序；`competition` 视图是直接渲染的虚拟显示画面，不等同于拍屏观测帧。
- 依赖 raylib/OpenGL 隐藏窗口与外部 QR 纹理；未在默认 core-only 构建/包内；光学/车辆参数仍全部未标定，官方双视角/规则未确认，A11/A12 保持 BLOCKED。
