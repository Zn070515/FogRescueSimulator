# 2026-12-15 二进制帧侧车存储与回放验证报告

关联：[ADR-035](../adr/035-binary-frame-store-and-replay.md)、[ADR-033](../adr/033-system-semantics-sprint.md)、[ADR-034](../adr/034-developer-preview-and-experimental-scenes.md)、[DEVELOPER_PREVIEW.md](../DEVELOPER_PREVIEW.md)

## 1. 完成内容

| 编号 | 状态 | 实现与测试证据 |
|---|---|---|
| FS-01 FGFS v1 格式与读取索引 | PASS | 新增 `include/fogrescue/core/frame_store.hpp` / `src/core/frame_store.cpp`：16B 文件头 + 88B 记录头 + 像素载荷；小端编码；标准 CRC-32（测试向量 `123456789` = `0xCBF43926`）；`FrameStoreReader` 严格校验 magic/version/尺寸/格式/stride/载荷长度/单调 record_index，按 record_index 二分查找，读取载荷校验 CRC；`core.frame_store` 覆盖往返、RGB8/GRAY8、坏 magic、截断、坏 CRC、超限记录、禁用与 IO 失败 |
| FS-02 有界写入与压缩淘汰 | PASS | `max_bytes` 硬上限；`drop_new` 保留旧记录并返回 `kDroppedBudget`；`drop_oldest` 淘汰最旧记录至预算一半以下并临时文件压缩重写、保持存活记录 `record_index` 与引用有效、重新追加；测试 4 帧容量写 5 帧：stored=5、evicted=3、active=2、文件 ≤ 预算、存活载荷与元数据一致；过小预算/单帧超预算/IO 失败（目录作为目标）均有显式状态 |
| FS-03 Workbench 录制联动与 Manifest v4 | PASS | `WorkbenchFrameStoreConfig` + `WorkbenchController` 侧车；`frame_stride` 抽帧；侧车启用时观测事件只含 `frame_store` 引用且无 `frame_pixels_base64`，旧内联模式保留；Manifest `manifest_version=4` 记录 `recording.frame_store`（format/version/file/max_bytes/overflow/stride）；`save_experiment_json` 先 flush；`frame_store_stats()` 与状态 JSON 导出统计；`core.workbench_frame_store` 与 GUI 自动运行验证 |
| FS-04 Replay 侧车解析 | PASS | `ReplayWorkspace` 从 Manifest/事件解析侧车文件名并拒绝路径穿越；校验文件、记录存在性、frame/generation/宽高、payload_bytes/crc32；CRC/解码错误与缺失/淘汰/无效文件名均给出明确 note 且不伪造像素；`state_json` 导出 `frame_store{file,loaded,records,error}` 与 `frame.source`；GUI 信息面板显示侧车状态、预览标题标注 `[binary sidecar]`；`core.workbench_logic` 覆盖成功/缺失/CRC 损坏/非法文件名/未知记录；GUI 自动回放校验 PASS |
| FS-05 CLI / 验证脚本 / 文档 | PASS | CLI 新增 `--frame-store=on|off --frame-store-budget-mb=N --frame-store-stride=N --frame-store-overflow=drop_oldest|drop_new`（调参需显式 on）；`verify_workbench_gui.py --expect-frame-store` 校验状态/侧车字节数/Manifest/references/no-base64；`verify_replay_workspace.py --expect-frame-store --expect-frame-source store|inline`；更新 README、DEVELOPER_PREVIEW（冻结的需求基线 docs/01–09 不变） |

