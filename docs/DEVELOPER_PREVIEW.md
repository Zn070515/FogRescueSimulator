# Developer Preview 运行说明（实验性、未标定）

本说明面向希望提前接入传统 CV、小型神经网络与传感器融合算法的团队成员，介绍核心 C/C++ 库、C ABI 插件、示例算法、实验场景库、可分发 ZIP 包与已知限制。

> **状态声明**：本项目当前为 **Developer Preview（实验性）**。所有车辆动力学、传感器噪声、雾区光学、拍屏相机、定位与任务判罚参数均未经过实车标定，且不是已确认的官方竞赛协议。`TestPoseProvider` / `TestVehicleStub` 为非物理替身；真实车辆闭环（A11）与真实性标定（A12）保持 **BLOCKED**。不要把示例算法的阈值/增益、场景中的几何或任务规则直接当作比赛规则。

## 1. 包内容与目录

`cpack`（或 `cmake --install`）产出的 Developer Preview 包含：

```text
FogRescueSimulator-DeveloperPreview-<version>-<platform>-<arch>/
├── bin/                                    # C ABI v2/v3 示例插件动态库（.dll/.so）与 fogrescue_resim 重仿真 CLI
├── include/fogrescue/                      # 核心 C++ 头文件与 C ABI 头文件
│   └── c_api/fogrescue_algorithm.h
├── lib/                                    # fogrescue_core / fogrescue_algorithms 静态库与 CMake 导出
│   └── cmake/FogRescue/                    # find_package(FogRescue) 配置
└── share/FogRescue/
    ├── config/scenes/                      # 版本化实验场景 JSON（schema v1）
    ├── config/missions/                    # 版本化实验任务事件规则
    ├── config/models/                      # ModelProfile 示例（ONNX / TFLite）
    ├── examples/algorithms/                # 示例 C 源码
    └── docs/                               # README、插件契约、本说明
```

## 2. 从源码构建与测试

```powershell
# Windows Debug 构建 + 全部 CTest（默认包含核心库、示例插件与场景/配置 Pack 测试）
pwsh -NoProfile -File tools/build.ps1

# 图形化工作台（自动启用渲染器，需要网络拉取 raylib 5.5 与 OpenGL 环境）
cmake -S . -B build/render-poc -G Ninja -DCMAKE_BUILD_TYPE=Release -DFOGRE_BUILD_WORKBENCH_GUI=ON
cmake --build build/render-poc --target fogrescue_workbench_gui
```

Linux/WSL 使用 `pwsh -NoProfile -File tools/build-wsl.ps1`。示例插件与配置 Pack 测试在默认构建中均会运行：

- `core.screen_camera`：单/双视角显示合成、边框、角位置与非法配置拒绝。
- `core.render_observation_source`：真实渲染器双视角进拍屏显示链路与定位失效策略。
- `core.config_pack`：全部场景/任务/模型 Profile 严格加载与任务编译校验。
- `core.sdk_examples`：通过公开 C ABI v2/v3 动态加载并执行三个示例插件（含 v3 多速率任务）。
- `core.frame_store` / `core.workbench_frame_store`：FGFS 侧车格式/CRC/损坏拒绝、抽帧、预算丢弃与原地压缩淘汰、Manifest v4 引用与回放侧车测试。
- `core.scene_editor`：场景参数编辑的严格加载、JSON 往返、合法/非法修改（非有限数、非正尺寸、虚拟实体物理碰撞、QR 空标签等）与原子保存测试。
- `core.ou_noise` / `core.sensors` / `core.localization`：周期项、随机游走统计方差与零 q 恒等、突发丢失状态机时序与饱和、共享源协方差设备扰动映射/保持/周期独立、定位随机游走/周期误差/突发故障。
- `core.localization_fusion`：融合配置校验、未初始化/无效样本、单轮车航位推算、延迟历史插值创新校正、偏航包裹、超时失效与重新有效、历史容量与复位、Runtime 接线（不回写世界状态）。
- `core.target_chip` / `core.target_timing`：龙芯 2K0300/2K0301 画像规格与差异（2K0301 512MiB 合封 RAM）、外设/能力/RAM 资源检查、服务时间频率缩放/取整/溢出/非法输入拒绝、默认/超频/未知芯片/孤立频率校验。
- `core.resimulation`：Manifest 重建新增传感器突发故障、共享源协方差矩阵与定位随机游走/周期误差/突发故障字段。
- `core.workbench_logic`：模型/算法/回放/场景工作区逻辑（回放倍速、录制帧步进、事件类型过滤与搜索；场景工作区加载/参数修改/标志切换/校验/保存/复位）。
- `core.resimulation`：Manifest 重建、录制帧注入、同算法确定性复现、generation reset、插件替换分支、运动学测试车辆与实体行为重建，以及异步/中途变更/丢事件/缺侧车/尾随 pending 等显式拒绝测试。
- `core.entity_dynamics`：常速度/路点路径与实验行为（dwell_patrol / yield_to_vehicle）确定性步进、停留/让行/延迟/复位及严格 JSON 校验。
- `core.vehicle`：`TestVehicleStub`、`TestPoseProvider` 与 `ExperimentalKinematicVehicleModel`（参数校验、直线/圆弧、限幅、倒车、偏航率/舵机语义、复位、Manifest 参数标记）。

## 3. 生成可分发 ZIP 包

```powershell
cmake --preset windows-msvc-release
cmake --build --preset windows-msvc-release
cmake --build build/windows-msvc-release --target package
# 产物位于 build/windows-msvc-release/FogRescueSimulator-DeveloperPreview-*.zip
```

