# src/

## 模块

- `core/`（`fogrescue_core`）：仿真核心库。
  - 时间与调度：`time`（固定步长时钟与有理周期时间戳）、`event_scheduler`（确定性事件调度）、`delay_queue`（有界延迟队列）
  - 随机与扰动：`random`（命名随机流、高斯通道、指令噪声）、`ou_noise`（OU 相关噪声、共享源协方差）、`command_channel`（指令延迟/抖动/噪声与溯源）
  - 世界与观测：`scene`（版本化场景 JSON 加载）、`camera`（针孔相机投影）、`observation`（不可变观察帧与调试隔离）、`observation_pipeline`（观察帧延迟/抖动交付）、`world` / `session`（世界快照与会话复位）、`runtime`（算法生命周期与闭环运行时；确定性同步与后台异步 worker 模式、latest-wins 与耗时记录、可选车辆/位姿适配与遥测）、`c_algorithm_adapter`（纯 C ABI v1 算法适配层）、`dynamic_algorithm`（跨平台动态库算法加载与热重载）、`onnx_model`（ONNX Runtime 动态加载与真实模型推理切片）、`litert_model`（任意合法 TFLite 模型导入、多 IO 与动态形状原始推理）、`model_profile` / `image_preprocess`（模型 Profile v1/v2 校验、letterbox 与图像预处理）、`detection`（YOLO 网格解码与逐类 NMS）、`experiment_log` / `workbench`（无头工作台、遥测、实验记录与回放）、`vehicle`（IVehicleModel 边界与明确未标定的 TestPoseProvider/TestVehicleStub）、`mission`（版本化实验任务事件规则引擎）
- `algorithms/`（`FogRescue::Algorithms`）：演示级真实像素算法 `DemoVisionAlgorithm`（仅消费 `Frame` 像素进行道路中心与红色实体检测，实验性未标定参数）、ONNX 分类推理适配 `OnnxModelAlgorithm` 与 TFLite 分类/检测推理适配 `TfliteModelAlgorithm`（ModelProfile 预处理/量化→真实推理→源帧绑定 `DebugOutput`）。

## 依赖约束

`sim_core` 不依赖 GPU、UI、推理后端；渲染与算法不得直接推进或修改世界状态。后续模块（`world/`、`mission/`、`vehicle_interface/`、`observation/`、`renderer/`、`runtime/`、`workbench/`、`cli/`）按依赖关系逐步加入。
