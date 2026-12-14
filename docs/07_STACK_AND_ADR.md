# 07 · 技术栈候选与 PoC 决策

用户没有冻结具体引擎。以下是启动包的工程建议，不是用户指定技术栈。核心设计不受某个图形或物理引擎反向限制。

## 默认基线
C++20 仿真核心、C ABI 对接真实算法、CMake + Ninja、OpenCV 图像处理、Eigen（按需）数学、JSON + schema 验证配置、Catch2/CTest。依赖版本锁定，可重现构建；Windows 首次运行、Linux 构建/算法接入验证。可选 vcpkg/Conan 选一，不叠加。Python 仅用于研究、测试及实验分析，不作为核心运行必需。

## 引擎候选
| 子系统 | 候选 | 验证点 |
|---|---|---|
| 渲染 | raylib/OpenGL、Qt6/OpenGL、Godot 原生扩展/独立渲染适配 | 多视图隔离、固定分辨率离屏、投影/深度/遮挡、可控读回、非实时步进、平台部署 |
| 工作台 | Qt6、Dear ImGui + ImPlot、WebView（仅如收益明确） | 多面板、代码迭代、真实帧展示、错误/性能信息、跨平台 |
| 物理 | Project Chrono、MuJoCo、Bullet、Jolt、自研模型 | 可控时间步、接触、轮地/地形、车辆参数与标定、状态访问、可重复；具体车模暂缓 |
| 推理 | NCNN、ONNX Runtime | 实际文件导入、输出一致性、INT8 适用性、独立构建、错误处理 |

参考官方项目（开工时核实版本、许可证、平台限制）： https://github.com/raysan5/raylib ， https://github.com/godotengine/godot ， https://doc.qt.io/qt-6/ ， https://github.com/ocornut/imgui ， https://github.com/epezent/implot ， https://github.com/projectchrono/chrono ， https://github.com/google-deepmind/mujoco ， https://github.com/bulletphysics/bullet3 ， https://github.com/jrouwe/JoltPhysics ， https://github.com/Tencent/ncnn ， https://github.com/microsoft/onnxruntime 。

## PoC Gate
先用最小 C++ 场景做一个可重复的多视角离屏投影+读回+真实视觉算法验证，初始建议 raylib/OpenGL 只是 PoC 路线，并非最终选型。若无法满足投影/离屏/工作台/时钟约束，再验证另一候选。无需为所有引擎写完整产品。记录同一场景和分辨率下的真实时间、CPU/GPU 内存、图像格式/方向、渲染误差与测试平台。不能只以帧率或包大小评分。物理引擎先做中立接口和评估清单，待车辆规格可用再决定。

## 建议依赖结构
`sim_core`（时钟/状态/事件/随机流）← `world` / `mission` / `vehicle_interface` / `observation`。`renderer` 消费快照，`runtime` 消费观测与产生指令，`workbench` 和 `cli` 组合所有服务。核心不依赖 GPU、UI、NCNN、ONNX。实际推理作为可选 backend；测试核心不需要安装所有依赖。初始模块化工程，不急于微服务；算法 worker 可后续按故障隔离需求独立进程。

## ADR 状态
Accepted：世界中心；因果/时间一致；物理/虚拟/观测隔离；真实性与可标定；禁止数据生产集成；支持真实模型导入；不突出 YOLO；车辆具体建模暂缓。
Proposed：C++20/C ABI、固定步长+事件调度、模块化单体、JSON、候选渲染/工作台/推理后端、HIL 协议。实际验证后更新 ADR，附验证命令和限制。
