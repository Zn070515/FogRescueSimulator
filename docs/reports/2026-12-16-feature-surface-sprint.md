# 2026-12-16 文档功能面补齐冲刺验证报告（ONNX 检测 / 场景参数编辑 / 回放增强）

关联：[ADR-047](../adr/047-feature-surface-sprint.md)、[ADR-014](../adr/014-model-profile-v2-detection-tflite-algorithm.md)、[ADR-031](../adr/031-experiment-manifest-v2-and-replay-workspace.md)

## 1. 完成内容

| 编号 | 状态 | 实现与测试证据 |
|---|---|---|
| F1 ONNX 检测后处理 | PASS | `OnnxModelAlgorithm` 支持 schema v2 `yolo_grid` detection（复用 `decode_yolo_grid_detections`/letterbox/NMS/非有限值拒绝），新增 `output_shape()`；移除模型工作区/活动模型/`fogrescue_resim` 的 ONNX 仅分类限制；新增无依赖夹具生成脚本 `tools/poc/generate_tiny_yolo_detection_onnx.py`、`tests/models/tiny_yolo_detection.onnx`、`config/models/yolo_grid_detection_onnx_tiny.example.json`；`core.onnx_model_algorithm` 在真实 ONNX Runtime 下验证红/蓝帧检测标签、框坐标、BGR、阈值抑制、空帧、reset 与 Profile/模型不匹配拒绝；GUI 模型工作区真实推理状态 ready、`task=detection`、输出张量 `[1, 2, 2, 7]` |
| F2 场景参数编辑工作区 | PASS | 新增 `core/scene_editor`（严格加载、位置/朝向/尺寸/标签/可见性/传感器可见性/物理与虚拟碰撞/竞技场编辑、往返校验失败保留原值、`reset`、原子保存且不覆盖源文件）与 `workbench_ui/scene_workspace`（状态机、`state_json`）；工作台新增 Scene 页（`--page=scene` / `C`、实体列表点击/Prev/Next、± 步进、标志开关、Reset/Validate/Save/Reload）与 `--scene-save`；`core.scene_editor`（188 项检查）与 `core.workbench_logic` 新增场景工作区测试；`verify_scene_workspace.py` 对截图、`scene_state.json`、保存场景 JSON 一致性校验 PASS |
| F3 回放工作区增强 | PASS | `ReplayWorkspace` 新增倍速 `[0.25, 8]`（非法值拒绝、`advance_playback` 缩放）、录制帧步进（`step_frame`、`recorded_frame_events`/`frame_step_index`）、事件类型过滤/大小写不敏感搜索（`set_event_filter`/`step_matching_event`/`cycle_event_kind_filter`、`event_kinds`/`matching_event_count`）；CLI `--replay-rate`/`--replay-filter-kind`/`--replay-search`；回放页新按钮与 `[` `]` `,` `.` `F` 键；`core.workbench_logic` 与 `verify_replay_workspace.py --expect-playback-rate 2.5 --expect-filter-kind observation` PASS |
| 文档与配置 | PASS | README、`docs/DEVELOPER_PREVIEW.md`、ADR-047、`docs/README.md`、`docs/adr/README.md` 更新；新增示例 Profile 通过 `core.config_pack` 严格加载；基线 `docs/01–09` 与 `MANIFEST.json` 未改动 |

