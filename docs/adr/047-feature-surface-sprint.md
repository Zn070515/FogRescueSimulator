# ADR-047: 文档功能面补齐冲刺（ONNX 检测、场景参数编辑、回放增强）

- **日期**：2026-12-16
- **状态**：Accepted（扩展 [ADR-014](014-model-profile-v2-detection-tflite-algorithm.md)、[ADR-019](019-model-workspace.md)、[ADR-031](031-experiment-manifest-v2-and-replay-workspace.md)、[ADR-046](046-experiment-integrity-sprint.md)）
- **关联**：`docs/01_SCOPE.md`（R05 真实模型导入/推理）、`docs/05_INTEGRATION.md`（ModelProfile 与模型推理）、`docs/06_WORKBENCH.md`（场景编辑首期与回放）、`docs/DEVELOPER_PREVIEW.md`

## 背景

按文档梳理功能面后发现三处「文档已描述、实现未覆盖」的非阻塞缺口：

1. `ModelProfile` schema v2 的 `yolo_grid` 检测后处理只接入 `TfliteModelAlgorithm`；`OnnxModelAlgorithm`、模型工作区、活动模型与 `fogrescue_resim --algorithm=model` 明确拒绝检测 Profile（"ONNX backend supports classification only"），违背「模型/后端平等对待、YOLO 只是可替换算法」的约定。
2. `docs/06_WORKBENCH.md` 要求「场景编辑：数据文件为权威来源，首期支持加载与参数修改，后续支持可视化地图/实体编辑；编辑后需校验一致性」，但工作台没有场景查看/参数修改入口，SceneDefinition 也没有序列化/编辑模块。
3. `ADR-031` 记录 Replay Workspace 尚不支持可变倍速、录制帧逐帧步进与事件过滤/搜索，长实验定位事件效率低。

三项均不需要官方规则、实测标定或车辆参数，可在显式实验/未标定边界内完成，不触碰 A11/A12 的 BLOCKED 状态。

## 决策

### 1. ONNX 检测后处理与模型后端对齐
- `OnnxModelAlgorithm` 支持 `ModelTask::kClassification` 与 `ModelTask::kDetection`：检测 Profile 校验模型输出为 `[1, grid_h, grid_w, anchors * (5 + labels)]`，复用 `decode_yolo_grid_detections`（letterbox 变换、YOLO 网格解码、逐类 NMS、阈值/最大检测数/最小框/非法框过滤）与 `compute_letterbox_transform`/`preprocess_frame`，与 `TfliteModelAlgorithm` 语义一致。
- 新增 `OnnxModelAlgorithm::output_shape()` 暴露真实模型输出形状（模型工作区 tensor 元数据使用）；检测输出非有限值显式报错；检测 Profile 不伪造分类概率（`last_classification()` 为空）。
- 移除 `model_workspace.cpp`、`workbench_session.cpp`（活动模型）与 `poc/resim/main.cpp` 的「ONNX 仅分类」限制；模型工作区检测结果经既有 `DebugOutput` 检测框/状态 JSON 展示，`fogrescue_resim --algorithm=model --model-backend=onnx` 可直接使用检测 Profile。
- 新增无第三方依赖的 ONNX 夹具生成脚本 `tools/poc/generate_tiny_yolo_detection_onnx.py`（手写 protobuf：ReduceMean → MatMul → Add → Reshape，8×8 NCHW 输入 → 2×2×7 网格输出；红/蓝纯色帧分别驱动红/蓝类别真实输出）与夹具 `tests/models/tiny_yolo_detection.onnx`、示例 Profile `config/models/yolo_grid_detection_onnx_tiny.example.json`。
- 边界不变：ONNX 后端仍为单输入/单输出 float32 固定形状，不含分割/多输出检测/GPU 后端。

