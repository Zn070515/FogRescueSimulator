# 05 · 算法、模型与硬件接口

## 接入原则

真实比赛核心代码不依赖渲染库与工作台。以平台抽象区分 PC 仿真与真实 Linux HAL。项目沿用 C 句柄式代码约定（句柄封装、`param`/`runtime` 分离、单步推进、状态显式保存、统一错误码与 Doxygen 注释）；仿真内部可使用 C++，对外边界采用稳定 C ABI 或静态链接，后续可扩展 IPC/HIL。图像与状态数据不得以 UI 截图或 JSON/Base64 作为默认高频路径。

## 指令契约（待冻结）

现有需求记录中，转向指令存在“速度+角速度”“前轮转角”“舵角”等不同表述，三者不可默认等价。在指令语义正式冻结前，使用带类型标签的 `ControlCommandDraft`：

```text
ControlCommandDraft {
  speed_mps,
  steering_kind,
  steering_value,
  issued_time_ns,
  sequence
}
```

候选 `steering_kind`：`FRONT_WHEEL_RAD` / `YAW_RATE_RAD_S` / `SERVO_SHAFT_RAD`。不同类型不可隐式转换；零速、倒车与限位行为待定。适配器应拒绝未知或不支持的类型；测试只使用明确的实验类型。最终单位、正方向、更新频率、命令有效期、急停与错误码需共同冻结。

## 接口草案（非冻结 ABI）

当前已实现算法 C ABI v1、进程内适配器 `CAlgorithmAdapter`（ADR-006）以及跨平台动态库加载/暂停期热重载 `DynamicAlgorithm`（ADR-007，插件入口 `fogre_algorithm_get_ops_v1`）。以下为面向完整运行时的接口概念草案：

- **`Frame`**：schema/ABI 版本、`frame_id`、`session_id`/generation、width/height/stride、像素格式、只读缓冲、capture/delivery 时间戳与观测来源；缓冲在调用期间有效，需要保留时应显式复制或 retain/release。
- **`ObservationBundle`**：可选 frame/传感器采样，各自具有独立采样时间与有效性标记，不保证同时到达；禁止携带真值位置、完整地图拓扑、任务答案或隐藏标签。
- **`AlgorithmLifecycle`**：`init()`、`step(observation, sim_time)`、`reset`、`shutdown`；返回状态、命令与调试输出。`init` 不接收场景定义或任何世界真值，算法专属配置（模型路径、阈值等）由实现自身持有；算法上下文独立，异常不得跨 ABI 传播，不得跨边界传递 STL 对象或依赖未约定的内存分配器。
- **`DebugOutput`**：`source_frame_id`、文字、ROI、轮廓、图像、检测框/置信度、分割掩码、数值曲线；与原始观测隔离，并引用产生时刻及对应帧。
- **`Runtime`**：有界输入、取消/重置、失败状态与超时策略。进程内动态库调用失败可能影响宿主，后续应逐步支持独立 worker 进程。当前 `SimulationRuntime` 支持确定性同步模式与后台 worker 异步模式（latest-wins 单槽 pending、暂停/重置代际隔离、PC wall-clock 耗时记录，见 ADR-010）；硬超时/抢占与 target timing 队列待后续完善。热重载流程为：暂停 → 等待执行完成 → 销毁旧状态 → 载入新版本；失败时保留安全状态。

## 真实模型直接导入

系统必须支持在不编写算法插件的情况下，加载至少一种实际模型文件，对实际渲染/拍屏观测执行真实计算并展示结果。模型推理与传统视觉、二维码、分类、路径规划均是平等的算法模块；内置通用推理适配层，不将 YOLO 作为中心。后端候选为 ONNX Runtime CPU 与 NCNN（`.param`+`.bin`，含适用 INT8），首个 PoC 由可用性决定，不承诺任意模型都能自动运行。CUDA 为可选能力，不强制安装。

首版已实现 `OnnxModel`（`core/onnx_model`）：动态加载 ONNX Runtime C API，支持单输入/单输出 float32 固定形状模型文件并执行真实推理，坏文件/坏库/尺寸不匹配显式报错（见 ADR-008）。`ModelProfile` JSON schema v1（含 layout/color_order/resize/normalize/labels/confidence_threshold 严格校验）、图像预处理与分类推理适配 `OnnxModelAlgorithm`（帧绑定 DebugOutput）已实现，见 ADR-009 与 `config/models/`。另新增 `TfliteModel`（`core/litert_model`）：动态加载 LiteRT C API，对任意合法 TFLite 模型文件不因输入输出数量、形状（含动态维度）、数据类型或量化种类而拒绝导入；暴露完整多输入/多输出张量元数据，支持 `resize_input` 动态形状解析与多 IO 原始字节推理；无法直接原始字节执行或运行库不支持的模型仍可导入，通过 `ready()` / `readiness_error()` 与运行期错误显式报告（见 ADR-011、ADR-012）。`ModelProfile` schema v2 新增 letterbox 与 `yolo_grid` 检测任务（anchors、阈值、逐类 NMS），`TfliteModelAlgorithm` 完成 Profile 校验、int8/uint8/float32 预处理量化、真实推理、输出反量化、分类/检测 `DebugOutput` 与错误反馈（见 ADR-014 与 `config/models/`）。

`ModelProfile` 描述后端、路径、输入输出节点、tensor shape/layout、颜色顺序、归一化、resize/letterbox、任务与后处理、类别表、置信度/NMS、线程及设备。未配置后处理时，只展示真实 tensor 信息，不伪造检测框。导入错误、shape 不符、算子不支持、后端缺失均应可诊断，禁止静默回退为假推理。模型实际输出映射回原图坐标时，叠加必须引用对应 `frame_id`，并提示结果过期。模型文件仅作为推理输入，不集成训练、转换、量化生产或数据集功能。

## 时序与 HIL

- **PC native**：记录实际耗时。
- **target timing**：真实计算结果按实验目标时间交付，体现串行服务容量与 latest-wins 队列；若宿主计算能力不足，不得提前交付；确定性模式可阻塞墙钟而不泄露未来世界信息，实时模式记录 miss。应分别显示 PC 耗时与模拟目标耗时，不得宣称仿真了真实龙芯微架构。
- **digital HIL**：PC world → 板卡观测 → 实际算法 → PC 命令。
- **optical HIL**：模拟器画面经真实屏幕与摄像头输入板卡。

以上 HIL 形态为开发测试手段，不代表正式规则允许数字直传。HIL 协议需版本化、边界检查、超时与时钟同步；未取得官方协议时不实现伪兼容。HAL SIL 后续接入虚拟 PWM、编码器、IMU 等，当前先实现 Command SIL。
