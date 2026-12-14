# Graphical Workbench Main Workspace Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add an optional interactive raylib graphical workbench (`fogrescue_workbench_gui`) over the formal renderer and headless `WorkbenchController`, with live views, algorithm observation/debug overlay, telemetry/commands/timeline/plots, run controls, live algorithm tuning, experiment export, and deterministic offscreen auto verification.

**Architecture:** `WorldRenderer` gains an opt-in shared-window mode. A private `src/workbench_ui` module contains `WorkbenchSession` (simulation/render/capture orchestration, strict per-step timing and generation checks), `ui_canvas` (raylib ASCII drawing/texture/plot helpers), and `main` (CLI, window loop, panel layout, input, offscreen auto screenshot/state export). Default core/CI stays raylib-free.

**Tech Stack:** C++20, raylib 5.5 (optional FetchContent), CMake/Ninja, nlohmann/json, dependency-free CTest harness, Python verification script.

---

## File Structure

- Modify `include/fogrescue/render/renderer.hpp`, `src/renderer/world_renderer.cpp` — `use_existing_window` shared-window mode.
- Modify `include/fogrescue/algorithms/demo_vision.hpp`, `src/algorithms/demo_vision.cpp`, `tests/test_demo_vision.cpp` — validated `set_config`.
- Create `src/workbench_ui/workbench_session.hpp`, `src/workbench_ui/workbench_session.cpp` — session orchestration.
- Create `src/workbench_ui/ui_canvas.hpp`, `src/workbench_ui/ui_canvas.cpp` — raylib 2D helpers/plots/texture cache.
- Create `src/workbench_ui/main.cpp` — CLI, layout, input, panel rendering, auto mode.
- Create `src/workbench_ui/CMakeLists.txt`; modify `CMakeLists.txt` — `FOGRE_BUILD_WORKBENCH_GUI` option.
- Create `tools/poc/verify_workbench_gui.py`.
- Create `docs/adr/018-graphical-workbench-main-workspace.md`, `docs/reports/2026-12-14-graphical-workbench-main-workspace.md`; modify `README.md`, `docs/README.md`.

### Task 1: Renderer shared window + DemoVisionAlgorithm set_config

**Files:**
- Modify: `include/fogrescue/render/renderer.hpp`, `src/renderer/world_renderer.cpp`
- Modify: `include/fogrescue/algorithms/demo_vision.hpp`, `src/algorithms/demo_vision.cpp`
- Test: `tests/test_demo_vision.cpp`

- [ ] **Step 1:** Add `bool use_existing_window = false;` to `RendererConfig`. In `Impl::initialize`, only call `SetTraceLogLevel/SetConfigFlags/InitWindow` and require `IsWindowReady()` when not using an existing window; when true verify `IsWindowReady()` and throw `RenderInitError` otherwise. Only validate hidden window dimensions when owning a window. Only `CloseWindow()` in `~Impl` when `window_ready`. Keep `RenderTexture2D`/QR loading shared.
- [ ] **Step 2:** Write failing `core.demo_vision` test for `set_config`: valid update changes subsequent output (e.g., cruise speed), invalid (NaN / negative / threshold >1) throws `std::invalid_argument` and leaves old config intact; `on_reset()` preserves config. Implement `DemoVisionAlgorithm::set_config` using shared validation helper.
- [ ] **Step 3:** Build default Windows `pwsh -NoProfile -File tools/build.ps1`; run `core.demo_vision` PASS.
- [ ] **Step 4:** Commit `feat(renderer): support shared window and validated demo algorithm config`.

### Task 2: WorkbenchSession orchestration

**Files:**
- Create: `src/workbench_ui/workbench_session.hpp`, `src/workbench_ui/workbench_session.cpp`
- Create: `src/workbench_ui/CMakeLists.txt` (initial library/executable skeleton)
- Modify: `CMakeLists.txt`

