# Formal Renderer & Observation Chain Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Promote the raylib render PoC into an optional formal renderer module that renders the four required views from immutable `WorldSnapshot` values and delivers observation `Frame`s through a virtual display + screen-capture camera chain with experimental fog optics.

**Architecture:** Pure, CPU-testable view/fog/screen-camera models live in `fogrescue_core` (`render_model`, `fog`, `screen_camera`). A new optional `FogRescue::Render` library hides raylib behind a PIMPL `WorldRenderer` API and provides `RenderObservationSource` to schedule display refreshes and captures from simulation time. Existing demos migrate to the formal module; the default build/CI remains raylib-free.

**Tech Stack:** C++20, CMake + Ninja, raylib 5.5 via FetchContent (optional), existing dependency-free test harness (`tests/check.hpp`), Python + OpenCV verification scripts.

---

## File Structure

- Create `include/fogrescue/core/render_model.hpp`, `src/core/render_model.cpp` — view kinds, entity visibility, view capability flags.
- Create `include/fogrescue/core/fog.hpp`, `src/core/fog.cpp` — fog optical path/transmittance/color attenuation.
- Create `include/fogrescue/core/screen_camera.hpp`, `src/core/screen_camera.cpp` — display refresh schedule, display composition, rolling-shutter/exposure/distortion screen capture.
- Create `tests/test_render_model.cpp`, `tests/test_fog.cpp`, `tests/test_screen_camera.cpp`.
- Create `include/fogrescue/render/renderer.hpp`, `src/renderer/world_renderer.cpp` — world renderer PIMPL + raylib backend.
- Create `include/fogrescue/render/observation_source.hpp`, `src/renderer/observation_source.cpp` — refresh/capture scheduler.
- Create `src/renderer/CMakeLists.txt` — optional `FogRescue::Render`, raylib FetchContent, stage demo target.
- Create `poc/render_poc/render_stage_demo.cpp`, `tools/poc/verify_render_stage.py`.
- Modify `CMakeLists.txt`, `src/core/CMakeLists.txt`, `tests/CMakeLists.txt`, `poc/render_poc/CMakeLists.txt`, `poc/render_poc/closed_loop_demo.cpp`, `tools/poc/verify_closed_loop.py` (if needed).
- Create `docs/adr/017-formal-renderer-observation-chain.md`, `docs/reports/2026-12-14-formal-renderer-observation-chain.md`; update `README.md`, `docs/README.md`.

### Task 1: Core view model

**Files:**
- Create: `include/fogrescue/core/render_model.hpp`
- Create: `src/core/render_model.cpp`
- Test: `tests/test_render_model.cpp`
- Modify: `src/core/CMakeLists.txt`, `tests/CMakeLists.txt`

- [ ] **Step 1: Write the failing test** with `FOGRE_CHECK` assertions:
  - `kDeveloper` shows entity with `visible=true, observation_visible=false`.
  - `kReferee` shows `visible=true` entity and hides `visible=false`.
  - `kCompetitionDisplay`/`kVehicleCamera` show only `visible && observation_visible`.
  - `view_allows_debug_overlay(kDeveloper)==true`, all others false.
  - `view_applies_fog_optics(kCompetitionDisplay/kVehicleCamera)==true`, others false.
  - `view_is_algorithm_input` true only for competition display and vehicle camera.
- [ ] **Step 2: Run failing build** (`pwsh -NoProfile -File tools/build.ps1`) and observe missing symbol/compile failure.
- [ ] **Step 3: Implement** `ViewKind` (uint8_t values 1–4), `view_kind_name`, `entity_visible_in_view`, `view_allows_debug_overlay`, `view_applies_fog_optics`, `view_is_algorithm_input`.
- [ ] **Step 4: Rebuild + run `ctest --preset windows-msvc-debug -R core.render_model`**, expect PASS.
- [ ] **Step 5: Commit** `feat(core): add render view model and visibility rules`.

### Task 2: Core fog optics

**Files:**
- Create: `include/fogrescue/core/fog.hpp`
- Create: `src/core/fog.cpp`
- Test: `tests/test_fog.cpp`
- Modify: `src/core/CMakeLists.txt`, `tests/CMakeLists.txt`

