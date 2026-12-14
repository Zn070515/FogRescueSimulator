# ADR-004: 版本化场景 JSON 与 vendored nlohmann/json 3.11.3

- **日期**：2026-12-14
- **状态**：Accepted
- **关联**：`docs/03_WORLD.md`（实体与相互作用、场景/任务/观测配置分离）、`docs/07_STACK_AND_ADR.md`（JSON + 配置校验）、W2

## 背景

`spec/README.md` 要求正式配置 schema 由实现者版本化，并对缺失字段、类型/单位错误、不支持字段显式报错。此前依赖管理方案（vcpkg/Conan/FetchContent）未定，本机未安装 vcpkg/Conan；L2 实现不应因网络或包管理器阻塞。

## 决策

1. **vendored 单头文件依赖**：将 `nlohmann/json` v3.11.3 单头文件放入 `third_party/nlohmann/json.hpp`（MIT，随附 `LICENSE.MIT`），纳入版本控制；`fogrescue_core` 以 `SYSTEM PRIVATE` include。记录校验值：
   - `json.hpp` 919,975 bytes，SHA-256 `9bea4c8066ef4a1c206b2be5a36302f8926f7fdc6087af5d20b417d0cf103ea6`
   - `LICENSE.MIT` SHA-256 `86b998c792894ccb911a1cb7994f7a9652894e7a094c0b5e45be2f553f45cf14`
   - 理由：离线可重现构建、无包管理器阻塞；后续若选定 vcpkg/Conan 再评估迁移，不叠加多个管理器。
2. **场景 schema v1（当前仅 W2 基础实体）**：`include/fogrescue/core/scene.hpp` 定义 `SceneDefinition` + `EntityDefinition`，文件格式：
   - 顶层必填：`schema_version`（必须为 1）、`id`、`status`、`arena.width_m/height_m`（>0）、`entities` 数组；未知顶层字段报错。
   - 实体必填：`id`（唯一非空）、`layer`（`physical`/`virtual`/`competition`）、`kind`（`road`/`boundary`/`real_obstacle`/`virtual_entity`/`qr_marker`/`sign`/`fog_zone`）、`shape`（`box`/`cylinder`/`plane`/`zone`）、`position_m`（3 个有限数，世界 X/Y 地面、Z 向上，底中心参考点）、`extent_m`（3 个有限正数）。
   - 可选：`yaw_rad`（默认 0）、`collidable`（默认 false）、`visible` / `observation_visible`（默认 true）、`label`（字符串）。
   - 世界归属约束：`road`/`boundary`/`real_obstacle` 必须 `physical`；`virtual_entity`/`fog_zone` 必须 `virtual`；`qr_marker` 必须非空 `label`。
   - 所有违规抛出 `SceneLoadError`（含字段路径）。
3. **场景与权威世界绑定**：`WorldState::scene` 以 `std::shared_ptr<const SceneDefinition>` 携带静态权威场景；`SessionConfig::scene` 注入，`SimulationSession` 的 step/reset 共享同一场景指针，快照消费者只读访问。
4. **示例场景**：`config/scenes/demo_fog_rescue.json`（`status: experimental_not_official`，非官方规则）包含双世界 7 个实体：物理层道路/边界/QR 牌/圆柱障碍，虚拟层行人实体/雾区。
5. **渲染 PoC 消费场景**：`poc/render_poc/render_poc.cpp` 通过 `load_scene_from_file` 读取场景并按实体种类/形状渲染，读回后构造 `core::observation::Frame`（RGB8、720×540、1,166,400 bytes）并输出 frame_id/校验和。

## 后果与限制

- schema v1 仅覆盖静态实体基础字段（颜色/材质/任务事件/网络拓扑等尚未建模），后续字段扩展需提升 schema 版本并保留旧版本加载或明确拒绝。
- 场景单位固定为 SI（m、rad）；未对 `position_m` 与 `arena` 边界关系作强制校验（实验场景允许相机/标记在场地外）。
- `yaw_rad` 已解析但当前 raylib PoC 对所有实体（含 QR 标记；标记固定面向 -X）均未应用旋转（示例场景 yaw 均为 0）；后续渲染适配需补齐旋转。
- `third_party/nlohmann/json.hpp` 为 vendored 第三方代码，不计入项目自研逻辑；升级必须更新版本与校验值并重跑测试。
