# 2026-12-14 W2/W3 真实渲染→像素算法→指令记录闭环演示

关联：`AGENTS.md` 开发流程第 2 条（官方演示风格场景跑通真实渲染→观测→实际算法→指令记录）、`docs/03_WORLD.md`、`docs/04_TIME_AND_FIDELITY.md`、`docs/05_INTEGRATION.md`、`docs/08_DELIVERY_AND_TESTS.md`（W2/W3、A04/A06/A07/A10）

## 1. 新增模块

| 模块 | 文件 | 能力 |
|---|---|---|
| 演示视觉算法 | `include/fogrescue/algorithms/demo_vision.hpp`、`src/algorithms/demo_vision.cpp`、`src/algorithms/CMakeLists.txt` | `DemoVisionAlgorithm` 实现 `IAlgorithm`，**仅处理 `Frame` 像素**（无真值访问）：检测下 1/4 图像区域近白道路像素并估计道路中心偏差，计算前轮转角指令（实验性增益，未标定）；检测画面红色实体面积/包围盒，超阈值时减速并在 `DebugOutput` 报告检测框；支持 RGB8/BGR8/GRAY8 与参数校验；`frames_processed()` 计数与 `on_reset()` |
| 闭环演示程序（可选构建） | `poc/render_poc/closed_loop_demo.cpp`、`poc/render_poc/CMakeLists.txt` 新目标 `fogrescue_closed_loop_demo` | 加载 `config/scenes/demo_fog_rescue.json`，隐藏窗口 raylib 离屏渲染 720×540 观察帧（每 20 ms 一帧，共 10 帧，过滤 `observation_visible=false`，无调试叠加），构造 `core::observation::Frame` 提交给 `SimulationRuntime`；运行时施加 40 ms 图像延迟（0–5 ms 抖动）→ 调用 `DemoVisionAlgorithm` → 20 ms 指令延迟（0–5 ms 抖动）+ 高斯噪声（速度 `σ=0.05 m/s`、转角 `σ=0.008726646 rad`）→ 输出 10 条生效指令 `commands.csv` 与逐帧算法 `debug.txt`，并导出每帧 PNG |
| OpenCV 验证脚本 | `tools/poc/verify_closed_loop.py` | 验证 10 张 720×540 观察帧、首帧 OpenCV QR 真实解码、`debug.txt` 道路/红色实体检测中间结果、`commands.csv` 10 行且 generation/steering kind/时序顺序（issued ≤ target ≤ actual）及 `effective = original + noise_delta`、检测到红色实体时减速 |

## 2. 新增测试

| CTest 名称 | 测试文件 | 覆盖验收点 |
|---|---|---|
| `core.demo_vision` | `tests/test_demo_vision.cpp` | 配置非法参数拒绝；合成 RGB 帧道路偏右/偏左对应正/负转角与幅度；红色实体减速并输出正确包围盒与标签；空白帧无道路时无指令但 DebugOutput 仍绑定源帧；无帧 bundle 处理；`on_reset()` 计数清零；BGR8 通道处理；不访问任何世界真值 |

## 3. 执行结果

### 核心与算法测试

- Windows MSVC Debug：`pwsh -NoProfile -File tools/build.ps1` → **14/14 tests passed**。
- WSL Linux GCC Debug：`pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-debug` → **14/14 tests passed**（可选渲染 PoC 默认关闭）。

### 闭环演示实测（Windows 11 + RTX 4090 + MSVC 19.44 + raylib 5.5 + OpenCV 5.1）

运行命令（路径以相对路径表示）：

```text
build/render-poc/poc/render_poc/fogrescue_closed_loop_demo.exe config/scenes/demo_fog_rescue.json build/render_poc/qr.png build/render_poc/closed_loop 320 240
```

实际摘要输出：

```text
exit=0 wall_ms=436.3
closed_loop scene=demo_fog_rescue window=320x240 frames_rendered=10 submit_rejected=0 observations_delivered=10 debug_outputs=10 commands_submitted=10 commands_effective=10 errors=0 healthy=1
cmd seq=1 gen=1 kind=front_wheel_rad issued=42500000 target=64064187 actual=65000000 orig_v=0.5000 dv=+0.0032 eff_v=0.5032 orig_s=-0.02385 ds=-0.00672 eff_s=-0.03057
cmd seq=2 gen=1 kind=front_wheel_rad issued=62500000 target=85816439 actual=87500000 orig_v=0.5000 dv=+0.0560 eff_v=0.5560 orig_s=-0.02385 ds=+0.00675 eff_s=-0.01709
...
cmd seq=10 gen=1 kind=front_wheel_rad issued=222500000 target=246886511 actual=247500000 orig_v=0.5000 dv=-0.0038 eff_v=0.4962 orig_s=-0.02385 ds=-0.00623 eff_s=-0.03008
```

说明：观察帧按 20 ms 捕获，经 40 ms 基准延迟 + 抖动后首个观察在 42.5 ms 物理步交付；算法通过像素检测到红色实体因此输出 `orig_v=0.5`、道路中心偏差输出 `orig_s≈-0.02385`，指令经 20 ms 延迟/抖动与噪声后生效；`actual` 为物理步边界（2.5 ms 整数倍）且不早于 `target`。

OpenCV / CSV 验证脚本输出（尾部）：

```text
PASS: rendered observation frames = 10 (expected 10)
PASS: first frame shape = (540, 720, 3)
PASS: QR decoded from first rendered observation frame = 'ES1-142-B-P4'
PASS: debug.txt exists
PASS: debug output contains pixel road center estimate
PASS: debug output contains pixel red-entity detection
PASS: debug output contains red_entity detection box
PASS: effective command rows = 10 (expected 10)
...
PASS: at least one command slowed for detected red entity
RESULT: PASS
```

## 4. 已知不足与未完成项

- `DemoVisionAlgorithm` 为演示/验证用途的真实像素算法，不是比赛正式视觉算法；其转角增益、速度阈值均为实验性未标定参数。
- 闭环演示使用静态场景位姿（无车辆运动/物理反馈），仅验证渲染→观测→算法→指令记录链路；车辆闭环（A11）、真实车辆参数标定（A12）仍 BLOCKED。
- 观察帧捕获使用固定物理步对齐的 50 Hz 驱动（20 ms = 8×2.5 ms），尚未接入有理频率 30 Hz 相机曝光/显示刷新/拍屏相机光学模型；`IAlgorithm` 尚无 C ABI/独立 worker、真实耗时模拟与超时策略。
- 闭环演示需 raylib FetchContent（网络）与 OpenGL 图形环境，属于可选构建，不在默认 CI 中运行；Linux/WSL 渲染路径仍未验证。
- 场景 `yaw_rad`、多 QR 标记、`plane`/非雾区 `zone` 的渲染限制同 ADR-003/004。
