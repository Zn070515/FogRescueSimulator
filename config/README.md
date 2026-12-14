# config/

预留的运行时配置目录（场景、实验规则、标定参数、模型 Profile 等正式配置将在此按版本管理）。

当前 kickoff 阶段仅有未标定草案：[`spec/README.md`](../spec/README.md)。
所有未实测参数必须以 `null` / 显式 `UNCALIBRATED` 标记，不得默认为零或伪装成官方数据。