## 2. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug 全量构建 + CTest | PASS | 50/50 passed（含 `core.onnx_model_algorithm` 真实 ORT 0.18s、`core.scene_editor`、`core.workbench_logic`） |
| Windows MSVC Release 全量构建 + CTest | PASS | 50/50 passed |
| 图形工作台构建（`build/render-poc`） | PASS | `fogrescue_workbench_gui` 编译链接成功 |
| GUI ONNX 检测模型工作区自动模式 | PASS | `build/feature_model_out/model_state.json`：`status=ready`、`task=detection`、`texts=["model=tiny_yolo_detection_onnx task=detection detections=2 grid=2x2"]`、`verify_model_workspace.py --expect-task detection` PASS |
| GUI Scene Workspace 自动模式 | PASS | 编辑 `obstacle_barrel_1` `x=2.35→2.4`、`validation_state=valid`、`saved=true`、保存 JSON 严格可加载；`verify_scene_workspace.py` 29 项 PASS |
| GUI Replay Workspace 自动模式（新选项） | PASS | `playback_rate=2.5`、`event_kind_filter=observation`、`matching_event_count=7`、`recorded_frame_events=7`；`verify_replay_workspace.py` PASS |
| C++ 安全 lint / clang-format | PASS | `tools/lint_cpp.py`（182 文件，3 reviewed c-alloc） |
| 文档 / 基线 / 审阅规则门禁 | PASS | `check_docs.py`、`verify_baseline.py`（15/15）、`check_review_rules.py` 与规则自测见下方复现命令 |
| WSL Sanitizer / TSan / Release+UBSan / gcov 覆盖率 / clang-tidy / LoongArch 交叉 | NOT RUN | 本轮未执行，由 CI 复验 |
| A11 实车闭环 / A12 真实性标定 | BLOCKED | 未标定状态不变 |

## 3. 复现命令（仓库根目录）

```powershell
cmake --build --preset windows-msvc-debug
ctest --preset windows-msvc-debug --output-on-failure
cmake --build build/render-poc --target fogrescue_workbench_gui

$GUI = "build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe"
& $GUI config/scenes/demo_fog_rescue.json build/feature_model_out "ES1-142-B-P4=build/render_poc/qr.png" --page=model --model-backend=onnx --model-profile=config/models/yolo_grid_detection_onnx_tiny.example.json --model-path=tests/models/tiny_yolo_detection.onnx --ort-library="<path-to-onnxruntime.dll>" --auto-steps=160 --screenshot=build/feature_model_out/workbench.png --hidden
uv run --extra poc python tools/poc/verify_model_workspace.py build/feature_model_out --screenshot build/feature_model_out/workbench.png --expect-status ready --expect-backend onnx --expect-task detection

& $GUI config/scenes/demo_fog_rescue.json build/feature_scene_out "ES1-142-B-P4=build/render_poc/qr.png" --page=scene --scene-save=build/feature_scene_saved.json --auto-steps=40 --screenshot=build/feature_scene_out/workbench.png --hidden
uv run --extra poc python tools/poc/verify_scene_workspace.py build/feature_scene_out --screenshot build/feature_scene_out/workbench.png --expect-status loaded --expect-dirty --expect-saved --expect-entity-count 7 --expect-save-count 1 --expect-selected-id obstacle_barrel_1 --saved-scene build/feature_scene_saved.json

& $GUI config/scenes/demo_fog_rescue.json build/feature_replay_out "ES1-142-B-P4=build/render_poc/qr.png" --page=replay --replay-log=build/inter_gui_out/experiment.json --replay-rate=2.5 --replay-filter-kind=observation --replay-search=frame_id --auto-steps=1 --screenshot=build/feature_replay_out/workbench.png --hidden
uv run --extra poc python tools/poc/verify_replay_workspace.py build/feature_replay_out --screenshot build/feature_replay_out/workbench.png --expect-status loaded --expect-frame --expect-frame-store --expect-frame-source store --expect-playback-rate 2.5 --expect-filter-kind observation --expect-min-matching-events 1 --expect-recorded-frames 7

uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
uv run --no-sync python tools/review/check_review_rules.py
uv run --no-sync python tools/review/test_check_review_rules.py -v
```

## 4. 已知限制

- ONNX 检测仅支持单输入/单输出 float32 固定形状模型与单头 `yolo_grid` 输出；示例夹具（8×8 → 2×2）仅验证预处理/解码/NMS/UI 链路，不代表真实检测精度。
- Scene Workspace 为首期离线参数编辑：修改不热更新到正在运行的会话，下次场景加载/运行生效；不提供可视化地图/实体几何拖拽、增删实体或拓扑编辑；源场景文件不被隐式覆盖。
- 回放倍速/过滤/录制帧步进仅用于离线日志检查；`event_search` 当前仅由 CLI 配置（GUI 按钮循环事件类型过滤）。
- 既有未完成项（完整行人行为机/实体-实体物理碰撞、标定、H.264/H.265 完整编码、异步/非确定性任意时刻重建、官方协议/HIL、A11/A12）保持原状态。
