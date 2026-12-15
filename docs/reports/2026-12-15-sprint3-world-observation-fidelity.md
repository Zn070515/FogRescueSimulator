# 2026-12-15 World & Observation Fidelity Sprint III 验证报告

关联：[ADR-029](../adr/029-world-observation-fidelity-sprint3.md)、`docs/03_WORLD.md`、`docs/04_TIME_AND_FIDELITY.md`、`docs/06_WORKBENCH.md`、`docs/08_DELIVERY_AND_TESTS.md`

## 1. 完成内容

| 能力 | 状态 | 证据 |
|---|---|---|
| 场外定位进入比赛画面 | PASS | `PhysicalToVirtualTransform` 显式 Physical→Virtual 映射；`WorldRenderer` 记录带时间戳定位测量，`kCompetitionDisplay`/`kVehicleCamera` 按事件时刻零阶保持查询（不使用未来测量）；`core.render_observation_source` 验证测量位姿改变画面、参考像素一致、早于测量时刻不泄漏、开发者视图保持真值 |
| 定位对算法默认不开放 | PASS | `RuntimeConfig::expose_localization_to_algorithm` 默认 `false`；`core.localization` 验证默认 bundle 无定位、显式实验开启后才有测量（仍非真值） |
| 传感器最新采样缓存与过期 | PASS | `SensorSuiteOutput` fresh 标记；各设备缓存保留 `sample_time_ns/delivery_time_ns/valid`；非采样物理步不再清空；`max_sample_age_ns` 过期标记；`core.sensors`、`core.runtime_control` 验证 |
| 编码器真实物理步积分 | PASS | 每物理步按位姿增量积分左右轮行程（含转向差速），采样时量化为 ticks；间歇运动 2.5mm 不再被末端速度法算成 0；5ms vs 10ms 采样周期在 t=10ms 累计距离一致；`core.sensors` 验证 |
| 多速率传感器触发算法 | PASS | `RuntimeConfig::sensor_triggered_algorithm`；无相机帧时由到期 IMU/编码器/距离样本触发帧缺省 `ObservationBundle`；`core.runtime_control` 验证无帧 3 次触发与无标志时 0 次 |
| C ABI v2 多传感器 | PASS | 头文件新增 v2 入口/观测视图/IMU/编码器/距离结构，v1 保持不变；`CAlgorithmAdapter` 与 `DynamicAlgorithm` 优先 v2、回退 v1；`core.c_algorithm_adapter`、`core.dynamic_algorithm`（v2 测试插件）、`core.c_header_c` 验证 |
| 统一几何查询 | PASS | `core/geometry` 提供射线 vs 旋转 OBB/圆柱（含垂直高度）与车辆圆 vs 实体轮廓；碰撞检测与距离传感器共用；长条边线道路中央不再误判；`core.geometry` 验证 |
| 虚拟雾/物理大气/设备退化分离 | PASS | `AtmosphericFogConfig` 仅使用显式物理光程，不读取 `kFogZone`；虚拟雾区存在时距离传感器默认不受衰减；显式大气消光概率统计（400 次约 50%）与非法配置拒绝；`core.sensors` 验证 |
| 算法 epoch 与控制权切换 | PASS | `algorithm_epoch_provider` + `kStop`/`kHold`；切换时丢弃 pending worker/目标时序/命令队列旧结果，旧 epoch 结果按 stale 丢弃；默认 `kStop` 注入零速/零转角，`kHold` 显式保持；`core.runtime_control` 验证 |
| 工作台任务/路径/多速率接入 | PASS | `WorkbenchSessionConfig` 接入 `mission`/`vehicle_pose_transform`/`sensor_triggered_algorithm`；CLI 新增 `--mission`、`--entity-path`、`--sensor-triggered`；GUI 自动验证状态 JSON 中 mission、实体路径位移、`measured_pose_used=true`、`pose_sample_time_ns=400000000`、`sensor_triggered_algorithm_steps=69` |
| 回归测试与文档 | PASS | 新增 `core.geometry`、`core.runtime_control` 及传感器/定位/C ABI/渲染链扩展；ADR-029、本报告、README/文档索引与 RA-010 不变量锚点更新 |

