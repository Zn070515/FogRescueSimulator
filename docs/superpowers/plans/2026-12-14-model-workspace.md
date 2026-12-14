# Model Workspace Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans or superpowers:subagent-driven-development. Steps use checkbox (`- [ ]`) syntax.

**Goal:** Add a real-inference Model Workspace page to the graphical workbench with ONNX/TFLite import, real results/timing, preprocessing preview, explicit error states and automated verification.

**Architecture:** Reuse `OnnxModelAlgorithm`/`TfliteModelAlgorithm` as the inference source of truth. Add `OnnxModelAlgorithm::last_classification()` for real probabilities. A private `ModelWorkspace` class in `src/workbench_ui` owns backend lifecycle, frame-bound results, tensor preview reconstruction and state JSON; `main.cpp` adds a second page with actions/textures and auto-mode export.

**Tech Stack:** C++20, raylib 5.5 optional, ONNX Runtime/LiteRT dynamic runtimes (not committed), nlohmann/json, CTest harness, Python verification.

---

### Task 1: Core/algorithm accessors and model profiles

**Files:** `include/fogrescue/algorithms/onnx_model_algorithm.hpp`, `src/algorithms/onnx_model_algorithm.cpp`, `tests/test_onnx_model_algorithm.cpp`, `config/models/tiny_tflite_classifier.json`, `tests/test_model_profile.cpp`

- [ ] Add `std::optional<ClassificationOutput> const& last_classification() const noexcept`, populate on successful classification step, clear at step start/on_reset/on error; test valid probabilities sum≈1, length labels, reset clears, mismatch/error clears.
- [ ] Add TFLite fixture profile JSON (schema version 2, id `tiny_tflite_classifier`, classification, input_name/output_name `"*"`, shape `[1,8,8,3]`, nhwc/rgb/nearest, scale 1/255, labels blue/red, threshold 0.5); extend `core.model_profile` to load it and assert fields.
- [ ] Build default Windows tests; commit.

### Task 2: ModelWorkspace implementation

**Files:** `src/workbench_ui/model_workspace.hpp/.cpp`, `src/workbench_ui/CMakeLists.txt`

- [ ] Define `ModelBackend { kNone, kOnnx, kTflite }`, `ModelWorkspaceConfig`, `ModelPreviewImage`, `ModelState`.
- [ ] Implement `reload()` with partial-config errors, profile loading, runtime lib path resolution passed in, ONNX detection unsupported error, TFLite/QNN etc errors; always cleanup old algorithm; state status not_configured/ready/error.
- [ ] Implement `run_on_frame(Frame const&)`: require ready/no frame error; time `on_step` wall; store texts/detections; ONNX read `last_classification()` probabilities; build tensor preview via `preprocess_frame` inverse (layout NCHW/NHWC, RGB/BGR un-swap, clamp); bind frame_id/generation; counts; exceptions -> error + clear result/preview.
- [ ] Implement `export_state_json()` with profile/tensor/runtime/result/preview fields and basenames/args (no secrets).
- [ ] Extend CMake target sources; build.

### Task 3: UI page integration

**Files:** `src/workbench_ui/main.cpp`, `src/workbench_ui/ui_canvas.hpp/.cpp` (if needed for wrapping/point texture filter)

- [ ] Add CLI `--model-backend`, `--model-profile`, `--model-path`, `--ort-library`, `--litert-library`, `--page=main|model`; env fallback; construct `ModelWorkspace` (even if unconfigured; never fail app for model errors).
- [ ] Add `UiState.page`, `model_auto_run`, model action flags (toggle_page/model_run/model_reload/model_toggle_auto), key M/F7/F8; main Controls `Model` button; model controls buttons.
- [ ] Add model page drawing: source observation panel with matched overlay/stale; preprocessed preview panel; model info panel with wrapped text/status; result panel with probabilities bars/detections/texts/timing; shared top/bottom bars.
- [ ] Add preview texture slot keyed by run token; upload before drawing; clear before CloseWindow; auto-run when new delivered frame and enabled; actions applied after EndDrawing.
- [ ] Auto mode `--page=model`: after steps call `workspace.reload()` then `run_on_frame(latest delivered)` if ready, save `model_state.json`, include model page in screenshot; write state even for error/not_configured.
- [ ] Build renderer+GUI; run real ONNX/TFLite fixtures manually; commit.

### Task 4: Verification script and docs

**Files:** `tools/poc/verify_model_workspace.py`, `docs/adr/019-model-workspace.md`, `docs/reports/2026-12-14-model-workspace.md`, `README.md`, `docs/README.md`

- [ ] Implement verification script with `--expect-status ready|error|not_configured`, `--expect-backend onnx|tflite`, `--screenshot`, --width/--height; checks screenshot, model_state and workbench_state consistency, frame binding/stale, probabilities sum for ONNX, texts/tensor metadata, wall_ms, preview dims, error/no-result rules.
- [ ] Run: ONNX classification ready (tiny_color_classifier + tests/models/tiny_color_classifier.onnx + ORT lib env), TFLite classification ready (tiny_tflite_classifier profile + tests/models/tiny_tflite_classifier.tflite + LiteRT lib env), error (missing model, unsupported ONNX detection profile), not_configured; inspect screenshots; verify main workbench auto suite still passes.
- [ ] Run default Windows CTest, WSL sanitizer, lint/format, docs/review/baseline gates; write ADR-019/report with PASS/FAIL/NOT RUN/BLOCKED; update README/docs; commit and push.