在 Linux 下使用 `linux-gcc-release` 预设执行同样的 `--target package`。也可先用 `cmake --install <build-dir> --prefix <dir>` 检查安装树。包内静态库与导出配置支持 `find_package(FogRescue CONFIG REQUIRED)` 后链接 `FogRescue::Core` / `FogRescue::Algorithms`；模型推理运行库（ONNX Runtime / LiteRT）不随包分发，需由使用者按许可自行提供并设置 `FOGRE_ORT_LIBRARY` / `FOGRE_LITERT_LIBRARY`。

## 4. C SDK 与示例算法

C ABI 头文件：`include/fogrescue/c_api/fogrescue_algorithm.h`（v1 单帧 + v2 多传感器，宿主优先加载 v2）。运行契约见 [PLUGIN_CONTRACT.md](PLUGIN_CONTRACT.md)。

示例源码位于 `examples/algorithms/`，默认构建为共享库：

- `cv_road_centering.c` → `fogrescue_example_cv_road_centering`：纯 C 传统视觉示例，在合规 RGB 帧下用亮度/低饱和白色道路质心做比例转向，结合编码器差速、IMU 角速度与前置距离传感器限速；无帧时减速不伪造视觉结果。
- `sensor_fusion_speed_guard.c` → `fogrescue_example_sensor_fusion_speed_guard`：无相机帧也可运行的传感器融合示例，融合编码器速度、IMU 偏航角速度与前置距离传感器做限速/阻尼转向，适合验证 `--sensor-triggered=on` 调度。
- `multirate_task_controller.c` → `fogrescue_example_multirate_task_controller`：C ABI v3 多速率示例，声明 observation/decision/control/emergency 全部任务位；decision 更新目标速度/转向，control 叠加 IMU 偏航阻尼输出命令，emergency 停车，observation 只报告帧存在；配合 `--multirate=on --decision-ms=20 --control-ms=2.5` 使用。所有参数为未标定占位值。

示例中的阈值与增益仅为接口演示占位参数，必须按实车重新标定。推荐通过工作台加载示例（路径按本机构建目录调整）：

```powershell
# 生成场景所需 QR 贴图（示例标签）
uv run --extra poc python tools/poc/generate_qr_asset.py build/qr_exp_cor.png EXP-COR-0002
uv run --extra poc python tools/poc/generate_qr_asset.py build/qr_exp_int.png EXP-INT-0001

# 传感器融合示例（无帧触发也可推进），并导出状态/实验供检查
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/exp_fog_corridor.json build/sdk_fusion "EXP-COR-0002=build/qr_exp_cor.png" --active-algorithm=plugin --algorithm-plugin=build/render-poc/examples/fogrescue_example_sensor_fusion_speed_guard.dll --sensors=on --sensor-triggered=on --auto-steps=160 --screenshot=build/sdk_fusion/workbench.png --hidden

# 视觉示例 + 十字路口/标牌/行人/雾区场景 + 实验任务
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/exp_intersection_signs.json build/sdk_cv "EXP-INT-0001=build/qr_exp_int.png" --active-algorithm=plugin --algorithm-plugin=build/render-poc/examples/fogrescue_example_cv_road_centering.dll --sensors=on --mission=config/missions/exp_intersection_signs_experimental.json --auto-steps=160 --screenshot=build/sdk_cv/workbench.png --hidden
```

Linux 下动态库后缀为 `.so`。工作台状态 `workbench_state.json` 与实验日志会记录真实插件耗时、指令、DebugOutput、资产哈希与二进制帧侧车身份（Manifest v4）。

## 5. 实验场景库与动态交通实体

除 `demo_fog_rescue.json` 外，配置包提供两个版本化实验场景（均标记 `experimental_not_official`，几何与任务规则不代表官方赛题）：

| 场景 | 主要元素 | 配套任务 | QR 标签 |
|---|---|---|---|
| `config/scenes/exp_intersection_signs.json` | 十字交叉道路、斑马线、停止线、3 个标牌（STOP/SPEED_30/FOG_ZONE_AHEAD）、二维码、雾区、物理桶、两名虚拟行人 | `config/missions/exp_intersection_signs_experimental.json` | `EXP-INT-0001` |
| `config/scenes/exp_fog_corridor.json` | 雾区走廊、路肩、近/深双雾区、2 个标牌、二维码、物理路障/锥桶、两名虚拟行人 | `config/missions/exp_fog_corridor_experimental.json` | `EXP-COR-0002` |

动态行人/实体路径通过命令行配置；带停留/让行/实体避让等实验行为可通过 `--entity-behaviors=<json>` 加载严格校验配置（schema v1，`experimental_not_official`），示例 `config/behaviors/exp_intersection_pedestrians.json` 为 `pedestrian_1` 配置 yield_to_vehicle、为 `pedestrian_2` 配置 dwell_patrol；`config/behaviors/exp_crossing_avoidance.json` 为 `pedestrian_1` 配置 `avoid_entities`（`avoid_distance_m`、`avoid_entity_ids`、`resume_delay_s`）示例：

```powershell
# 交叉口虚拟行人往返穿越（路径脚本 + 停留/让行行为；可观察实体状态与碰撞/任务事件）
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/exp_intersection_signs.json build/scene_int "EXP-INT-0001=build/qr_exp_int.png" --entity-behaviors=config/behaviors/exp_intersection_pedestrians.json --mission=config/missions/exp_intersection_signs_experimental.json --collisions=on --sensors=on --range-fog=0.4 --auto-steps=200 --hidden
```

