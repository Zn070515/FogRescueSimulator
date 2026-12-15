# 2026-12-15 Web 调研结果落地审查报告

关联：`docs/PLUGIN_CONTRACT.md`、`docs/REVIEW_ARCHITECTURE.md`、[2026-12-15 C++ Safety Review](2026-12-15-cpp-safety-compiler-ub-review.md)、[2026-12-15 CI/Test/Workflow Hardening](2026-12-15-ci-test-workflow-hardening.md)

## 1. 调研条目与本项目处置矩阵

| # | 调研结论 | 本项目审查与落地 | 状态 |
|---|---|---|---|
| 1 | Sanitizer 盲区：ASan 不查未初始化内存；UBSan 不查严格别名/部分生命周期；TSan 与 ASan 互斥；MSVC 无 TSan/UBSan | 新增 `linux-gcc-tsan` 预设/CI job（本地 WSL 以 `setarch -R` 运行）；新增 `linux-gcc-ubsan-release` 预设/CI job（优化 Release + UBSan halt-on-error）；ASan+UBSan 预设加 `-fno-sanitize-recover=all`；现有 ASan+UBSan 与 TSan 全量测试均通过，无数据竞争/UB 报告 | PASS（TSan、Release+UBSan、ASan+UBSan 本地通过） |
| 2 | 动态库卸载：`dlclose/FreeLibrary` 时线程仍在库内、保存函数指针、库内 detached 线程属于 UB；需插件在 shutdown 中回收线程；可考虑 `RTLD_NODELETE` | 审计 `DynamicAlgorithm`/`AlgorithmSlot`：宿主持久保存延迟旧的 `on_shutdown`，适配器先于库卸载；新增 `docs/PLUGIN_CONTRACT.md` 明确插件线程/CRT/ABI/回调生命周期与 `RTLD_NODELETE` 备选；插件加载路径规范化为绝对路径，Windows 改用 `LoadLibraryExW` + `LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_DEFAULT_DIRS` 避免当前工作目录 DLL 搜索劫持 | PASS（契约文档 + 加载加固 + 既有并发热重载测试） |
| 3 | `extern "C"` 不隐含 `noexcept`；异常跨 C 帧/ABI 未定义；MSVC `/EHsc` 假设不传播 | Adapter debug sink 回调已为 `noexcept` 并内部捕获异常；宿主调用侧捕获插件 `on_step` 异常；新增 `PLUGIN_CONTRACT.md` 要求插件自行捕获异常；C 头文件仅含 POD/函数指针 | PASS |
| 4 | C ABI 插件应避免 RTTI/STL 跨边界、保持字段布局与版本 | 新增 C 头文件字段顺序运行时校验（`core.c_header_c` 覆盖所有 C ABI 结构）、ABI 版本检查；新增 debug sink 字符串/数量上限（1024 字节、256 文本、1024 检测）与回归测试；插件异常/参数校验原有覆盖保留 | PASS |
| 5 | 编译器/链接器加固：MSVC `/sdl /guard:cf` + CFG/ASLR/DEP；GCC stack protector/FORTIFY/RELRO/NOW；`_GLIBCXX_ASSERTIONS`；GCC `-Wuse-after-free=3 -Wdangling-pointer=2` | `CMakeLists.txt` 增加 `FOGRE_SECURITY_HARDENING`（默认 ON）：MSVC `/sdl /guard:cf` + 链接器 `/guard:cf /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT`；GCC `-fstack-protector-strong` + `-Wl,-z,relro,-z,now`；presets 添加 `_GLIBCXX_ASSERTIONS`/`_FORTIFY_SOURCE=2`；各 target 添加 GCC use-after-free/dangling-pointer 深度告警 | PASS（Windows 37/37；WSL 各预设通过） |
| 6 | clang-tidy 推荐 `bugprone-*`、`clang-analyzer-*`、`performance-*` 等；`compile_commands.json` 已生成 | 新增 `.clang-tidy`（有选择启用并排除噪声检查）与 `tools/run_clang_tidy.py`、CI `clang-tidy` job；本地用 Windows clang-tidy 22.1.8 对 core/algorithms 35 文件零告警；对 renderer/workbench_ui 额外运行，修复真实 `use-after-move`（`build_session_config` 在 `std::move(scene)` 后仍访问 `scene` 导致非 demo 场景初始位姿回退）、渲染器 RAII 作用域/死存储、main 异常边界与字符串拼接低效等；最终 renderer/UI clang-tidy 零告警 | PASS（core/algorithms 与 renderer/UI 本地 clang-tidy 22 均零告警；CI clang-tidy 18 job 已加入） |
| 7 | Fuzzing：JSON/配置解析器适合 libFuzzer + ASan/UBSan，配 seed corpus/dictionary，CI 做有界 smoke，崩溃输入固化回归 | 新增 `tests/fuzz_parsers.cpp` 覆盖 scene/mission/model_profile/experiment_log/base64 解析入口；新增始终构建的确定性 `core.fuzz_smoke` 测试（种子 + 截断/位翻转/伪随机输入）与 `FOGRE_BUILD_FUZZERS=ON` Clang libFuzzer 目标；新增 `tests/fuzz_json.dict` 与 CI `fuzz-smoke` job（30s） | 部分 PASS：`core.fuzz_smoke` 各平台通过；libFuzzer 目标本地 Windows clang-cl 因 Debug/Release CRT 与 link flag 传递未成功运行（NOT RUN），CI Linux clang job 已配置待远端验证 |
| 8 | `[this]` lambda 捕获生命周期、异步 worker/线程 join、避免 alive flag 竞态 | 复核现有异步路径：`LatestWinsTaskRunner`/Runtime Worker 析构先 stop/join；`Model/AlgorithmWorkspace` 先停 worker 再卸载后端；`WorkbenchController` 已调整 runtime 先于 recorder 析构；`AlgorithmSlot` 用 `Entry` shared_ptr 延迟关闭并移除析构期虚函数调用；无新增 detached 线程 | PASS（代码审计 + 既有/新增测试） |
| 9 | raylib/OpenGL 资源须在 `CloseWindow` 前卸载，API 失败需判空与 RAII | `WorldRenderer` 已保证模型/纹理/渲染目标先卸载再关窗；渲染阶段改为内层作用域 RAII 结束 3D/纹理模式（异常也恢复），`Image` RAII 释放与空尺寸检查、QR 纹理 emplace 失败释放；`main` 退出路径保持先 clear/unload/reset 再 `CloseWindow`；GUI 自动验证通过 | PASS |
| 10 | 极大图像尺寸乘法溢出与不可信输入上限 | 新增 `include/fogrescue/core/checked_math.hpp`（`checked_mul_size`/`checked_pixel_bytes`），应用于 `Frame`、显示合成、拍屏、图像预处理、渲染读回与 PNG 写出；新增溢出回归测试 | PASS |
| 11 | 其他：避免 `-ffast-math`、`std::bit_cast`/memcpy 类型双关、MSVC `/Qspectre` 需全依赖构建等 | 确认未启用 fast-math；函数指针符号转换仍使用 memcpy+static_assert；`/Qspectre` 因要求 raylib/外部运行库全链构建未启用，记录为限制 | 已确认/未启用项已记录 |

