# 05 · 算法、模型与硬件接口

## 接入原则
真实比赛核心代码不依赖渲染库与工作台。以平台抽象区分 PC 仿真和真实 Linux HAL。团队已有 C 句柄约定（详见内部编码规范，不随公开仓库分发）；仿真内部可用 C++，边界采用稳定 C ABI 或静态链接，后续 IPC/HIL。图像和状态不得用 UI 截图或 JSON/Base64 作为默认高频路径。

## 指令契约未冻结
会议文档“速度+角速度”，vehicle_runtime 的 target_steer_angle 是前轮角，聊天称“舵角”。在与队内运控/软件负责人确认前使用带类型标签的 `ControlCommandDraft`（speed_mps, steering_kind, steering_value, issued_time_ns, sequence）。候选 kind：FRONT_WHEEL_RAD / YAW_RATE_RAD_S / SERVO_SHAFT_RAD。不同类型不可隐式转换；零速/倒车/限位行为待定。适配器拒绝未知或不支持类型；测试只使用明确的实验类型。最终单位、正方向、更新频率、命令有效期、急停与错误码共同冻结。

## 接口草案（非已冻结 ABI）
- `Frame`: schema/ABI version、frame_id、session_id、width/height/stride、pixel_format、buffer、capture/delivery_time_ns、观测来源；缓冲只读、调用期间有效，需保留时使用显式复制或 retain/release。
- `ObservationBundle`: optional frame/sensor samples，独立采样时间与有效性，不保证同时到达。禁止携带真值位置、完整地图拓扑、任务答案或隐藏标签。
- `AlgorithmLifecycle`: init(config), step(observation, sim_time), reset, shutdown；返回 status/command/debug；算法上下文独立，不跨 ABI 传播异常、STL 对象或未约定内存分配器。
- `DebugOutput`: source_frame_id、文字、ROI、轮廓、图像、检测框/置信度、分割掩码、数值曲线；与原始观察隔离，使用输出产生时刻与对应帧。
- `Runtime`: 有界输入、取消/重置、失败状态、超时策略；进程内动态库失败可能使宿主崩溃，逐步支持独立 Worker。热重载须暂停、等待执行完成、销毁旧状态、载入新版本；失败保留安全状态。

## 真实模型直接导入
必须可以不编写算法插件就加载至少一种实际模型文件、对实际渲染/拍屏观测执行真实计算并展示结果。模型推理与传统视觉、二维码、分类、路径规划均是普通算法模块。内置通用推理适配层，不把 YOLO 作为中心。建议 ONNX Runtime CPU 与 NCNN（.param+.bin，含适用 INT8）作为候选后端；首个 PoC 由可用性决定，不承诺任意模型可自动运行。CUDA 可选，不强制安装。

`ModelProfile` 描述后端、路径、输入输出节点、tensor shape/layout、颜色顺序、归一化、resize/letterbox、任务与后处理、类别表、置信度/NMS、线程及设备。若无后处理配置，只展示真实 tensor 信息，不假装检测框。导入错误、shape 不符、算子不支持、后端缺失可诊断，禁止静默 fallback 为假推理。模型实际输出映射回原图坐标，叠加必须引用对应 frame_id；结果过时提示。模型文件仅作推理消费，不集成训练、转换、量化生产或数据集。

## 时序与 HIL
PC native：实际耗时记录；target timing：真实计算结果按实验目标时间交付，串行服务容量和 latest-wins 队列必须体现；若实际宿主算不完不得提前交付，确定性模式可阻塞墙钟而不泄露未来世界信息，实时模式记录 miss。PC 耗时与模拟目标耗时分别显示，不能宣称仿真了真实龙芯微架构。

后续 digital HIL：PC world→板卡观测→实际算法→PC 命令；optical HIL：模拟器画面经真实屏幕和真实摄像头输入板卡。二者为开发测试，不代表正式规则允许数字直传。HIL 协议需版本化、边界检查、超时和时钟同步；未取得官方协议不实现伪兼容。HAL SIL 后续接入虚拟 PWM、编码器、IMU 等，当前先 Command SIL。