行为语义仅在 Runtime/`EntityDynamicsEngine::update_step()` 固定物理步路径中完整生效（起始延迟、逐路点 dwell、车辆进入 yield 半径暂停、离开后 resume 延迟恢复、`avoid_entities` 在任一显式目标实体进入 `avoid_distance_m` 时暂停并经 `resume_delay_s` 冷却恢复）；旧纯函数 `update(time)` 对行为实体按普通路点路径求值。`avoid_entities` 必须配置正 `avoid_distance_m` 与非空、去重、非自身且存在于场景的 `avoid_entity_ids`，使用目标实体当前步位姿（确定性的离散步社交避让近似），不构成完整行人行为机/意图规划；行为参数全部是未标定实验假设，不是官方信号灯/交通规则；同一实体不能同时配置 path/motion/behavior，未知实体/非法参数会导致启动报错。

场景语法严格校验，未知字段/非法层归属会拒绝加载；完整 schema 见 `docs/03_WORLD.md` 与 `include/fogrescue/core/scene.hpp`。

## 6. 二进制帧侧车录制与回放（FGFS v3 + FRSQ 帧内/帧间无损压缩）

事件日志与像素持久化分离：`--frame-store=on` 时工作台在输出目录写出 `experiment.frames.bin`（FGFS v3 格式，文件头 16 字节，每条记录 112 字节头 + 存储载荷 + CRC-32；读取器兼容旧 v1 88 字节 raw 记录与 v2 记录）。观测事件 payload 仅保存紧凑引用（`payload_bytes`/`crc32` 仍为原始逻辑像素值）：

```json
"frame_store": {"file": "experiment.frames.bin", "record_index": 3, "payload_bytes": 1166400, "crc32": 123456789}
```

- 帧内压缩：打包 RGB8/BGR8/GRAY8 帧使用 FRSQ 无损编码（64 项颜色索引、小幅 DIFF/LUMA、短/长 RUN、RGB raw；输出严格小于原始大小才采用，否则回退 raw 不膨胀；padding stride 帧回退 raw）。
- 帧间压缩（参考 H.264/H.265 的 I/P 帧、块跳过与运动补偿）：`kFrsqInter` P 帧引用文件顺序中的前一条记录（要求尺寸/格式/stride 一致），按 16×16 块处理：与参考同位置相同的块用 SKIP 游程、变化块做 ±8 整数像素两阶段 SAD 运动估计与无损运动补偿，残差像素以预测像素为基准用 COPY 游程/QOI 风格 DIFF/LUMA/INDEX/RAW 编码，局部高熵块回退 INTRA raw；每帧同时评估帧内 FRSQ 与帧间 FRSQ 并选择更小者，绝不膨胀。`max_inter_frames`（默认 30，0 禁用帧间）限制连续 P 帧数，超限/尺寸格式变化/参考不可用/预算淘汰使参考失效时自动改为独立帧内关键帧。当前 GOP 内链式读取需从关键帧顺序解码（Reader 缓存最近一帧）。
- 记录头显式保存 `codec`（0 raw / 1 FRSQ intra / 2 FRSQ inter）、`stored_crc32`、`stored_bytes`；读取先校验存储 CRC，再解码并校验原始 CRC。实测真实录制渲染场景：仅帧内 FRSQ 约 44–48x；启用帧间后总压缩约 71–208x（相对仅帧内再缩小 1.6–4.4x），真实 GUI 7 帧演示侧车约 4.29x 小于 FGFS v2（40,073 B vs 171,958 B）；Release 帧间模式压缩约 1.0–2.0 ms/帧（含同时评估 intra/inter 候选），解压约 2.7–4.9 GB/s。
- `recording.frame_store` 写入 Manifest v4，记录格式版本（3）、文件名、上限、覆盖策略、压缩策略（`compression: auto_frsq_inter|auto_frsq|raw`）、`max_inter_frames` 与抽帧步长；`workbench_state.json` 的 `frame_store` 字段导出实时统计（stored/compressed/inter/evicted/active_records/current_bytes/payload_bytes_written/stored_payload_bytes_written/error）。

- CLI：`--frame-store=on|off`、`--frame-store-budget-mb=N`（默认 256）、`--frame-store-stride=N`（默认 1，每 N 个交付观测存一帧，长时录制可降频）、`--frame-store-overflow=drop_oldest|drop_new`（默认 `drop_oldest`；预算满时淘汰最旧记录到独立关键帧边界并将存活记录压缩重写到预算一半以下，再追加新帧；若参考会被淘汰则新帧改独立关键帧；`drop_new` 则保持旧记录并显式记录 `frame_store_budget` 省略原因）、`--frame-store-compression=auto_frsq_inter|auto_frsq|raw`（默认 `auto_frsq_inter`）、`--frame-store-gop=N`（默认 30，0 禁用帧间；压缩调参项要求显式 `--frame-store=on`）。
- 启用侧车时不再为像素写内联 `frame_pixels_base64`；未启用时保留旧 `--record-frame-pixels=on` 内联模式及旧日志回放兼容。
- 回放工作区加载实验 JSON 后自动定位同目录侧车，严格校验文件头/记录边界/单调 `record_index`/元数据一致性，读取载荷时校验存储与原始 CRC-32 并按 codec 解码（inter 链从关键帧解析）；侧车缺失、损坏、文件名越界、记录被预算淘汰或引用元数据不匹配时，日志本身仍可加载，但帧预览显示明确错误且不伪造像素。
- 示例（录制 -> 校验 -> 回放）：