## 2. 本轮新增/修改的工程文件

- CMake/Tooling：`CMakeLists.txt`（加固选项、GCC 深度告警、fuzz 选项）、`CMakePresets.json`（TSan/Release+UBSan、`_GLIBCXX_ASSERTIONS`、`_FORTIFY_SOURCE=2`、no-sanitize-recover）、`tools/build-wsl.ps1`（新预设 + TSan `setarch -R`）、`.clang-tidy`、`tools/run_clang_tidy.py`、`tests/fuzz_parsers.cpp`、`tests/fuzz_json.dict`。
- CI：`.github/workflows/ci.yml` 新增 `tsan-linux`、`ubsan-release`、`clang-tidy`、`fuzz-smoke` jobs（均最小权限）；`tools/review/check_review_rules.py` RA-013 要求新增 jobs/tokens，RA-010 增加 C++ 安全回归锚点。
- 代码：`src/core/dynamic_algorithm.cpp`（安全加载绝对路径/LoadLibraryExW）、`src/core/c_algorithm_adapter.cpp`（sink 上限/截断）、`src/core/algorithm_slot.*`（去析构虚调用）、`src/core/localization.cpp`（optional/move 清理）、`src/core/observation.cpp`/`screen_camera.cpp`/`image_preprocess.cpp`/`src/renderer/world_renderer.cpp`（checked 像素预算、RAII 作用域/特殊成员）、`src/workbench_ui/main.cpp`（use-after-move、异常边界、字符串拼接、va_list 初始化）。
- 测试：`tests/test_c_algorithm_adapter.cpp`（输出上限/截断）、`tests/test_c_header.c`（字段顺序）、`tests/test_observation.cpp`（像素乘法溢出）、`tests/test_workbench_logic.cpp`（worker 异常）、`tests/test_sensors.cpp`/`test_localization.cpp`（近最大值时间戳饱和）、`tests/test_model_profile.cpp`（宽度窄化）。
- 文档：新增 `docs/PLUGIN_CONTRACT.md`；更新 `docs/README.md`、`docs/REVIEW_ARCHITECTURE.md`、`.github/pull_request_template.md`。