## 2. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug + CTest | PASS | `pwsh -NoProfile -File tools/build.ps1`：41/41 tests passed |
| Windows render-poc 构建与渲染测试 | PASS | `fogrescue_renderer`、`test_render_observation_source`、`fogrescue_workbench_gui` 构建成功；`ctest --test-dir build/render-poc -R render_observation_source` PASS |
| WSL Linux GCC ASan+UBSan | PASS | `pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize`：41 项中 37 passed、4 skipped（Linux 无模型运行库），无 sanitizer 报告 |
| GUI 自动验证（mission/entity-path/sensors/localization/sensor-triggered） | PASS | 160 步状态：mission `demo_fog_rescue_experimental`，pedestrian_1 路径移动到 x=1.32，latest_display `measured_pose_used=true`、`pose_sample_time_ns=400000000`，`sensor_triggered_algorithm_steps=69`；`verify_workbench_gui.py --expect-sensors --expect-localization` RESULT PASS |
| clang-tidy（core/workbench_ui） | PASS | `run_clang_tidy.py --build-dir build/windows-msvc-debug --paths src/core --paths src/workbench_ui`：36 files clean |
| `lint_cpp.py` / clang-format | PASS | 144 C/C++ files，0 unhandled safety constructs，formatting PASS |
| 文档门禁 / 基线 / 审阅规则 | PASS | `check_docs.py`、`verify_baseline.py`、`check_review_rules.py`（14 条规则含新增 Sprint III 不变量锚点）均 PASS |
| GitHub Actions 远端运行 | NOT RUN | 未触发远端 Actions |
| A11 真实车辆闭环 / A12 真实性标定 | BLOCKED | 车辆参数/接口仍待确认；所有新增模型参数均为未标定实验假设 |

## 3. 复现命令（仓库根目录）

```powershell
pwsh -NoProfile -File tools/build.ps1
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize

# render-poc 构建与渲染链测试
cmake --build build/render-poc --target fogrescue_renderer test_render_observation_source fogrescue_workbench_gui
ctest --test-dir build/render-poc -R render_observation_source --output-on-failure

# GUI 自动验证（mission + 实体路径 + 传感器/定位/多速率）
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/sprint3_verify "ES1-142-B-P4=build/render_poc/qr.png" --auto-steps=160 --sensors=on --sensor-triggered=on --localization=on --collisions=on --mission=config/missions/demo_fog_rescue_experimental.json --entity-path=pedestrian_1=0.05,loop,1.3,0.85,1.4,0.85 --screenshot=build/sprint3_verify/workbench.png --hidden
uv run --extra poc python tools/poc/verify_workbench_gui.py build/sprint3_verify --screenshot build/sprint3_verify/workbench.png --expect-sensors --expect-localization

uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
uv run --no-sync python tools/review/check_review_rules.py
uv run --no-sync python tools/run_clang_tidy.py --build-dir build/windows-msvc-debug --clang-tidy "C:/Program Files/LLVM/bin/clang-tidy.exe" --paths src/core --paths src/workbench_ui
```

## 4. 已知限制

- 车辆包络仍为未标定圆半径，定位噪声/偏置/漂移/延迟、传感器安装与噪声参数、大气消光系数均为实验假设，A12 仍 BLOCKED；A11 真实车辆闭环仍 BLOCKED。
- 首个有效定位样本之前，比赛显示/车载相机回退到当前快照位姿（`measured_pose_used=false`），该启动退化窗口需待初始位姿规则确认后完善。
- 距离传感器使用水平射线与单高度切片，未完整建模三维网格、多径反射、材质与设备类型差异；虚拟雾与物理大气已解耦，但物理大气模型为均匀介质近似。
- C ABI v2 不暴露场外定位坐标（需规则确认）；异步任务仍无法强制终止受信任但无限循环的插件代码。
- 工作台仍不包含完整场景编辑器、完整实验回放、官方双视角协议适配与安装包分发；模型推理库跨平台强制测试仍依赖外部运行库。