```powershell
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/frame_store_out "ES1-142-B-P4=build/render_poc/qr.png" --frame-store=on --frame-store-budget-mb=64 --frame-store-stride=2 --auto-steps=160 --screenshot=build/frame_store_out/workbench.png --hidden
uv run --extra poc python tools/poc/verify_workbench_gui.py build/frame_store_out --screenshot build/frame_store_out/workbench.png --expect-frame-store

build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/frame_store_replay "ES1-142-B-P4=build/render_poc/qr.png" --replay-log=build/frame_store_out/experiment.json --page=replay --auto-steps=1 --screenshot=build/frame_store_replay/workbench.png --hidden
uv run --extra poc python tools/poc/verify_replay_workspace.py build/frame_store_replay --screenshot build/frame_store_replay/workbench.png --expect-status loaded --expect-frame --expect-frame-store --expect-frame-source store
```

## 7. 离线确定性重仿真与算法替换分支（`fogrescue_resim`）

Manifest v4 + FGFS 侧车现在不仅可查看，还可在全新确定性同步运行时上重执行实验，用于验证可复现性或替换算法做反事实对比：

```powershell
# 1) 用足够大的侧车预算完整录制（stride=1，避免早期帧被淘汰；注意保留尾随 pending 告警）
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/resim_run/rec "ES1-142-B-P4=build/render_poc/qr.png" --frame-store=on --frame-store-budget-mb=64 --frame-store-stride=1 --sensors=on --localization=on --collisions=on --mission=config/missions/demo_fog_rescue_experimental.json --auto-steps=160 --hidden --screenshot=build/resim_run/rec/workbench.png

# 2) 同算法重执行并要求归一化事件完全匹配（退出 0 才表示匹配）
build/windows-msvc-debug/poc/resim/fogrescue_resim.exe build/resim_run/rec/experiment.json --algorithm=demo --out=build/resim_run/demo_resim.json --report=build/resim_run/demo_report.json --require-match

# 3) 替换为 C ABI 插件执行同一实验分支（不要求匹配，仅输出差异报告）
build/windows-msvc-debug/poc/resim/fogrescue_resim.exe build/resim_run/rec/experiment.json --algorithm=plugin --plugin=build/render-poc/examples/fogrescue_example_cv_road_centering.dll --out=build/resim_run/plugin_resim.json --report=build/resim_run/plugin_report.json

# 4) 模型分支（ONNX/TFLite，运行库路径按本机提供）
# --algorithm=model --model-backend=onnx|tflite --model-profile=<json> --model-path=<model> --runtime-library=<lib>
```

- 重建内容：场景 JSON、步长/seed、观察/指令延迟抖动容量/overflow、sensors、localization、collisions、target_timing（含 mode）、multirate、entity dynamics、mission rules、virtual frame transform/task pose source、`localization_pose_policy`、control handoff、`TestVehicleStub` / `ExperimentalKinematicVehicleModel` 参数与初始物理位姿（由 renderer 初始虚拟位姿逆变换恢复）。
- 输入帧：仅重放原 `accepted` frame_submit；像素从 FGFS 侧车引用（校验 record_index/元数据/CRC）或旧内联 Base64 读取，不合成像素；末尾无观测的 pending 帧后缀会被跳过并告警，且其 frame_submit 不参与基线对比。
- 对比：按 `(sim_time_ns, sequence)` 归一化比较 frame_submit/observation/debug_output/algorithm_timing/effective_command/mission_event/collision/error，剔除 generation、像素存储字段、frame_submit.delivery_time_ns、wall_duration_ns、target_deadline_missed；报告含 matched/mismatched 与前 10 条差异。
- 显式不支持：异步 worker 模式、日志丢事件、中途 parameter_change、运行中算法切换、非 accepted 帧提交、已交付帧缺像素（如 stride>1 或预算淘汰导致）、非尾随缺帧、非 `TestVehicleStub`/`ExperimentalKinematicVehicleModel` 车辆；重仿真不重新渲染拍屏/光学链路，也不保存任意时刻世界状态快照。
- 任意视角离线重渲染（需 `FOGRE_BUILD_RENDERER=ON` 构建 `fogrescue_rerender`）：

```powershell
cmake --build build/render-poc --target fogrescue_rerender
build/render-poc/src/renderer/fogrescue_rerender.exe build/resim_run/rec/experiment.json --out-dir=build/rerender_run --time-ms=100,250 --view=referee,vehicle,competition --algorithm=demo "ES1-142-B-P4=build/render_poc/qr.png"
uv run --extra poc python tools/poc/verify_rerender.py build/rerender_run --expect-view referee --expect-view vehicle --expect-view competition --expect-min-renders 6
```

该工具重放同一可重仿真实验并按请求时间选择最近快照（不晚于请求时间），从 Manifest 重建视图/显示/双视角/车辆相机/雾参数后直接渲染 PNG 与 `rerender_report.json`；使用 Virtual Ground Truth 位姿，不重放定位噪声和拍屏光学链路，所有光学/车辆参数仍未标定。

## 8. 实验性运动学测试车辆（未标定，参数必须显式）

默认车辆仍是忽略转向的 `TestVehicleStub`。为验证转向/轨迹/任务交互，可显式启用 **未标定** 自行车/阿克曼等价运动学测试模型（`ExperimentalKinematicVehicleModel`）：

```powershell
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/kinematic_run "ES1-142-B-P4=build/render_poc/qr.png" --vehicle-model=kinematic_test --wheelbase-m=0.4 --max-front-wheel-rad=0.5 --max-speed-mps=1.2 --frame-store=on --frame-store-budget-mb=32 --frame-store-stride=1 --auto-steps=120 --hidden --screenshot=build/kinematic_run/workbench.png
uv run --extra poc python tools/poc/verify_workbench_gui.py build/kinematic_run --screenshot build/kinematic_run/workbench.png --expect-frame-store --expect-vehicle-model ExperimentalKinematicVehicleModel
```