- [ ] **Step 1:** Add root option `FOGRE_BUILD_WORKBENCH_GUI` (default OFF; forces `FOGRE_BUILD_RENDERER=ON`); add `src/workbench_ui` subdir after renderer dir.
- [ ] **Step 2:** Define `WorkbenchSessionConfig` (scene path/id/json, out dir, qr_assets, seed, obs/cmd delay/jitter/noise, physics step default 2.5 ms, view/display/capture sizes & experimental params, algorithm config) and `WorkbenchSession`:
  - owns `shared_ptr<SceneDefinition>`, `TestVehicleStub`, `DemoVisionAlgorithm`, `unique_ptr<WorkbenchController>`, `unique_ptr<WorldRenderer>`, `RenderObservationSource`;
  - constructor requires an already initialized raylib window (caller does `InitWindow`); creates renderer with `use_existing_window=true`;
  - `advance_one_physics_step()`: `controller_->run_step()`; `source_->advance(snapshot, runtime.now_ns(), runtime.generation())`; submit each frame via `controller_->submit_frame`; cache latest captured Frame; return false if paused;
  - `step_once()`: if running pause first, `controller_->step_once()`, then advance source at new now and submit (keep paused); `reset_session()` resets controller+source, clears caches/latest frame/debug; preserve paused state if it was paused; `set_running(bool)`, `is_paused()`;
  - `apply_algorithm_parameter(name, value_json, DemoVisionConfig new_config)` validates/apply via `controller_->apply_parameter_change(...)` with callback calling `algorithm_->set_config`; returns success/error message;
  - view cache: `render_view_if_due(view, now_steady, force)` throttles wall-time rendering of Developer/Referee/VehicleCamera via `renderer_->render_view(snapshot, view, runtime.now_ns(), frame_id)`; CompetitionDisplay uses `renderer_->latest_display_image()` or renders; CaptureCamera uses latest captured frame; returns pointer to RenderedImage;
  - latest observation access: `latest_delivered_observation()` from runtime delivered observations back, verifies `is_current_for(generation)`; `debug_output_for(frame_id,generation)` searches runtime debug outputs reverse for matching both, returns pointer or nullptr; latest command from runtime effective_commands back or runtime active command;
  - telemetry/events/commands/observations/timings accessors; save experiment JSON/CSV; write state summary JSON helper (`export_state_json`) for auto verification including telemetry, latest observation metadata/pixel sizes, latest debug match, latest command provenance, calibration flags.
- [ ] **Step 3:** Build with `-DFOGRE_BUILD_WORKBENCH_GUI=ON` after minimal executable stub; fix compile errors.
- [ ] **Step 4:** Commit `feat(workbench-ui): add render-driven workbench session`.

### Task 3: UI canvas and main interactive window

**Files:**
- Create: `src/workbench_ui/ui_canvas.hpp`, `src/workbench_ui/ui_canvas.cpp`
- Create: `src/workbench_ui/main.cpp`
- Modify: `src/workbench_ui/CMakeLists.txt`

- [ ] **Step 1:** Implement `ui_canvas` helpers (ASCII text using default font or optional `--font` loaded via `LoadFontEx` ASCII 95 glyphs, text measure, panel, button, label, line/rectangle, plot with axes/grid/legend/units handling empty/constant data, image-fit draw, texture cache using `UpdateTexture` when same size else reload+unload, detection box overlay mapping image pixels to dest rect).
- [ ] **Step 2:** Implement `main.cpp` CLI parsing (`<scene_json> <out_dir> [label=qr.png ...] [--seed] [--obs-delay-ms] [--obs-jitter-ms] [--cmd-delay-ms] [--cmd-jitter-ms] [--speed-sigma] [--steer-sigma] [--window WxH] [--font path] [--auto-steps N] [--auto-param name=value]... [--screenshot path] [--hidden]`), strict numeric validation, scene load and QR label pre-validation, create `WorkbenchConfig` metadata (scenario_json, algorithm_id `DemoVisionAlgorithm`, model_id `none`, runtime config echoed via metadata), `InitWindow`, create `WorkbenchSession`.
- [ ] **Step 3:** Implement interactive loop:
  - input: buttons and keys Space/S/R/1-5/Tab/F5/F6; mouse wheel timeline scroll; resize handling; parameter buttons (cruise speed ±0.1, slowed speed ±0.1, steering gain ±0.05) calling session apply method and showing result/error in status line;
  - pacing: steady_clock dt clamped 100 ms, speed multiplier x1/x2/x5 cycle, max 100 steps/UI frame with excess debt discarded, paused freeze, step button pauses then single steps, reset preserves paused state;
  - layout: top status bar, tabbed main view, observation panel with matched debug overlay and texts, right Inspector/telemetry/command provenance, timeline (incremental summary cache keyed by event sequence, bounded scroll, scissor), plots (speed original/effective m/s, age/latency ms vs sim time ms), bottom control bar/status;
  - textures uploaded before `BeginDrawing`, UI drawn inside; destroy session/textures before `CloseWindow`.