- [ ] **Step 1: Write the failing test** covering:
  - Ray-box segment through unit box returns 2.0 m path; miss returns 0; origin inside returns exit distance; origin==target returns 0.
  - `compute_fog_attenuation` with no fog entities returns `transmittance==1.0`, `obscured==false`.
  - With one fog zone box between camera and target: `optical_path_m` equals analytic path, `transmittance == exp(-density*path)`, `obscured` matches threshold.
  - `max_path_m` clamps accumulated path; overlapping zones accumulate path.
  - `apply_fog_to_color` at t=1 returns original, t=0 returns fog color, midpoint mixes and rounds deterministically.
  - Invalid config (negative density/threshold out of [0,1]/non-finite) throws `std::invalid_argument`.
- [ ] **Step 2: Run failing test.**
- [ ] **Step 3: Implement** `FogOpticalConfig`, `FogAttenuation`, `fog_ray_box_path_length` (slab algorithm, no division by zero), `compute_fog_attenuation` (world AABB from `kFogZone` `position_m`/`extent_m`, z from bottom to bottom+extent_z), `apply_fog_to_color`.
- [ ] **Step 4: Build + run `ctest -R core.fog`**, PASS.
- [ ] **Step 5: Commit** `feat(core): add experimental fog optical path model`.

### Task 3: Core screen camera and display model

**Files:**
- Create: `include/fogrescue/core/screen_camera.hpp`
- Create: `src/core/screen_camera.cpp`
- Test: `tests/test_screen_camera.cpp`
- Modify: `src/core/CMakeLists.txt`, `tests/CMakeLists.txt`

- [ ] **Step 1: Write failing tests** for:
  - `DisplayConfig` validation; `DisplayRefreshSchedule::latest_refresh_at_or_before` before phase returns `nullopt`, at/after phase returns floor-aligned refresh; `next_refresh_after`; integer no-drift over many intervals.
  - `compose_display_image` contain letterboxes a 4×2 source into 4×4 display with background rows and preserves source; fill stretches; output dimensions match display; invalid sizes throw.
  - `capture_screen_pixels`:
    - no distortion (`k1=k2=0`), `line_time_ns=0`, 1:1 display/capture returns exact pixels and gain 1 at reference exposure.
    - two display frames with refresh times: rows before second refresh sample first frame, rows at/after sample second frame; `tear_rows` records the boundary.
    - history not yet refreshed at row time sets `used_before_first_refresh=true` and uses earliest frame.
    - nonzero `k1` moves border pixels deterministically; center stays center; out-of-bounds fills background.
    - exposure gain clamps to `[min,max]`; `exposure_start_ns`/`completed_time_ns` correct.
    - invalid config (bad size/negative times/non-finite k/reference<=0/min>max/empty history/null pixels) throws.
- [ ] **Step 2: Run failing test.**
- [ ] **Step 3: Implement** headers/structs and functions with RGB8 row-major buffers, nearest/bilinear sampling as declared, clamp/wrap rules.
- [ ] **Step 4: Build + run `core.screen_camera`**, PASS.
- [ ] **Step 5: Commit** `feat(core): add virtual display and screen-capture camera model`.

### Task 4: Optional renderer module and CMake wiring

**Files:**
- Create: `include/fogrescue/render/renderer.hpp`
- Create: `src/renderer/world_renderer.cpp`
- Create: `src/renderer/CMakeLists.txt`
- Modify: `CMakeLists.txt`