- 必填参数：`--wheelbase-m`（>0）、`--max-front-wheel-rad`（(0, π/2)）、`--max-speed-mps`（>0）；不提供默认实车参数，缺少或非法会拒绝启动。
- 可选：`--servo-to-wheel-rad` 显式舵机轴→前轮弧度映射；未提供时 `kServoShafRad` 命令按零转角处理，不猜测映射。
- 行为：`kFrontWheelRad` 限幅转向；`kYawRateRadPerS` 按 `atan(r·L/v)` 转换并限幅；速度限幅；精确圆弧积分；有效指令采样保持；非有限命令安全忽略；reset 复位。
- 标记：`vehicle_model_id=ExperimentalKinematicVehicleModel`、`calibration_status=UNCALIBRATED_EXPERIMENTAL_KINEMATIC_TEST_MODEL`、`vehicle_calibrated=false`；参数写入 Manifest `vehicle.parameters` 并可被 `fogrescue_resim` 重建。
- **它不是实车动力学预测**：不含轮胎滑移、质量/惯量、转向间隙/延迟、舵机非线性或实测标定；A11/A12 仍 BLOCKED。不要把测试轨迹当作比赛实车参数或标定结果。

## 9. 可配置双视角显示（实验性，默认关闭）

为后续确认官方双视角规则预留了可配置能力，**不宣称官方协议**：

- 核心组合：`DualViewDisplayConfig` + `compose_dual_view_image()` 在固定分辨率虚拟显示缓冲中合成主视角（车辆第一人称）与带边框的画中画副视角；默认 `enabled=false`，关闭时与原单视角逐像素等价。
- 渲染器：`RendererConfig::display.dual_view` 开启后，`kCompetitionDisplay` 用 `dual_view_camera`（未指定时回退 `referee_camera`）渲染副视角并合成；`RenderedImage.dual_view_applied` 与状态/Manifest 显式记录。定位失效帧不叠加副视角。
- 工作台 CLI：

```powershell
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/dual_view "ES1-142-B-P4=build/render_poc/qr.png" --display-layout=dual --dual-view-corner=tr --dual-view-fraction=0.30 --dual-view-margin=0.02 --dual-view-border-px=2 --auto-steps=120 --screenshot=build/dual_view/workbench.png --hidden
```

`--display-layout` 支持 `single|dual`，角位置 `tr|tl|br|bl`，`inset_fraction ∈ (0, 0.8]`，`margin_fraction ∈ [0, 0.25)`，`border_px ∈ [0, 32]`。开启后副视角属于比赛显示缓冲，拍屏相机观测会看到该画中画；在官方规则确认前，不要将开启双视角的实验结果当作合规比赛输入或官方布局。

## 10. 录制回放视频导出（浏览器 HTML 预览 + MP4）

`fogrescue_video_export`（默认构建并安装到 `bin/`，仅依赖 Core）将实验录制（`experiment.json` 或直接 `.frames.bin` 侧车，支持 FGFS v1/v2/v3 与 FRSQ 帧内/帧间链）导出为可直接浏览/分享的视频：

```powershell
build/windows-msvc-debug/poc/video_export/fogrescue_video_export.exe build/frame_store_out/experiment.json --out-dir=build/video_export_out
uv run --extra poc python tools/poc/verify_video_export.py build/video_export_out --require-mp4
start build/video_export_out/preview.html
start build/video_export_out/video.mp4
```

- 产物：
  - `preview.html`：单文件离线 HTML5 播放器（内嵌 PNG 帧 data URI，无网络依赖；播放/暂停、逐帧、滑块、循环、空格/方向键、帧时间显示；默认最多嵌入 30 帧，长录制等距抽样并在页面/摘要标注，`--html-max-frames=0` 可嵌入全部；有 MP4 时显示链接）。
  - `video.mp4`：通过外部 ffmpeg（PATH 自动查找或 `--ffmpeg=<path>`）编码的 H.264 High / yuv420p / CRF18 / faststart，可被浏览器、Windows/移动播放器及常见视频平台接受；无 ffmpeg 时给出警告并跳过 MP4（HTML 仍可用）；显式 `--ffmpeg` 缺失或失败返回非零。
  - `poster.png`（首帧）与 `video_export.json`（帧数、分辨率、fps、HTML/MP4 大小、`html_sampled`、warnings 等，仅相对文件名）。
- 选项：`--fps=<F>`（默认按 `capture_time_ns` 中位间隔推导，限制 1..120，否则 25）、`--stride=<N>`、`--title=<text>`、`--html-max-frames=<N>`、`--crf=<0..51>`、`--no-mp4`、`--ffmpeg=<path>`。
- 说明：画面为已交付观测帧（算法所见，非任意 3D 视角；任意视角用 `fogrescue_rerender` 输出 PNG 序列）；恒定帧率、无音频/传感器叠加；H.264 是有损播放副本，FGFS 侧车仍是逐比特无损权威记录；混尺寸帧拒绝导出。**离线浏览器 HTML 无需 ffmpeg 即可直接浏览；MP4 需要外部 ffmpeg（含 libx264）**。

## 11. 场景编辑工作区、ONNX 检测与回放增强（实验性）

