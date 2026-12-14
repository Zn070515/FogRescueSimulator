# 07 · 技术栈候选与 PoC 决策

项目未预先限定图形、物理或界面引擎。以下为工程建议基线，不是强制指定技术栈；核心设计不应被某个图形或物理引擎反向限制。

## 默认基线

- **核心语言**：C++20；对外算法边界采用 C ABI。
- **构建**：CMake + Ninja，依赖版本锁定并可重现构建；Windows 作为主要开发平台，Linux 作为构建/测试与算法接入平台。
- **基础库**：OpenCV（图像处理，按需引入）、Eigen（按需引入）、JSON + schema 校验配置、Catch2/CTest（测试）。依赖管理可选 vcpkg 或 Conan 之一，不叠加多个管理器；当前阶段使用 vendored 单头文件 `nlohmann/json`（见 ADR-004）。
- **Python**：仅用于研究、测试与实验分析，使用仓库根目录的 `uv` 环境，不构成核心运行依赖。

## 引擎候选

| 子系统 | 候选 | 验证点 |
|---|---|---|
| 渲染 | raylib/OpenGL、Qt6/OpenGL、Godot 原生扩展/独立渲染适配 | 多视图隔离、固定分辨率离屏、投影/深度/遮挡、可控读回、非实时步进、平台部署 |
| 工作台 | Qt6、Dear ImGui + ImPlot、WebView（仅在收益明确时） | 多面板、代码迭代、真实帧展示、错误/性能信息、跨平台 |
| 物理 | Project Chrono、MuJoCo、Bullet、Jolt、自研模型 | 可控时间步、接触、轮地/地形、车辆参数与标定、状态访问、可重复；具体车模暂缓 |
| 推理 | NCNN、ONNX Runtime | 实际文件导入、输出一致性、INT8 适用性、独立构建、错误处理 |

参考项目（选型时应核实版本、许可证与平台限制）：

- https://github.com/raysan5/raylib
- https://github.com/godotengine/godot
- https://doc.qt.io/qt-6/
- https://github.com/ocornut/imgui
- https://github.com/epezent/implot
- https://github.com/projectchrono/chrono
- https://github.com/google-deepmind/mujoco
- https://github.com/bulletphysics/bullet3
- https://github.com/jrouwe/JoltPhysics
- https://github.com/Tencent/ncnn
- https://github.com/microsoft/onnxruntime

## PoC Gate

先用最小 C++ 场景验证可重复的多视角离屏投影、图像读回与真实视觉算法：raylib/OpenGL 是初始 PoC 路线，并非最终选型。若无法满足投影、离屏、工作台或时钟约束，再验证其他候选；无需为所有引擎实现完整产品。

PoC 记录应包含同一场景和分辨率下的真实耗时、CPU/GPU 内存、图像格式/方向、渲染误差与测试平台，不能只以帧率或包大小评分。物理引擎先定义中立接口与评估清单，待车辆规格可用于标定后再决定。

## 建议依赖结构

```text
sim_core（时钟/状态/事件/随机流）
  ← world / mission / vehicle_interface / observation
renderer 消费不可变快照
runtime 消费观测并产生指令
workbench 与 cli 组合所有服务
```

核心不依赖 GPU、UI、NCNN 或 ONNX。实际推理作为可选 backend；测试核心不需要安装全部依赖。初始采用模块化工程，不急于微服务；算法 worker 可后续按故障隔离需求拆分为独立进程。

## ADR 状态

- **Accepted**：世界中心；因果/时间一致；物理/虚拟/观测隔离；真实性与可标定；禁止数据生产集成；支持真实模型导入；不突出 YOLO；车辆具体建模暂缓。
- **Proposed/验证中**：C++20/C ABI、固定步长 + 事件调度、模块化单体、JSON 配置、候选渲染/工作台/推理后端、HIL 协议。实际验证后更新 ADR，并附验证命令与限制。