- [ ] **Step 1:** Add root options `FOGRE_BUILD_RENDERER` (default OFF); if `FOGRE_BUILD_RENDER_POC=ON`, force renderer ON before `add_subdirectory`. Renderer CMake fetches raylib 5.5 with same settings as old `poc/render_poc/CMakeLists.txt`, creates `fogrescue_renderer` static lib aliasing `FogRescue::Render`, links PUBLIC `FogRescue::Core`, PRIVATE `raylib`, includes `${PROJECT_SOURCE_DIR}/include`, warnings-as-current-style.
- [ ] **Step 2:** Define header:
  - `RenderInitError`.
  - `RenderedImage` with view, width, height, pixels RGB8, `world_time_ns`, `camera_pose`, `debug_overlay`, `algorithm_input_allowed`, `optics_calibrated=false`, `frame_id`.
  - `RendererConfig` with view size/fov, developer/referee `CameraPose`, `VehicleCameraMount`, `DisplayConfig`, `ScreenCaptureCameraConfig`, `FogOpticalConfig`, optional `fog_zone_density_overrides`, `std::map<std::string,std::string>` `qr_assets`, hidden window size 64×64.
  - PIMPL `WorldRenderer`: ctor/dtor, `config()`, `render_view(snapshot, view, capture_time_ns, frame_id=0)`, `refresh_display(snapshot, refresh_time_ns)`, `capture_observation(frame_id, generation, exposure_start_ns)`, `latest_display_image()`, `latest_view_image(view)`, `display_history_size()`.
  - Free helpers `write_rgb8_png(path,width,height,span<const uint8_t>)` and `write_png(path, RenderedImage const&)`.
- [ ] **Step 3:** Implement with raylib hidden in `.cpp`:
  - Validate config (positive sizes/fov, valid QR asset paths). `SetTraceLogLevel(LOG_WARNING)`, `InitWindow(hidden_w, hidden_h, ...)`; check `IsWindowReady`, throw `RenderInitError` on failure; cleanup in destructor.
  - Load QR asset textures from PNG; verify every scene QR entity's label is present at render/first use, else throw `RenderInitError` with entity id/label; build per-entity plane models with proper world mapping `(x,y,z)->(x,z,-y)`, apply `yaw_rad` around raylib Y, `observation_visible`/view visibility via core rules, apply fog attenuation/omission in observation views using camera pose + entity center.
  - Use matrix stack (`rlPushMatrix/Translate/Rotate`) for yaw-aware boxes/cylinders/planes/QR signs. Developer view draws debug overlays (vehicle marker + camera frustum lines + hidden-entity highlight) that never appear in other views.
  - Use fixed `RenderTexture2D` per resolution; read back, flip vertical, convert to RGB8. Competition/vehicle views render at view size; competition display composes into display config size via `compose_display_image`; `refresh_display` pushes bounded history (max 4) and updates latest display image; `capture_observation` calls `capture_screen_pixels` and creates `Frame(1, frame_id, generation, exposure_start_ns, exposure_start_ns, kScreenCapture, ...)`.
- [ ] **Step 4:** Build with `-DFOGRE_BUILD_RENDERER=ON` (Windows) and ensure default build still passes.
- [ ] **Step 5:** Commit `feat(renderer): add formal optional raylib world renderer`.

### Task 5: Observation source scheduler

**Files:**
- Create: `include/fogrescue/render/observation_source.hpp`
- Create: `src/renderer/observation_source.cpp`
- Modify: `src/renderer/CMakeLists.txt`

- [ ] **Step 1:** Define `ObservationChainMode { kVirtualCamera, kScreenCapture }`, `RenderObservationSourceConfig { mode, capture_period_ns=20ms, capture_phase_ns=0, start_time_ns=0, optional<TimeNs> stop_time_ns }`.
- [ ] **Step 2:** Implement `RenderObservationSource(WorldRenderer&, config)`:
  - validate period>0, phase>=0, phase<period;
  - track `next_refresh_ns_` from display schedule first refresh >= start and `next_capture_ns_`;
  - `advance(snapshot, now_ns, generation) -> vector<Frame>` processes due refresh events before captures at equal timestamps using renderer methods, ignores captures >= stop, assigns increasing frame ids, tracks frames_generated, returns frames; `reset()` resets schedule/frame ids.
  - direct mode renders `kVehicleCamera` and creates `Frame(source=kVirtualCamera)` without debug overlay.
- [ ] **Step 3:** Build with renderer ON.
- [ ] **Step 4:** Commit `feat(renderer): add time-driven render observation source`.

### Task 6: Migrate closed-loop demo and add stage demo