- **ONNX 检测后处理**：`ModelProfile` schema v2 `detection`（`yolo_grid`）现同时被 `OnnxModelAlgorithm` 支持，与 `TfliteModelAlgorithm` 共用 letterbox、YOLO 网格解码、逐类 NMS 与源帧绑定 `DebugOutput`；检测 Profile 不输出分类概率（`last_classification()` 为空），非有限模型输出显式报错。仓库提供 8×8 → 2×2 网格检测夹具 `tests/models/tiny_yolo_detection.onnx`（生成脚本 `tools/poc/generate_tiny_yolo_detection_onnx.py`）与 Profile `config/models/yolo_grid_detection_onnx_tiny.example.json`，模型工作区、活动模型与 `fogrescue_resim --algorithm=model --model-backend=onnx` 均可加载检测 Profile。单输入/单输出 float32 与固定形状仍是 ONNX 后端边界。
- **场景参数编辑工作区（Scene Workspace）**：图形工作台按 `C` 或 `--page=scene` 进入。加载当前严格校验的场景，按实体选择并调整位置 x/y/z、朝向 yaw、尺寸 x/y/z 与竞技场宽高（按钮 ± 步进），切换 `visible`/`observation_visible`/`sensor_visible`/`collidable`/`virtual_collidable`；每次修改经 `SceneEditor`（`include/fogrescue/core/scene_editor.hpp`）以 `load_scene_from_json` 严格往返校验，非法修改被拒绝并保留原值。`--scene-save=<path>` 指定输出路径（不隐式覆盖源文件），保存使用临时文件 + `replace_file_safely` 原子替换；状态导出 `scene_state.json`（实体列表、选中参数、`dirty/edit_count/validation_state/last_edit/saved/save_count/save_error`）。自动模式配合 `--scene-save` 会执行确定性示例编辑（选中 `obstacle_barrel_1` 并 `position.x += 0.05`）、校验并保存，供 `tools/poc/verify_scene_workspace.py` 验证。**二期（ADR-053）**：左栏新增俯视地图面板（竞技场等比适配、0.5/1 m 网格、按 kind 着色/不可见灰暗的旋转矩形或圆形实体足迹、选中强调，点击足迹可选中实体），右栏新增 `Dup`/`Del`/`AddObs` 按钮（复制选中实体为唯一 `<id>_copy` 且 x+0.1 m；新增竞技场中心未标定示例现实障碍 `obstacle_added_N` 0.4×0.4×0.5 m；删除选中实体），`SceneEditor` 提供 `add_entity/remove_entity/duplicate_entity` 且全部经严格 JSON 往返校验；自动模式可加 `--scene-auto-ops=entities` 依次执行复制/新增/删除后再校验保存（默认旧流程不变）；`verify_scene_workspace.py` 支持 `--expect-entity-id`/`--expect-absent-entity-id`。**三期（ADR-055）**：`SceneEditor` 提供有界（128）undo/redo 历史（值语义快照、新编辑清空 redo、save/validate 不入历史、reset 清栈），`SceneWorkspace` 提供 `undo/redo/move_selected_to` 并导出 `undo_depth/redo_depth`；Scene 页地图支持滚轮缩放（光锚定、0.5–8×）、右键/中键平移、左键拖拽实体实时预览并在释放时提交一次编辑（移动阈值 3 px，失焦取消）、scissor 裁剪；右栏新增 `Undo`/`Redo` 按钮并支持 `Ctrl+Z`/`Ctrl+Y`；`--scene-auto-ops=entities` 在删除后追加 undo+redo 往返，`verify_scene_workspace.py` 支持 `--expect-undo-depth/--expect-redo-depth`。**反射率与布局诊断（ADR-056）**：实体支持可选 `"range_reflectivity"`（有限且 ∈ [0,1]，默认 1.0；`SensorSuite` 返回概率 `reflectivity * exp(-extinction·range)`，0 确定性不返回，1 保持旧随机序列），Scene 页新增 `range_reflectivity` ±0.1 行；`SceneEditor::layout_warnings()` 在状态导出 `layout_warning_count/layout_warnings` 中给出 `out_of_arena`/`physical_overlap` 非阻塞提示，Scene 页显示黄色首条警告，`verify_scene_workspace.py` 支持 `--expect-layout-warning-count`。编辑为离线修改，修改在下次场景加载/运行时生效，不修改当前运行中的世界会话；不提供路径/拓扑编辑、拖拽旋转缩放或实体类型选择器。
- **回放工作区增强**：离线回放支持倍速（`--replay-rate=<F>`，0.25–8，交互 `[` `]`）、按带录制像素的 observation 帧步进（`Frame<`/`Frame>` 按钮或 `,` `.`）、事件类型过滤与大小写不敏感搜索（`--replay-filter-kind=<kind>`、`--replay-search=<text>`，交互 `F`/按钮循环类型、`Match<`/`Match>` 在匹配事件间步进）。`replay_state.json` 导出 `playback_rate/event_kind_filter/event_search/matching_event_count/event_kinds/recorded_frame_events/frame_step_index`。仍为离线证据检查，不改变仿真世界。
- **实体-实体重叠事件与实体避让行为（ADR-049）**：`CollisionConfig.detect_entity_pairs`（CLI `--entity-collisions=on|off`）启用同层可碰撞实体对沿触发重叠事件（2D 定向盒 SAT / 圆柱圆-盒、垂直跨度重叠、至少一方偏离静态放置）；物理对产生 `kPhysical`，虚拟对产生 `kVirtualTask`；Runtime 暴露 `entity_pair_collision_events()/count()` 与回调，Workbench 记录 `entity_pair_collision` 事件、遥测/状态计数并写入 Manifest `collisions.entity_pairs_enabled`，`fogrescue_resim` 重建并对比。`EntityBehaviorSpec.behavior = "avoid_entities"` 支持 `avoid_distance_m/avoid_entity_ids`（配合 `resume_delay_s`），示例 `config/behaviors/exp_crossing_avoidance.json`。均为未标定实验语义，无物理碰撞响应。
- **龙芯 2K0300/2K0301 目标芯片参考画像（ADR-051）**：`core/target_chip` 提供公开厂商资料整理的 `loongson_2k0300`/`loongson_2k0301` 静态画像（LA264 单核最高 1GHz、L1 32KiB×2、L2 512KiB、DDR4-1600、2K0301 合封 512MiB RAM、PWM4/TIMER3/ADC8×12bit/USB2.0×2/LCD1/GMAC2/CAN-FD4/SPI4/I²C4/UART10/GPIO106、无 NPU/GPU/MIPI-CSI，含来源/证据状态/非周期精确标记）、`check_chip_resources` 资源与能力检查、`scale_target_service_time` 单核频率缩放。`TargetTimingConfig` 新增 `target_chip/effective_frequency_hz/reference_frequency_hz`（CLI `--target-chip`、`--target-chip-freq-hz`、`--target-service-reference-hz`），调度器按 `ceil(service*ref/eff)` 缩放默认/分任务服务时间；Workbench 遥测与状态导出目标芯片频率，Manifest `target_timing` 记录字段与 `chip_profile` 摘要，`fogrescue_resim` 重建。仅频率缩放与约束检查，不是微架构周期仿真；不包含板卡级驱动/HIL 协议。
- **场外定位融合实验模型（ADR-050）**：`LocalizationFusion`（`include/fogrescue/core/localization_fusion.hpp`）消费延迟定位样本、编码器平均速度与 IMU 偏航角速度，用单轮车运动学航位推算并在有效定位到达时对 `source_time_ns` 处的历史融合位姿做互补增益创新校正（有界历史插值、偏航最短角包裹、`max_extrapolation_ns` 超时标记无效、无效定位忽略）；不读真值、不回写世界状态、不进入算法观测 bundle。Runtime 配置 `localization_fusion`（`--localization-fusion=on|off`，自动启用定位输入），访问器 `latest_fused_localization()`；Workbench 状态导出 `fused_localization`；Manifest `run_config.localization.fusion` 由 `fogrescue_resim` 重建。增益/超时/历史容量均为未标定工程假设。
- **随机过程与传感器故障/共享源扰动（ADR-048）**：`PeriodicTerm`（确定性正弦周期项，幅值/频率/相位）、`RandomWalkProcess`（`q*sqrt(dt)*xi`，零 q 恒等不消耗随机数）、`BurstFaultModel`（`enter_probability` + 故障持续 `fault_duration_ns` + 恢复冷却 `recovery_delay_ns` 的 Healthy/Fault/Recovering 状态机）；`SensorSuiteConfig.shared_disturbance`（8 通道 `SensorDisturbanceChannel` 顺序、对称半正定协方差、固定周期采样保持；零/非 PSD/非 8×8 配置拒绝）与 `imu/encoder/range` 的 `burst_fault`；`LocalizationConfig` 的随机游走 q、`periodic_error` 与 `burst_fault`。新字段已写入 Manifest v4 `run_config.sensors/localization` 并由 `fogrescue_resim` 重建；全部为未标定工程假设。
- **任务跨线规则与 IMU 误差模型（ADR-052）**：`MissionRuleType::kCrossLine` 对应任务 JSON `"type": "cross_line"`，必须提供 `"line_start_m": [x, y]` 与 `"line_end_m": [x, y]`（世界 XY 米、非退化线段）；按相邻有效位姿移动线段与规则线段相交（含端点）且侧别变化触发，无方向、首次位姿仅锚定、线上点保持原侧别、线段外不触发，支持 `repeat`/`event_label`/`on_recovery`（默认 `suppress`，`trigger` 仅在失联前后重构线段确实穿越时触发）；Manifest 与 `fogrescue_resim` 同步重建。`ImuSensorConfig` 新增 `accel_scale_error`/`gyro_scale_error`（无量纲，`measured = ideal*(1+scale_error)+bias+disturbance+noise`，必须 > -1）与 `accel_bias_forward_mps2`/`accel_bias_left_mps2`/`accel_bias_up_mps2` 固定偏置（默认 0 保持旧行为），Manifest 记录并由 `fogrescue_resim` 重建。均为未标定实验语义。

