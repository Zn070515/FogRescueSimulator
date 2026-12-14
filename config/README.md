# config/

运行时配置目录（场景、实验规则、标定参数、模型 Profile 等正式配置将在此按版本管理）。

- `scenes/demo_fog_rescue.json`：W2 示例场景（schema v1，`status: experimental_not_official`，非官方规则；由 `core::scene` 加载并用于渲染 PoC）。

未标定样例草案仍在 [`spec/README.md`](../spec/README.md)。
所有未实测参数必须以 `null` / 显式 `UNCALIBRATED` 标记，不得默认为零或伪装成官方数据。