## 2. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug CTest | PASS | 45/45 passed（新增 `core.frame_store`、`core.workbench_frame_store`） |
| Windows MSVC Release CTest | PASS | 45/45 passed（含真实 ONNX/LiteRT 模型测试，配置本地模型运行库） |
| Renderer/GUI 构建与 `core.workbench_logic` | PASS | `build/render-poc` 构建成功；`ctest -R workbench_logic` PASS（含侧车成功/缺失/CRC/非法文件名/淘汰引用用例） |
| GUI 抽帧侧车录制验证 | PASS | `--frame-store=on --frame-store-budget-mb=8 --frame-store-stride=2 --auto-steps=160`：`verify_workbench_gui.py --expect-frame-store` RESULT PASS；`experiment.frames.bin` 实际存在且字节数与状态一致；Manifest v4 frame_store 身份正确、观测事件含引用且无 Base64 |
| GUI 有界压缩长录制验证 | PASS | `--frame-store-budget-mb=4 --frame-store-stride=1 --auto-steps=220`：状态统计 `frames_stored=25, frames_evicted=22, active_records=3, current_bytes=3499480 <= max_bytes=4194304, healthy=true`；`verify_workbench_gui.py --expect-frame-store` PASS |
| GUI 侧车回放验证（常规 + 压缩后） | PASS | 对上述两次录制日志分别运行 `--replay-log=... --page=replay`：`verify_replay_workspace.py --expect-status loaded --expect-frame --expect-frame-store --expect-frame-source store` 均 RESULT PASS，日志无 error、侧车 loaded 且记录数 ≥1、解码帧来源为 store |
| WSL Ubuntu-24.04 GCC ASan+UBSan | PASS | `tools/build-wsl.ps1 -Preset linux-gcc-sanitize`：45/45 passed，无 sanitizer 报告 |
| Python 工具 / 文档 / lint / review rules | PASS | `lint_cpp.py` PASS（156 files）；`check_docs.py` PASS（见第 3 节）；`verify_baseline.py` PASS；`check_review_rules.py` PASS |
| A11 车辆闭环 / A12 真实性标定 | BLOCKED | 车辆参数/官方规则/实测标定仍未确认 |

## 3. 复现命令（仓库根目录）

```powershell
pwsh -NoProfile -File tools/build.ps1
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize

# GUI 抽帧侧车录制 + 校验
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/framestore_run/rec "ES1-142-B-P4=build/render_poc/qr.png" --frame-store=on --frame-store-budget-mb=8 --frame-store-stride=2 --auto-steps=160 --hidden --screenshot=build/framestore_run/rec/workbench.png
uv run --extra poc python tools/poc/verify_workbench_gui.py build/framestore_run/rec --screenshot build/framestore_run/rec/workbench.png --expect-frame-store --expect-debug-text road_center_x

# GUI 有界压缩录制 + 校验
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/framestore_run/ring "ES1-142-B-P4=build/render_poc/qr.png" --frame-store=on --frame-store-budget-mb=4 --frame-store-stride=1 --auto-steps=220 --hidden --screenshot=build/framestore_run/ring/workbench.png
uv run --extra poc python tools/poc/verify_workbench_gui.py build/framestore_run/ring --screenshot build/framestore_run/ring/workbench.png --expect-frame-store

# GUI 侧车回放
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/framestore_run/replay "ES1-142-B-P4=build/render_poc/qr.png" --replay-log=build/framestore_run/rec/experiment.json --page=replay --auto-steps=1 --hidden --screenshot=build/framestore_run/replay/workbench.png
uv run --extra poc python tools/poc/verify_replay_workspace.py build/framestore_run/replay --screenshot build/framestore_run/replay/workbench.png --expect-status loaded --expect-frame --expect-frame-store --expect-frame-source store

uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
uv run --no-sync python tools/review/check_review_rules.py
```

## 4. 已知限制

- FGFS 存储未压缩原始像素，长时录制需使用 `--frame-store-stride` 与 `--frame-store-budget-mb` 控制占用；不是视频编码方案。
- `drop_oldest` 压缩需要重写存活记录，替换瞬间在 Windows 上可能走 remove+rename 回退；损坏/截断侧车会被严格拒绝并在回放 UI 显示错误。
- 已被预算淘汰的记录在回放中无像素，显示 `not found (evicted or missing)`，不会伪造帧。
- Manifest v4 记录配置身份；实时 stored/evicted/current_bytes 统计位于 `workbench_state.json` 与 `frame_store_stats()`，不回写已保存的事件 manifest。
- Replay 仍是离线证据查看器，不支持世界状态重建、重渲染或分支重仿真；A11/A12 保持 BLOCKED。