## 12. 验证脚本与已知限制

```powershell
uv run --extra poc python tools/poc/verify_workbench_gui.py build/dual_view --screenshot build/dual_view/workbench.png --expect-dual-view --expect-dual-view-corner tr
uv run python tools/check_docs.py
uv run python tools/lint_cpp.py
```

已知限制（保持显式，不得隐式抹平）：

- A11 真实车辆闭环与 A12 实车/光学/传感器标定 **BLOCKED**；`TestVehicleStub`、`ExperimentalKinematicVehicleModel` 与全部实验参数均未标定，运动学测试模型不可作为实车预测。
- 双视角布局/协议、官方判罚位姿、场景几何与任务规则尚未确认；当前仅为可配置实验契约。
- 动态行人支持脚本路径与三类实验行为（dwell_patrol / yield_to_vehicle / avoid_entities），不含完整行为机、意图规划、信号灯规则或实体-实体物理碰撞响应；yield/avoid 距离为参考点平面距离；`avoid_entities` 仅针对显式 `avoid_entity_ids` 目标做离散步暂停，不包含相互避让协商或路径重规划；实体-实体重叠事件（`CollisionConfig::detect_entity_pairs`、CLI `--entity-collisions=on|off`）仅记录客观事件，无推挤/阻挡动力学响应或官方判罚。
- C ABI v1/v2/v3 仍为实验性草案；无场外定位传输、长度化字符串、沙箱隔离或插件崩溃隔离，跨编译器/CRT ABI 需自行保证；多速率任务对重写 `accepts_task_kind()` 的进程内 C++ 算法与声明任务位的 ABI v3 插件开放，v1/v2 插件保持 observation-only。
- 模型推理需要外部 ONNX Runtime / LiteRT 运行库；FGFS 帧存储是逐帧 FRSQ 帧内/帧间无损压缩（16×16 块 SKIP/整数运动补偿/残差，高熵或 padding stride 帧回退 raw）的有界侧车（支持 `frame_stride` 抽帧与预算淘汰），不是完整 H.264/H.265 视频编码（无亚像素/变换量化/CABAC/B 帧/去块）；链式 P 帧随机访问需自关键帧解码；录制写入仍同步逐帧 flush，异步写队列/分段文件与事务替换尚未实现。
- 重仿真仅支持确定性同步运行与录制帧输入；不支持异步/中途参数变更/中途切换算法/丢事件/缺像素日志；输出日志默认不录制像素，若要再次重仿真需先开启帧侧车/内联录制。
- 离线重渲染工具 `fogrescue_rerender`（`FOGRE_BUILD_RENDERER=ON` 时构建）可基于确定性重仿真 + 录制输入帧，按请求时间（零阶保持最近快照）以 developer/referee/competition/vehicle 任意视角输出 PNG；它使用 Virtual Ground Truth 位姿与权威实体状态，不重放定位噪声/丢包、拍屏曝光/滚动快门/畸变或录制时显示刷新时序，`competition` 输出是直接渲染的虚拟显示画面而非拍屏观测帧；需要外部 QR 纹理，不包含在默认 core-only 包中；详见 ADR-040 与 `verify_rerender.py`。
- 仍不支持任意时刻世界状态快照重建/分支状态保存、非确定性/异步日志重渲染、路网拓扑/拖拽旋转缩放编辑或完整 H.264/H.265 级视频编码；Scene Workspace 提供离线参数修改、实体增删复制、有界撤销/重做、严格校验保存、俯视地图缩放/平移/拖拽移动与非阻塞布局诊断（修改在下次场景加载/运行生效，不私下修改运行中的世界会话；源场景文件不被隐式覆盖；布局诊断仅提示越界/物理障碍重叠，不阻止保存也不检查虚拟层重叠或路网拓扑，示例障碍尺寸未标定；拖拽手势未做自动化鼠标注入）；ONNX 检测仅支持单头 `yolo_grid` 输出与单输入/单输出 float32 固定形状模型，不支持分割任务/多输出检测或 ONNX Runtime GPU 后端；回放倍速/过滤/帧步进仅用于离线日志检查；随机游走/周期项/突发丢失/共享源设备扰动与逐实体距离反射率（单标量返回概率近似，不含入射角/材质频率响应/多径）均为未标定实验模型，共享源协方差矩阵按通道单位（m/s²、rad/s、m/s、m、rad）表达，不包含实测传感器安装/温度/老化模型，也不覆盖全部经验回放/突发异常状态机；场外定位融合为未标定互补增益延迟校正 + 编码器/IMU 航位推算实验模型，不含协方差传播/EKF、官方场外定位通信协议或实测标定，仅经 Runtime 访问器与 Workbench 状态导出，不替换虚拟任务/显示所用的原始定位样本也不暴露给车载算法；龙芯 2K0300/2K0301 目标芯片画像为公开厂商资料整理的静态参考（标注来源与非周期精确，正式规则/板卡以官方最新原文为准），仅提供资源/能力检查与单核频率线性缩放，不含微架构周期/缓存/带宽/温控调频建模、板卡级引脚复用/驱动或数字/光学 HIL 协议；`fogrescue_video_export` 的 HTML 预览为未压缩 PNG 数据 URI（约 1.55 MB/帧，默认抽样 30 帧），MP4 导出依赖外部 ffmpeg（含 libx264），否则仅能生成 HTML；导出为恒定帧率观测帧视频，无音频/调试叠加，混尺寸侧车需拆分。
- 目标时序执行服务的任务权重（Observation 1 / Decision 1 / Control 2）与 Emergency 粘性队列上限（64）是内部实验常数，未通过 CLI/Manifest 暴露；result-latency 模式仍保留 legacy 单 latest-wins 结果队列；Invalid Display 下虚拟任务/虚拟碰撞判定被抑制、任务引擎该步不推进（物理碰撞继续），官方定位失效规则未确认。详见 ADR-044。
- 跨线规则仅记录客观实验事件，基于离散采样参考点位姿（不建模车辆宽度/压线/方向/官方停止线协议，采样间多次往返可能只按相邻采样线段判定）；`on_recovery: "trigger"` 的失联区间轨迹为线性重构假设。IMU 比例误差为全局单轴标量、加速度计偏置为固定偏置，不含三轴非正交/温度漂移/实测标定。
- 虚拟实体 `yield_to_vehicle` 使用虚拟任务位姿、物理实体使用物理真值（双域位姿契约）；定位缺失窗口按 Hold Last/Initial Pose/Invalid Display 策略处理，不隐式回退当前真值（仅显式 `ground_truth_fallback` 调试策略），详见 ADR-044。
- 图形工作台仅面向 PC 开发环境；LoongArch 只运行比赛算法核心，不运行整个工作台。