**Files:**
- Modify: `poc/render_poc/closed_loop_demo.cpp`
- Modify: `poc/render_poc/CMakeLists.txt`
- Create: `poc/render_poc/render_stage_demo.cpp`
- Modify: `src/renderer/CMakeLists.txt`
- Create: `tools/poc/verify_render_stage.py`

- [ ] **Step 1:** Change `poc/render_poc/CMakeLists.txt` to remove its own FetchContent; `fogrescue_render_poc` still links raylib + Core; `fogrescue_closed_loop_demo` links `FogRescue::Render`, Core, Algorithms.
- [ ] **Step 2:** Rewrite `closed_loop_demo.cpp` without direct raylib usage:
  - configure renderer (720×540 view, developer/referee cameras, vehicle mount, display 720×540 refresh 20ms phase 0, capture 720×540 exposure 10ms, line_time 0, k1=k2=0, reference 10ms, qr asset from CLI label);
  - create `ObservationSource` full `kScreenCapture`, start 0, capture 20ms, stop 200ms; at t=0 and after each physics step call `advance(runtime.current_snapshot(), runtime.now_ns(), runtime.generation())`, submit each returned frame, save each frame PNG via `write_rgb8_png`, record pose trace row using frame id/time/current pose/camera pose.
  - Keep commands.csv/debug.txt format unchanged; print `vehicle_model=... calibrated=0 optics_calibrated=0` in summary.
- [ ] **Step 3:** Implement `render_stage_demo.cpp` usage `fogrescue_render_stage_demo <scene_json> <out_dir> [label=qr.png ...]`:
  - build `WorldSnapshot` from loaded scene and test pose (0.15,1.2,0), render developer/referee/vehicle_camera/competition_display at t=0, refresh display and capture at t=0, write five PNGs (`developer.png`, `referee.png`, `competition_display.png`, `vehicle_camera.png`, `capture_camera.png`) and `render_metadata.json` containing view metadata/resolution/time, display/capture params, `calibrated:false`, frame source; print summary with `optics_calibrated=0`. Return non-zero on missing QR assets or renderer failure.
- [ ] **Step 4:** Implement `tools/poc/verify_render_stage.py <out_dir>` checking: all five PNGs exist with fixed sizes; developer/referee/vehicle/competition/capture images differ appropriately; metadata says calibrated false and source `screen_capture`; QR decodes where expected (if asset passed); fog zone hides QR in observation when configured test scene used. Support optional expectations via args/flags used in report.
- [ ] **Step 5:** Commit `feat(renderer): migrate demos to formal render pipeline`.

### Task 7: Verification, docs and report

**Files:**
- Create: `docs/adr/017-formal-renderer-observation-chain.md`
- Create: `docs/reports/2026-12-14-formal-renderer-observation-chain.md`
- Modify: `README.md`, `docs/README.md`

- [ ] **Step 1:** Run default Windows build + all CTest (`pwsh -NoProfile -File tools/build.ps1`); run WSL sanitize preset (`pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize`); run `python tools/lint_cpp.py`, `uv run python tools/check_docs.py`, `uv run python tools/review/check_review_rules.py`.
- [ ] **Step 2:** Build renderer ON Windows:
  `cmake -S . -B build/render-poc -G Ninja -DCMAKE_BUILD_TYPE=Release -DFOGRE_BUILD_RENDER_POC=ON`
  `cmake --build build/render-poc`
  Generate QR asset, run closed_loop_demo and `verify_closed_loop.py`, run render_stage_demo and `verify_render_stage.py`. Also run stage demo at 320×240 and 800×600 window sizes? Renderer config uses hidden window size; add optional CLI flag `--window WxH` to stage demo for window-size independence check, compare output hashes via script or python command.
- [ ] **Step 3:** Record actual commands, outputs, PASS/FAIL/BLOCKED/NOT RUN in report; note Linux raylib rendering NOT RUN, optics uncalibrated, A11/A12 BLOCKED.
- [ ] **Step 4:** Write ADR-017 (append-only) and update docs index/README status; ensure `MANIFEST.json` baseline files untouched (`uv run python tools/verify_baseline.py`).
- [ ] **Step 5:** Commit docs (`docs(renderer): document formal renderer chain and verification`) and push to `origin/main`.