- [ ] **Step 4:** Build and run interactive command briefly with `--auto-steps` once auto mode implemented; visually inspect.
- [ ] **Step 5:** Commit `feat(workbench-ui): add interactive raylib main workspace`.

### Task 4: Auto verification mode and script

**Files:**
- Modify: `src/workbench_ui/main.cpp` (auto path)
- Create: `tools/poc/verify_workbench_gui.py`

- [ ] **Step 1:** Auto mode: when `--auto-steps` present or `--screenshot` specified:
  - for each step call `session.advance_one_physics_step()` (temporarily resume for auto steps; preserve deterministic step count); process `--auto-param` at configured point (apply after first half of steps or before final quarter; simplest: apply after `auto_steps/2` steps and continue remaining steps);
  - render active view; draw full UI into offscreen `RenderTexture2D` of requested window size (same draw function as interactive with `auto=true`), read back via `LoadImageFromTexture` + flip/ExportImage or write raw RGB via helper; fail nonzero if readback/write fails;
  - write `workbench_state.json` (generation, paused, sim_time_ns, telemetry fields, latest observation source/frame_id/width/height/age, debug match status, latest command original/noise/effective speed/steering, vehicle/optics uncalibrated flags, parameter change names, scene id/status), save `experiment.json`/`experiment.csv`;
  - exit 0 on success without lingering window.
- [ ] **Step 2:** Implement `verify_workbench_gui.py <out_dir> --screenshot <png> [--expect-param-name NAME] [--expect-speed VALUE]`:
  - checks screenshot exists, dimensions expected, non-black, unique colors > threshold; state JSON flags/fields; experiment JSON has per generation events including `frame_submit`, `observation`, `effective_command`, `parameter_change` (if expected), latest observation matches state source/frame_id, latest command effective = original + delta, speed matches expected tolerance; CSV exists/nonempty.
- [ ] **Step 3:** Build renderer+GUI Release, run auto mode with 120 steps, param change `demo_vision.cruise_speed_mps=0.8`, hidden window, screenshot; run verifier; fix issues until PASS. Also verify at second window size for layout scaling if feasible.
- [ ] **Step 4:** Commit `feat(workbench-ui): add offscreen auto verification mode`.

### Task 5: Full verification, ADR and report

**Files:**
- Create: `docs/adr/018-graphical-workbench-main-workspace.md`
- Create: `docs/reports/2026-12-14-graphical-workbench-main-workspace.md`
- Modify: `README.md`, `docs/README.md`

- [ ] **Step 1:** Run Windows default build + CTest (expect 31 tests), WSL sanitize (26 passed + 4 skipped), `lint_cpp.py` (format new files first), `check_docs.py`, `check_review_rules.py`, `verify_baseline.py`.
- [ ] **Step 2:** Rebuild renderer+workbench GUI Release; run all renderer verifications (closed loop, stage, fog, multi-QR, tear) plus GUI auto verification; record actual outputs.
- [ ] **Step 3:** Write ADR-018 and report with PASS/FAIL/BLOCKED/NOT RUN (Linux GUI NOT RUN, model workspace/editor/scene editing later, optics/vehicle uncalibrated, A11/A12 BLOCKED, interactive mouse/keyboard manual path limited to same session API + auto verification).
- [ ] **Step 4:** Update README status/build instructions/tests count and docs index; run doc gates; commit `docs(workbench-ui): document graphical workbench and verification`; push to `origin/main`.
