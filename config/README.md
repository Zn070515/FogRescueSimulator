# config/

运行时配置目录，用于场景、实验规则、标定参数与模型 Profile 等版本化配置。

- `scenes/demo_fog_rescue.json`：示例场景（schema v1，`status: experimental_not_official`，非官方规则），由 `core::scene` 加载并用于渲染与闭环演示；QR 标签 `ES1-142-B-P4`。
- `scenes/exp_intersection_signs.json`：实验十字交叉口场景（道路/斑马线/停止线、STOP/SPEED_30/FOG_ZONE_AHEAD 标牌、二维码 `EXP-INT-0001`、雾区、物理桶、两名虚拟行人；非官方几何/规则）。
- `scenes/exp_fog_corridor.json`：实验雾区走廊场景（路肩、近/深双雾区、FOG_AHEAD/PEDESTRIAN_CROSSING 标牌、二维码 `EXP-COR-0002`、物理路障/锥桶、两名虚拟行人；非官方几何/规则）。
- `models/tiny_color_classifier.json`：ONNX 分类测试模型的 `ModelProfile`（schema v1），描述 layout、color_order、resize、normalize、labels 与 confidence_threshold。
- `models/yolo_grid_detection.example.json`：单头 YOLO 网格 5 类检测 TFLite 模型的 `ModelProfile` 示例（schema v2，NHWC 160×160、letterbox、anchors/阈值、逐类 NMS 参数；未做实拍精度标定）。
- `missions/demo_fog_rescue_experimental.json`：实验任务事件规则示例（schema v1，`status: experimental_not_official`，进入/停留/离开雾区与超时事件；非官方计分/判罚规则）。
- `missions/exp_intersection_signs_experimental.json`：十字路口场景配套实验任务（雾区进入/停留/离开、两名虚拟行人碰撞事件、45s 超时；非官方规则）。
- `missions/exp_fog_corridor_experimental.json`：雾区走廊场景配套实验任务（近/深双雾区事件、虚拟行人碰撞事件、60s 超时；非官方规则）。
- `behaviors/exp_intersection_pedestrians.json`：实验性动态实体行为配置（schema v1，`status: experimental_not_official`）：`pedestrian_1` 为 yield_to_vehicle（往返路点、路点停留、起始延迟、车辆接近半径内让行与恢复延迟），`pedestrian_2` 为 dwell_patrol（循环路点与逐路点停留）；通过工作台 `--entity-behaviors=<json>` 加载，参数均为未标定实验假设。

所有实验场景与规则的几何、事件语义和阈值均为开发期假设，不代表官方赛题；没有二维码贴图时工作台会拒绝缺失资产，可用 `tools/poc/generate_qr_asset.py` 生成占位贴图。动态实体路径通过工作台 `--entity-path` 配置，示例命令见 [`../docs/DEVELOPER_PREVIEW.md`](../docs/DEVELOPER_PREVIEW.md)。

未标定的样例草案位于 [`../spec/README.md`](../spec/README.md)。所有未实测参数必须以 `null` 或显式 `UNCALIBRATED` 标记，不得默认为零或表述为官方数据。
