# ADR-023: 统一异步工作台推理服务（Latest-Wins Worker 与 UI 结果订阅）

- **日期**：2026-12-15
- **状态**：Accepted
- **关联**：[ADR-010](010-async-algorithm-worker.md)、[ADR-019](019-model-workspace.md)、[ADR-020](020-algorithm-workspace.md)、[ADR-022](022-active-algorithm-and-world-sensor-slice.md)

## 背景

审核指出 P1 问题：图形化工作台的 Model Workspace 与 Algorithm Workspace 在 GUI 主循环中同步调用 `run_on_frame()`，模型或 C ABI 插件推理耗时会直接阻塞绘制与输入；Auto-run 只在对应页面为当前页面时触发；底层 Runtime 已有异步 Worker，但两个独立观察面板没有复用统一执行服务。

## 决策

### 1. 共享 `LatestWinsTaskRunner<Result>`

新增 `src/workbench_ui/latest_wins_task_runner.hpp`：

- 单后台线程、单 pending 槽的 latest-wins 执行器；新提交替换尚未开始的 pending 任务并计数 `replaced_count`，在途任务正常完成。
- 结果队列仅由 UI 主线程通过 `take_completed()` 取回并合并，用户模型/插件代码不在渲染主线程执行。
- 提供 `submit()`、`status()`、`take_completed()`、`discard_completed()`、`cancel_and_wait()`、`wait_idle()`、`stop()`；析构 `stop()` 会 join 后台线程。
- 任务回调必须自行捕获异常，且不得修改 UI 线程拥有的可变工作区状态。

### 2. Model / Algorithm Workspace 异步化

两个工作区共享同一模式：

- `compute_run(frame)` 在后台线程完成真实推理/插件调用、PC 墙钟计时、检测框/概率/预处理预览构建，返回纯数据 `RunResult`；`apply_run_result()` 仅在 UI 线程合并状态。
- `submit_frame(frame)` 非阻塞提交并立即返回，清空旧结果与 `run_error`、递增 `attempt_count`，记录 `async_busy` 与 latest-wins 替换次数。
- `poll_async()` 由 UI 线程每帧调用，合并已完成结果并递增 `success_count`；失败结果清空成功字段并保留 `run_error`，不残留旧成功结果。
- `wait_async_idle()` 供自动验证/测试确定性等待后台任务结束。
- 同步 `run_on_frame()` 仍保留为测试/工具辅助接口：执行前先用 `cancel_and_wait()` 丢弃 pending、等待在途任务并丢弃未取回结果，再走同一 `compute_run`/`apply_run_result` 路径，避免与后台线程并发访问后端。
- `reload()` 在卸载/替换后端前先 `cancel_and_wait()` 并丢弃已完成结果；热重载失败仍保留旧插件（失败安全语义不变）。析构顺序为先停止 worker，再调用 `on_shutdown()`。
- 状态导出新增 `execution="async_worker"`、`async_busy`、`replaced_count`；工作区面板显示 `worker=async busy=... replaced=...`。

### 3. GUI 主循环与服务订阅

- 主循环每帧轮询 `poll_workspaces()`，不依赖当前页面；后台结果即使页面切换也会被合并。
- 手动 Run/F7 改为 `submit_frame()` 提交，状态栏提示排队；完成时由轮询更新状态消息。
- Auto-run 触发条件移除“当前页面必须为对应工作区”的限制，只依据 Auto 开关与工作区 ready 状态；新观测帧到达时非阻塞提交。
- 离线自动验证模式（`--auto-steps`）通过 `submit_frame → wait_async_idle → poll_async` 走真实异步路径，保持输出确定可校验。

### 4. 测试与验证脚本

- `core.workbench_logic` 新增 `LatestWinsTaskRunner` 阻塞门控测试：验证在途任务保留、pending 被最新提交替换、结果顺序、计数与停止后拒绝提交。
- 新增真实插件异步执行测试：验证非阻塞提交、等待空闲、轮询合并、结果帧绑定、命令/DebugOutput 与状态 JSON 异步字段；同步辅助接口与异步路径交叉使用一致。
- `verify_model_workspace.py` 与 `verify_algorithm_workspace.py` 增加 `execution=async_worker`、`async_busy=false`、`replaced_count>=0` 检查。

## 后果与限制

- 图形化工作台在自动/手动推理期间不再于绘制主线程执行模型或插件 `on_step`；慢推理只影响结果新鲜度（旧结果可被标记 stale），不阻塞窗口事件与仿真步进循环。
- 在途推理不可取消：`reload()`、同步 `run_on_frame()` 与析构会等待其完成（可能短暂阻塞主线程）；正常 Auto-run 不会调用这些阻塞路径。
- latest-wins 会跳过中间帧的待执行推理，这是实时观测面板的预期行为；需要逐帧无丢弃的场景仍应使用 Runtime 主算法执行路径。
- Model/Algorithm Workspace 仍为独立观察面板，不替换 Runtime 主算法；其运行不修改仿真状态。
- 既有未完成项保持不变：C ABI 传感器传输、完整动态实体行为/碰撞/场外定位、传感器真实性与标定、逐像素雾 Shader、ExperimentManifest 等仍待后续。