### 2. 场景参数编辑工作区（首期：离线加载与参数修改）
- 新增核心模块 `core/scene_editor`（`SceneEditor`、`scene_to_json`）：从严格 JSON/文件加载 `SceneDefinition`，提供实体位置/朝向/尺寸/标签/可见性/传感器可见性/物理与虚拟碰撞标志与竞技场尺寸修改 API；每次修改先序列化再交给 `load_scene_from_json` 严格往返校验（沿用既有层归属、物理碰撞限物理层、QR 非空标签、正尺寸、有限数等一致性规则），通过才提交并计数，失败保留原文档并返回字段上下文错误；`reset()` 恢复原始场景；`save_to_file()` 校验后写临时文件并用 `replace_file_safely` 原子替换，拒绝目录目标且失败清理临时文件，不修改源文件。
- 新增工作区逻辑 `src/workbench_ui/scene_workspace.{hpp,cpp}`（`SceneWorkspace`）：封装编辑器状态机（未配置/已加载/错误、选中实体、脏标记/编辑计数、校验状态、保存状态/错误、`state_json()` 导出完整实体与选中参数），无 GL 可在 `core.workbench_logic` 中测试。
- 图形工作台新增 Scene 页（`--page=scene` 或交互按 `C` 切换）：实体列表点击/Prev/Next 选择，位置/朝向/尺寸与竞技场按钮 ± 编辑，可见性/碰撞标志开关，Reset/Validate/Save/Reload 按钮；`--scene-save=<path>` 配置保存目标。自动模式配合 `--scene-save` 执行确定性示例编辑（选中 `obstacle_barrel_1`，`position.x += 0.05`）、严格校验并保存，输出 `scene_state.json` 与截图；新增 `tools/poc/verify_scene_workspace.py` 校验状态与保存 JSON 一致性。
- 生效边界：编辑为离线参数修改，修改在下次场景加载/运行生效，不修改当前运行中的世界会话（世界状态唯一权威、场景结构变更需明确生效边界）；暂不提供可视化地图/实体几何拖拽编辑。

### 3. 回放工作区增强（倍速/录制帧步进/事件过滤搜索）
- `ReplayWorkspace` 新增：`set_playback_rate(rate)`（有限且 ∈ [0.25, 8]，否则 `std::invalid_argument`）与 `Config.playback_rate`，`advance_playback` 按倍率缩放且避免溢出；`step_frame(direction)` 在带录制像素标记/帧存储引用的 observation 事件间前后跳转，状态记录 `recorded_frame_events` 与 1-based `frame_step_index`；`set_event_filter(kind, search)` / `cycle_event_kind_filter()` / `step_matching_event(direction)`，按事件类型精确过滤并对 kind/payload 做 ASCII 大小写不敏感子串搜索，记录 `event_kinds` 与 `matching_event_count`；`reload()` 保留倍速/过滤配置。
- 工作台 CLI 新增 `--replay-rate=<F>`、`--replay-filter-kind=<KIND>`、`--replay-search=<TEXT>`；回放页新增 Spd-/Spd+、Frame</Frame>、Match</Match>、Kind 循环按钮与 `[` `]`（倍速）、`,` `.`（录制帧步进）、`F`（类型过滤循环）快捷键；`replay_state.json` 导出上述全部字段。
- `tools/poc/verify_replay_workspace.py` 增加倍速、过滤类型、匹配数与录制帧数断言。

## 验证

- Windows MSVC Debug（warnings-as-errors）/ 全量构建 + CTest：50/50 PASS（含新增 `core.scene_editor`，扩充 `core.onnx_model_algorithm` 真实 ONNX Runtime 检测推理与 `core.workbench_logic` 回放/场景工作区测试）；Windows MSVC Release 全量构建 + CTest 50/50 PASS。
- 图形工作台（`build/render-poc`，`fogrescue_workbench_gui`）构建 PASS；真实自动模式冒烟与校验脚本：
  - ONNX 检测模型工作区：`verify_model_workspace.py --expect-status ready --expect-backend onnx --expect-task detection` PASS（真实 ORT 推理、tensor 输出形状 `[1, 2, 2, 7]`、检测结果经 `DebugOutput` 展示）；
  - Scene Workspace：`verify_scene_workspace.py --expect-status loaded --expect-dirty --expect-saved ...` PASS（截图、`scene_state.json`、保存 JSON 与状态一致且严格可加载）；
  - Replay Workspace：`verify_replay_workspace.py --expect-playback-rate 2.5 --expect-filter-kind observation ...` PASS。
- `uv run python tools/lint_cpp.py`：PASS（182 文件，3 reviewed c-alloc，clang-format 通过）。
- `uv run python tools/check_docs.py`、`uv run python tools/verify_baseline.py`、`uv run --no-sync python tools/review/check_review_rules.py`：见验证报告。
- WSL/Linux Sanitizer、TSan、Release+UBSan、gcov 覆盖率、clang-tidy、LoongArch 交叉构建：本轮未运行（NOT RUN），由 CI 复验。

## 后果与已知限制

- ONNX 检测只支持 `ModelProfile` schema v2 的单头 `yolo_grid` 输出；示例夹具与 Profile 仅用于测试预处理/解码/UI 链路，阈值与类别不代表真实模型精度或比赛规则。
- Scene Workspace 首期仅做离线参数修改与保存，修改不热更新到正在运行的会话；源场景文件不被隐式覆盖；不提供地图拖拽、实体增删或拓扑编辑。
- 回放倍速/过滤/步进仅作用于离线日志检查，不改变世界状态或录制数据。
- A11 实车闭环与 A12 真实性标定继续保持 BLOCKED；未新增任何官方规则/协议假设。