## 3. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug + CTest（含 `/sdl /guard:cf` 与真实 ONNX/LiteRT） | PASS | `pwsh -NoProfile -File tools/build.ps1`：37/37 tests passed（新增 `core.fuzz_smoke`） |
| Windows render-poc Release GUI 构建 + 自动验证 | PASS | `configure`/`build` 成功；`fogrescue_workbench_gui` 隐藏运行 + `verify_workbench_gui.py` RESULT: PASS |
| WSL Linux GCC ASan+UBSan | PASS | `build-wsl.ps1 -Preset linux-gcc-sanitize`：37 项 33 passed、4 skipped（Linux 无模型运行库），无 sanitizer 报告 |
| WSL Linux GCC TSan | PASS | `build-wsl.ps1 -Preset linux-gcc-tsan`（`setarch -R`）：37 项 33 passed、4 skipped，无 TSan 报告 |
| WSL Linux GCC Release + UBSan | PASS | `build-wsl.ps1 -Preset linux-gcc-ubsan-release`：37 项 33 passed、4 skipped，无 UBSan 报告 |
| WSL Coverage 三重门禁 | PASS | lines 4446/4974 (89.38%)、functions 519/554 (93.68%)、单文件 ≥70% |
| clang-tidy（本地 22.1.8） | PASS | core/algorithms 35 文件 clean；renderer/workbench_ui 全文件 clean（修复 use-after-move、死存储、特殊成员、异常边界后） |
| 确定性 parser fuzz smoke | PASS | `core.fuzz_smoke` Windows 37/37 中通过（种子 + 截断/位翻转 + 500 随机输入） |
| Clang libFuzzer CI smoke | NOT RUN（仅配置） | 本地无 Linux clang；Windows clang-cl 因 ASan/CRT 与链接参数限制未完成链接；CI `fuzz-smoke` job 已添加待远端确认 |
| C++ lint / clang-format | PASS | `lint_cpp.py`：135 文件，1 reviewed aggressive construct，格式化 PASS |
| 审阅架构门禁 / 规则自测 / 覆盖率自测 | PASS | 14 规则 PASS；10 + 6 tests OK |
| 文档门禁 / 基线 / Python 语法 / actionlint | PASS | 见复现命令；actionlint v1.7.7 0 findings |
| GitHub Actions 远端运行 | NOT RUN | 推送后待远端执行验证（新增 4 个 jobs） |

## 4. 复现命令（仓库根目录）

```powershell
pwsh -NoProfile -File tools/build.ps1
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-tsan
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-ubsan-release
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-coverage
# WSL 内覆盖率门禁（参数同 ci.yml）

# clang-tidy（Windows 本地示例；CI 使用 Linux clang-tidy）
uv run --no-sync python tools/run_clang_tidy.py --build-dir build/windows-msvc-debug --clang-tidy "C:/Program Files/LLVM/bin/clang-tidy.exe" --paths src/core --paths src/algorithms
"C:/Program Files/LLVM/bin/clang-tidy.exe" -p build/render-poc src/renderer/*.cpp src/workbench_ui/*.cpp

cmake -S . -B build/render-poc -G Ninja -DCMAKE_BUILD_TYPE=Release -DFOGRE_BUILD_WORKBENCH_GUI=ON -DFOGRE_BUILD_RENDER_POC=ON
cmake --build build/render-poc --target fogrescue_workbench_gui test_workbench_logic
ctest --test-dir build/render-poc -R core.workbench_logic --output-on-failure
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/audit_gui_verify "ES1-142-B-P4=build/render_poc/verify_final/qr.png" --auto-steps=80 --collisions=on --screenshot=build/audit_gui_verify/workbench.png --hidden
uv run --extra poc python tools/poc/verify_workbench_gui.py build/audit_gui_verify --screenshot build/audit_gui_verify/workbench.png

uv run python tools/lint_cpp.py
uv run --no-sync python tools/review/check_review_rules.py
uv run --no-sync python tools/review/test_check_review_rules.py
uv run --no-sync python tools/test_check_coverage.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
build/tools/bin/actionlint.exe -color
```

## 5. 限制与后续

- 本地 WSL 因无 clang/libFuzzer，libFuzzer 目标未实际运行；`core.fuzz_smoke` 已覆盖确定性边界输入，Clang libFuzzer CI job 需在远端确认（Ubuntu 24.04 apt `clang`/`clang-tidy` 版本兼容）。
- TSan 在 WSL 上受高 ASLR 熵影响需 `setarch -R` 关闭本进程 ASLR；CI 已显式使用该方式，本地通过 `tools/build-wsl.ps1` 自动应用。
- MSVC 仍只有 ASan（未加 Windows ASan job；Windows 无 TSan/UBSan/MSan/LSan），Linux sanitizer 套件承担主要内存/UB/并发检测；`/Qspectre` 需所有链接库一起构建，未启用。
- 插件代码自身创建的线程、插件 CRT/ABI 混用与段错误崩溃隔离无法由宿主完全防护，已在 `docs/PLUGIN_CONTRACT.md` 列为契约/限制。
- `FOGRE_SECURITY_HARDENING` 的编译器/链接器选项对构建工具链版本有要求（Windows 10+ `LoadLibraryExW` search flags、支持 `/guard:cf` 的 MSVC、GCC/ld 的 RELRO）；旧环境可显式 `-DFOGRE_SECURITY_HARDENING=OFF` 评估。
- 远端 GitHub Actions 尚未实际运行，新增 job 的依赖包/runner 行为需首次推送后确认。
