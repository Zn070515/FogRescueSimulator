#!/usr/bin/env python3
"""Problem-review architecture gate for FogRescueSimulator.

Encodes recurring findings from design/code review reports into executable,
documented review rules grouped by category (causality, world, memory,
concurrency, control, numeric, isolation, ci). The gate complements the C++
safety lint and tests; it does not ban aggressive implementations, but requires
the consequences of deviations to be documented:

    // fogre-review: allow <rule-id[,rule-id...]>: <reason>

on the finding line or the immediately preceding line. All exceptions are
printed as REVIEWED and remain subject to CI/test/sanitizer review.

Usage:
    uv run --no-sync python tools/review/check_review_rules.py
    uv run --no-sync python tools/review/check_review_rules.py --list
    uv run --no-sync python tools/review/check_review_rules.py --category ci
    python tools/review/check_review_rules.py --json
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Callable, Iterable

ROOT = Path(__file__).resolve().parents[2]

CPP_EXTENSIONS = {".h", ".hh", ".hpp", ".hxx", ".c", ".cc", ".cpp", ".cxx"}
SOURCE_EXTENSIONS = CPP_EXTENSIONS
ALLOW_RE = re.compile(
    r"fogre-review:\s*allow\s+([a-z0-9_,-]+)\s*[:：-]\s*(\S.*)$", re.IGNORECASE
)


@dataclass(frozen=True)
class Finding:
    rule_id: str
    path: str
    message: str
    line: int = 0
    source_line: str = ""
    remediation: str = ""

    def location(self) -> str:
        return f"{self.path}:{self.line}" if self.line > 0 else self.path


@dataclass(frozen=True)
class ReviewRule:
    rule_id: str
    category: str
    severity: str
    title: str
    description: str
    remediation: str
    check: Callable[["ReviewContext"], list[Finding]]


class ReviewContext:
    def __init__(self, root: Path) -> None:
        self.root = root
        self._source_cache: dict[str, tuple[str, str]] = {}

    def path(self, relative: str) -> Path:
        return self.root / relative

    def read(self, relative: str) -> str | None:
        path = self.path(relative)
        if not path.is_file():
            return None
        return path.read_text(encoding="utf-8", errors="replace")

    def raw_lines(self, relative: str) -> list[str]:
        text = self.read(relative)
        return [] if text is None else text.splitlines()

    def stripped(self, relative: str) -> tuple[str, str]:
        """Returns (raw, code_without_comments_or_strings) for C/C++ files."""
        cached = self._source_cache.get(relative)
        if cached is not None:
            return cached
        raw = self.read(relative)
        if raw is None:
            raw = ""
        stripped = strip_cpp_comments_and_strings(raw)
        self._source_cache[relative] = (raw, stripped)
        return raw, stripped


def strip_cpp_comments_and_strings(text: str) -> str:
    """Replaces comments and string/char literals with spaces, keeping newlines."""
    out: list[str] = []
    i = 0
    n = len(text)
    while i < n:
        ch = text[i]
        nxt = text[i + 1] if i + 1 < n else ""
        if ch == "/" and nxt == "/":
            while i < n and text[i] != "\n":
                out.append(" ")
                i += 1
            continue
        if ch == "/" and nxt == "*":
            out.append("  ")
            i += 2
            while i < n and not (text[i] == "*" and i + 1 < n and text[i + 1] == "/"):
                out.append("\n" if text[i] == "\n" else " ")
                i += 1
            if i < n:
                out.append("  ")
                i += 2
            continue
        if ch in ('"', "'") or (ch == "R" and nxt == '"'):
            if ch == "R":
                j = i + 2
                delim_start = j
                while j < n and text[j] != "(" and text[j] != "\n":
                    j += 1
                if j < n and text[j] == "(":
                    delim = text[delim_start:j]
                    terminator = ")" + delim + '"'
                    end = text.find(terminator, j + 1)
                    end = (end + len(terminator)) if end != -1 else n
                    out.extend("\n" if text[k] == "\n" else " " for k in range(i, end))
                    i = end
                    continue
            quote = ch
            out.append(" ")
            i += 1
            while i < n:
                c = text[i]
                if c == "\\" and i + 1 < n:
                    out.append("  ")
                    i += 2
                    continue
                out.append("\n" if c == "\n" else " ")
                i += 1
                if c == quote:
                    break
            continue
        out.append(ch)
        i += 1
    return "".join(out)


def line_number(text: str, index: int) -> int:
    return text.count("\n", 0, max(index, 0)) + 1


def function_body(stripped: str, needle: str) -> tuple[str, int] | None:
    """Extracts a brace-balanced function body starting at `needle`."""
    index = stripped.find(needle)
    if index < 0:
        return None
    brace = stripped.find("{", index)
    if brace < 0:
        return None
    depth = 0
    for cursor in range(brace, len(stripped)):
        if stripped[cursor] == "{":
            depth += 1
        elif stripped[cursor] == "}":
            depth -= 1
            if depth == 0:
                return stripped[brace : cursor + 1], index
    return None


def finding(
    rule_id: str,
    path: str,
    message: str,
    context: ReviewContext | None = None,
    line: int = 0,
    remediation: str = "",
) -> Finding:
    source_line = ""
    if context is not None and line > 0:
        lines = context.raw_lines(path)
        if 0 < line <= len(lines):
            source_line = lines[line - 1].strip()
    return Finding(rule_id, path, message, line, source_line, remediation)


def allow_reason(context: ReviewContext, finding_item: Finding, rule_id: str) -> str | None:
    path = context.path(finding_item.path)
    if finding_item.line <= 0 or path.suffix.lower() not in SOURCE_EXTENSIONS:
        return None
    lines = context.raw_lines(finding_item.path)
    for candidate in (finding_item.line - 2, finding_item.line - 1):
        if 0 <= candidate < len(lines):
            match = ALLOW_RE.search(lines[candidate])
            if not match:
                continue
            reason = match.group(2).strip()
            if not reason:
                continue
            if rule_id.lower() in {item.strip().lower() for item in match.group(1).split(",")}:
                return reason
    return None


# ---------------------------------------------------------------------------
# Rule checks
# ---------------------------------------------------------------------------


def check_scene_world_membership(ctx: ReviewContext) -> list[Finding]:
    rule_id = "RA-001"
    findings: list[Finding] = []
    expected_layers = {
        "road": "virtual",
        "boundary": "virtual",
        "virtual_entity": "virtual",
        "qr_marker": "virtual",
        "sign": "virtual",
        "fog_zone": "virtual",
        "real_obstacle": "physical",
    }
    scenes = sorted(ctx.path("config/scenes").glob("*.json"))
    if not scenes:
        return [finding(rule_id, "config/scenes", "no scene JSON files found")]
    for scene_path in scenes:
        relative = scene_path.relative_to(ctx.root).as_posix()
        try:
            data = json.loads(scene_path.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError) as exc:
            findings.append(finding(rule_id, relative, f"invalid scene JSON: {exc}"))
            continue
        entities = data.get("entities")
        if not isinstance(entities, list):
            findings.append(finding(rule_id, relative, "entities must be an array"))
            continue
        for index, entity in enumerate(entities):
            if not isinstance(entity, dict):
                findings.append(
                    finding(rule_id, relative, f"entities[{index}] must be an object")
                )
                continue
            entity_id = entity.get("id", f"entities[{index}]")
            kind = entity.get("kind")
            layer = entity.get("layer")
            expected = expected_layers.get(kind)
            if expected is None:
                findings.append(
                    finding(rule_id, relative, f"{entity_id}: unknown entity kind {kind!r}")
                )
            elif layer != expected:
                findings.append(
                    finding(
                        rule_id,
                        relative,
                        f"{entity_id}: kind '{kind}' must belong to layer '{expected}' "
                        f"(found '{layer}')",
                    )
                )
            if entity.get("collidable") is True and layer != "physical":
                findings.append(
                    finding(
                        rule_id,
                        relative,
                        f"{entity_id}: physical collidable=true is only allowed in "
                        "the physical world",
                    )
                )
            for field in (
                "collidable",
                "virtual_collidable",
                "visible",
                "observation_visible",
                "sensor_visible",
            ):
                if field in entity and not isinstance(entity[field], bool):
                    findings.append(
                        finding(
                            rule_id,
                            relative,
                            f"{entity_id}: '{field}' must be a boolean",
                        )
                    )
            if kind == "qr_marker" and not entity.get("label"):
                findings.append(
                    finding(rule_id, relative, f"{entity_id}: qr_marker requires label")
                )
    return findings


def check_runtime_bounded_history(ctx: ReviewContext) -> list[Finding]:
    rule_id = "RA-002"
    findings: list[Finding] = []
    header_path = "include/fogrescue/core/runtime.hpp"
    header = ctx.read(header_path)
    if header is None:
        return [finding(rule_id, header_path, "runtime header missing")]
    for token in (
        "struct RuntimeHistoryConfig",
        "max_observations",
        "max_observation_bytes",
        "max_debug_outputs",
        "max_algorithm_timings",
        "max_effective_commands",
        "max_collision_events",
        "max_errors",
        "RuntimeEventCallbacks",
    ):
        if token not in header:
            findings.append(finding(rule_id, header_path, f"missing bounded-history contract: {token}"))

    cpp_path = "src/core/runtime.cpp"
    raw, stripped = ctx.stripped(cpp_path)
    if not raw:
        findings.append(finding(rule_id, cpp_path, "runtime implementation missing"))
    else:
        bounded_vectors = (
            "delivered_observations_",
            "debug_outputs_",
            "effective_commands_",
            "algorithm_timings_",
            "errors_",
        )
        pattern = re.compile(
            r"\b(" + "|".join(re.escape(name) for name in bounded_vectors) + r")\s*\.\s*push_back\s*\("
        )
        for line_no, code_line in enumerate(stripped.splitlines(), start=1):
            if pattern.search(code_line):
                findings.append(
                    finding(
                        rule_id,
                        cpp_path,
                        "runtime history must be appended through push_bounded (bounded capacity)",
                        ctx,
                        line_no,
                    )
                )
        if stripped.count("push_bounded(") < 4:
            findings.append(
                finding(
                    rule_id,
                    cpp_path,
                    "expected bounded push helper usage for observations/debug/timing/commands/errors",
                )
            )

    mission_cpp_path = "src/core/mission.cpp"
    mission_raw, mission_stripped = ctx.stripped(mission_cpp_path)
    mission_header = ctx.read("include/fogrescue/core/mission.hpp") or ""
    if "max_retained_events" not in mission_header:
        findings.append(
            finding(rule_id, "include/fogrescue/core/mission.hpp", "mission event retention must be bounded")
        )
    if mission_raw and "max_retained_events_" not in mission_stripped:
        findings.append(finding(rule_id, mission_cpp_path, "mission retained-event limit missing"))
    return findings


def check_causality_transaction(ctx: ReviewContext) -> list[Finding]:
    rule_id = "RA-003"
    path = "src/core/runtime.cpp"
    raw, stripped = ctx.stripped(path)
    if not raw:
        return [finding(rule_id, path, "runtime implementation missing")]
    body = function_body(stripped, "SimulationRuntime::step_physics()")
    if body is None:
        return [finding(rule_id, path, "SimulationRuntime::step_physics body not found")]
    code, index = body
    line_no = line_number(stripped, index)
    positions = {
        "vehicle_integration": code.find("vehicle_->step("),
        "state_commit": code.find("session_.step_physics_with_state("),
        "observation_delivery": code.find("poll_delivered("),
        "command_collection": code.find("collect_effective("),
    }
    missing = [name for name, pos in positions.items() if pos < 0]
    if missing:
        return [
            finding(
                rule_id,
                path,
                "step transaction missing stage(s): " + ", ".join(missing),
                ctx,
                line_no,
            )
        ]
    if not (
        positions["vehicle_integration"]
        < positions["state_commit"]
        < positions["observation_delivery"]
        < positions["command_collection"]
    ):
        return [
            finding(
                rule_id,
                path,
                "step order must integrate vehicle with previous command, commit state, "
                "then process due observations/commands for the next interval",
                ctx,
                line_no,
            )
        ]
    if code.count("vehicle_->step(") != 1:
        return [
            finding(
                rule_id,
                path,
                "vehicle integration must happen once per step before state commit",
                ctx,
                line_no,
            )
        ]
    session_header = ctx.read("include/fogrescue/core/session.hpp") or ""
    if "step_physics_with_state" not in session_header:
        return [
            finding(
                rule_id,
                "include/fogrescue/core/session.hpp",
                "atomic session state commit API step_physics_with_state missing",
            )
        ]
    return []


def check_control_safety(ctx: ReviewContext) -> list[Finding]:
    rule_id = "RA-004"
    findings: list[Finding] = []
    cc_path = "src/core/command_channel.cpp"
    raw, stripped = ctx.stripped(cc_path)
    if not raw:
        return [finding(rule_id, cc_path, "command channel implementation missing")]
    submit = function_body(stripped, "CommandChannel::submit(")
    collect = function_body(stripped, "CommandChannel::collect_effective(")
    if submit is None or collect is None:
        return [finding(rule_id, cc_path, "CommandChannel submit/collect functions missing")]
    submit_code, submit_index = submit
    collect_code, collect_index = collect
    submit_normalized = re.sub(r"\s+", "", submit_code)
    collect_normalized = re.sub(r"\s+", "", collect_code)
    submit_line = line_number(stripped, submit_index)
    collect_line = line_number(stripped, collect_index)

    if "std::isfinite(draft.speed_mps)" not in submit_normalized or (
        "std::isfinite(draft.steering_value)" not in submit_normalized
    ):
        findings.append(
            finding(
                rule_id,
                cc_path,
                "command submit must reject non-finite speed/steering values",
                ctx,
                submit_line,
            )
        )
    if "kInvalidCommand" not in submit_code or "invalid_rejected_count_" not in submit_code:
        findings.append(
            finding(
                rule_id,
                cc_path,
                "command submit must count/reject invalid commands explicitly",
                ctx,
                submit_line,
            )
        )
    if "out_of_order_rejected_count_" not in collect_code or "last_delivered_sequence_" not in collect_code:
        findings.append(
            finding(
                rule_id,
                cc_path,
                "delivered commands must reject older out-of-order sequences",
                ctx,
                collect_line,
            )
        )
    if (
        "noise_model_.on_command_update(draft.speed_mps,draft.steering_kind,draft.steering_value)"
        not in collect_normalized
    ):
        findings.append(
            finding(
                rule_id,
                cc_path,
                "noise model must receive SteeringKind so steering units never mix",
                ctx,
                collect_line,
            )
        )

    random_header = ctx.read("include/fogrescue/core/random.hpp") or ""
    for field in (
        "steering_sigma_rad",
        "steering_sigma_yaw_rate_rad_per_s",
        "steering_sigma_servo_shaft_rad",
    ):
        if field not in random_header:
            findings.append(
                finding(
                    rule_id,
                    "include/fogrescue/core/random.hpp",
                    f"CommandNoiseConfig must declare unit-specific steering noise field {field}",
                )
            )
    random_path = "src/core/random.cpp"
    _, random_stripped = ctx.stripped(random_path)
    for token in ("SteeringKind::kFrontWheelRad", "SteeringKind::kYawRateRadPerS", "SteeringKind::kServoShafRad"):
        if token not in random_stripped:
            findings.append(
                finding(
                    rule_id,
                    random_path,
                    f"steering noise selection must handle {token}",
                )
            )

    runtime_path = "src/core/runtime.cpp"
    _, runtime_stripped = ctx.stripped(runtime_path)
    submit_cmd = function_body(runtime_stripped, "SimulationRuntime::submit_command(")
    if submit_cmd is None or "kInvalidCommand" not in submit_cmd[0]:
        findings.append(
            finding(
                rule_id,
                runtime_path,
                "runtime submit_command must handle invalid command rejection and record error",
            )
        )
    return findings


def check_time_and_mission_overflow(ctx: ReviewContext) -> list[Finding]:
    rule_id = "RA-005"
    findings: list[Finding] = []
    time_path = "src/core/time.cpp"
    _, time_stripped = ctx.stripped(time_path)
    for needle in ("SimClock::step(", "SimClock::advance_to("):
        body = function_body(time_stripped, needle)
        if body is None:
            findings.append(finding(rule_id, time_path, f"{needle} missing"))
        elif "overflow_error" not in body[0] and "checked_add_time" not in body[0]:
            findings.append(
                finding(
                    rule_id,
                    time_path,
                    f"{needle} must check timestamp/step overflow",
                    ctx,
                    line_number(time_stripped, body[1]),
                )
            )
    now_body = function_body(time_stripped, "SimClock::now_ns()")
    if now_body is not None and "step_count_" in now_body[0]:
        findings.append(
            finding(
                rule_id,
                time_path,
                "SimClock::now_ns must return checked current time, not multiply unchecked step_count",
                ctx,
                line_number(time_stripped, now_body[1]),
            )
        )
    mission_path = "src/core/mission.cpp"
    raw, stripped = ctx.stripped(mission_path)
    if not raw:
        findings.append(finding(rule_id, mission_path, "mission implementation missing"))
    else:
        if "mission timeout timestamp overflow" not in raw:
            findings.append(
                finding(rule_id, mission_path, "mission timeout initialization must check overflow")
            )
        if "static_cast<std::uint64_t>(now_ns)" not in stripped:
            findings.append(
                finding(rule_id, mission_path, "mission stay duration must use overflow-safe difference")
            )
    return findings


def check_hot_reload_sync(ctx: ReviewContext) -> list[Finding]:
    rule_id = "RA-006"
    path = "src/core/dynamic_algorithm.cpp"
    raw, stripped = ctx.stripped(path)
    if not raw:
        return [finding(rule_id, path, "dynamic algorithm implementation missing")]
    findings: list[Finding] = []
    if "std::mutex" not in stripped or "std::lock_guard<std::mutex>" not in stripped:
        findings.append(finding(rule_id, path, "DynamicAlgorithm must guard lifecycle callbacks with a mutex"))
    for needle in (
        "DynamicAlgorithm::on_init(",
        "DynamicAlgorithm::on_step(",
        "DynamicAlgorithm::on_reset(",
        "DynamicAlgorithm::on_shutdown(",
        "DynamicAlgorithm::reload(",
        "DynamicAlgorithm::library_path(",
    ):
        body = function_body(stripped, needle)
        if body is None:
            findings.append(finding(rule_id, path, f"function not found: {needle}"))
        elif "lock_guard" not in body[0]:
            findings.append(
                finding(
                    rule_id,
                    path,
                    f"{needle} must hold the lifecycle mutex (hot reload must not unload while executing)",
                    ctx,
                    line_number(stripped, body[1]),
                )
            )
    header = ctx.read("include/fogrescue/core/dynamic_algorithm.hpp") or ""
    if "auto library_path() const -> std::filesystem::path;" not in header:
        findings.append(
            finding(
                rule_id,
                "include/fogrescue/core/dynamic_algorithm.hpp",
                "library_path() must return a copy (safe under concurrent reload)",
            )
        )
    return findings


def check_model_numeric_safety(ctx: ReviewContext) -> list[Finding]:
    rule_id = "RA-007"
    findings: list[Finding] = []
    path = "src/algorithms/tflite_model_algorithm.cpp"
    raw, stripped = ctx.stripped(path)
    if not raw:
        findings.append(finding(rule_id, path, "TFLite algorithm implementation missing"))
    else:
        normalized = re.sub(r"\s+", "", stripped)
        if "std::llround(std::clamp(scaled,-128.0,127.0))" not in normalized:
            findings.append(
                finding(
                    rule_id,
                    path,
                    "int8 quantization must clamp in floating point before llround",
                )
            )
        if "std::llround(std::clamp(scaled,0.0,255.0))" not in normalized:
            findings.append(
                finding(
                    rule_id,
                    path,
                    "uint8 quantization must clamp in floating point before llround",
                )
            )
        for required in (
            "model produced non-finite classification logits",
            "model produced non-finite detection output values",
        ):
            if required not in raw:
                findings.append(finding(rule_id, path, f"missing finite-output guard: {required}"))
        for line_no, code_line in enumerate(stripped.splitlines(), start=1):
            if re.search(r"llround\s*\(\s*scaled\s*\)", code_line):
                findings.append(
                    finding(
                        rule_id,
                        path,
                        "llround(scaled) without clamping may overflow before saturation",
                        ctx,
                        line_no,
                    )
                )
    detection_path = "src/core/detection.cpp"
    detection_raw, _ = ctx.stripped(detection_path)
    if "YOLO raw output contains non-finite value" not in detection_raw:
        findings.append(
            finding(
                rule_id,
                detection_path,
                "YOLO decode must reject non-finite raw model outputs",
            )
        )
    return findings


def check_observation_isolation(ctx: ReviewContext) -> list[Finding]:
    rule_id = "RA-008"
    findings: list[Finding] = []
    files: list[Path] = []
    for directory in ("include/fogrescue/algorithms", "src/algorithms"):
        base = ctx.path(directory)
        if base.is_dir():
            files.extend(sorted(base.rglob("*")))
    c_api = ctx.path("include/fogrescue/c_api/fogrescue_algorithm.h")
    if c_api.is_file():
        files.append(c_api)
    forbidden = [
        (re.compile(r"\bSceneDefinition\b"), "scene ground-truth definition"),
        (re.compile(r"\bEntityDefinition\b"), "scene entity ground truth"),
        (re.compile(r"\bWorldState\b"), "world state ground truth"),
        (re.compile(r"\bWorldSnapshot\b"), "world snapshot ground truth"),
        (re.compile(r"\bcurrent_snapshot\s*\("), "runtime world snapshot access"),
        (re.compile(r"\bfind_entity\s*\("), "scene entity lookup"),
        (re.compile(r"\bmission_engine\s*\("), "mission engine truth access"),
        (re.compile(r"\bdelivered_observations\s*\("), "runtime observation log access"),
    ]
    for file_path in files:
        if not file_path.is_file() or file_path.suffix.lower() not in CPP_EXTENSIONS:
            continue
        relative = file_path.relative_to(ctx.root).as_posix()
        _, stripped = ctx.stripped(relative)
        for line_no, code_line in enumerate(stripped.splitlines(), start=1):
            for pattern, description in forbidden:
                if pattern.search(code_line):
                    findings.append(
                        finding(
                            rule_id,
                            relative,
                            f"algorithm boundary must not access {description}",
                            ctx,
                            line_no,
                        )
                    )
    runtime_header = ctx.read("include/fogrescue/core/runtime.hpp") or ""
    if not re.search(r"virtual\s+auto\s+on_init\s*\(\s*\)\s*->\s*AlgorithmStatus", runtime_header):
        findings.append(
            finding(
                rule_id,
                "include/fogrescue/core/runtime.hpp",
                "IAlgorithm::on_init must not accept scene/world truth arguments",
            )
        )
    return findings


def check_ci_workflow_policy(ctx: ReviewContext) -> list[Finding]:
    rule_id = "RA-009"
    findings: list[Finding] = []
    workflows_dir = ctx.path(".github/workflows")
    if not workflows_dir.is_dir():
        return [finding(rule_id, ".github/workflows", "workflows directory missing")]
    workflows = sorted(
        path for path in workflows_dir.iterdir() if path.suffix in {".yml", ".yaml"}
    )
    if not workflows:
        return [finding(rule_id, ".github/workflows", "no workflow files found")]
    uses_re = re.compile(r"^\s*(?:-\s*)?uses:\s*(\S+)(.*)$")
    for workflow in workflows:
        relative = workflow.relative_to(ctx.root).as_posix()
        lines = workflow.read_text(encoding="utf-8", errors="replace").splitlines()
        text = "\n".join(lines)
        for line_no, line in enumerate(lines, start=1):
            match = uses_re.match(line)
            if not match:
                continue
            target = match.group(1)
            if target.startswith("./"):
                continue
            if not re.match(r"^[^@\s]+@[0-9a-f]{40}$", target):
                findings.append(
                    finding(
                        rule_id,
                        relative,
                        f"action must be pinned to a full 40-char SHA: {target}",
                        ctx,
                        line_no,
                    )
                )
            elif not re.search(r"#\s*v\S+", match.group(2)):
                findings.append(
                    finding(
                        rule_id,
                        relative,
                        f"pinned action needs a version comment (# v...): {target}",
                        ctx,
                        line_no,
                    )
                )
        if not any(re.match(r"^permissions\s*:", line) for line in lines):
            findings.append(finding(rule_id, relative, "workflow must declare top-level permissions"))
        if "pull_request_target" in text:
            findings.append(
                finding(rule_id, relative, "pull_request_target is forbidden for this repository")
            )
        if "concurrency:" not in text or "github.workflow" not in text:
            findings.append(
                finding(
                    rule_id,
                    relative,
                    "workflow must define concurrency grouped by github.workflow",
                )
            )
        # Parse top-level jobs and require timeout-minutes in every job.
        jobs_lines: list[tuple[str, int, list[str]]] = []
        in_jobs = False
        current_name = ""
        current_start = 0
        current_lines: list[str] = []
        for idx, line in enumerate(lines, start=1):
            if re.match(r"^jobs\s*:\s*$", line):
                in_jobs = True
                continue
            if not in_jobs:
                continue
            if re.match(r"^\S", line):
                if current_name:
                    jobs_lines.append((current_name, current_start, current_lines))
                    current_name = ""
                    current_lines = []
                in_jobs = False
                continue
            job_match = re.match(r"^  ([A-Za-z0-9_-]+)\s*:\s*$", line)
            if job_match:
                if current_name:
                    jobs_lines.append((current_name, current_start, current_lines))
                current_name = job_match.group(1)
                current_start = idx
                current_lines = []
            elif current_name:
                current_lines.append(line)
        if current_name:
            jobs_lines.append((current_name, current_start, current_lines))
        if not jobs_lines:
            findings.append(finding(rule_id, relative, "no jobs found"))
        for job_name, start_line, job_lines in jobs_lines:
            if not any(re.match(r"^    timeout-minutes:\s*\d+\s*$", line) for line in job_lines):
                findings.append(
                    finding(
                        rule_id,
                        relative,
                        f"job '{job_name}' must set timeout-minutes",
                        ctx,
                        start_line,
                    )
                )
        if workflow.name == "ci.yml":
            if "workflow_call:" not in text:
                findings.append(finding(rule_id, relative, "ci.yml must remain workflow_call reusable"))
            if "tools/review/check_review_rules.py" not in text:
                findings.append(
                    finding(rule_id, relative, "ci.yml must run the review architecture gate")
                )
        if workflow.name == "workflow-lint.yml":
            if "tools/review/check_review_rules.py" not in text or "--category ci" not in text:
                findings.append(
                    finding(
                        rule_id,
                        relative,
                        "workflow-lint.yml must run review architecture --category ci",
                    )
                )
            if "actionlint@v" not in text:
                findings.append(
                    finding(rule_id, relative, "workflow-lint.yml must pin actionlint version")
                )
    return findings


def check_workflow_security_hardening(ctx: ReviewContext) -> list[Finding]:
    rule_id = "RA-012"
    findings: list[Finding] = []
    workflows_dir = ctx.path(".github/workflows")
    if not workflows_dir.is_dir():
        return [finding(rule_id, ".github/workflows", "workflows directory missing")]
    workflows = sorted(
        path for path in workflows_dir.iterdir() if path.suffix in {".yml", ".yaml"}
    )
    untrusted_re = re.compile(
        r"\$\{\{\s*(?:github\.event\.[A-Za-z0-9_]+|github\.head_ref|github\.ref_name|inputs\.[A-Za-z0-9_]+)"
    )
    for workflow in workflows:
        relative = workflow.relative_to(ctx.root).as_posix()
        lines = workflow.read_text(encoding="utf-8", errors="replace").splitlines()
        for line_no, line in enumerate(lines, start=1):
            if re.search(r"\buses:\s*actions/checkout@", line):
                indent = len(line) - len(line.lstrip())
                persisted = False
                for follow in lines[line_no : line_no + 15]:
                    if re.match(r"^\s*-\s+", follow) and (
                        len(follow) - len(follow.lstrip())
                    ) <= indent:
                        break
                    if re.match(r"^\s+persist-credentials:\s*false\s*$", follow):
                        persisted = True
                        break
                if not persisted:
                    findings.append(
                        finding(
                            rule_id,
                            relative,
                            "actions/checkout must set persist-credentials: false",
                            ctx,
                            line_no,
                        )
                    )
            if re.match(r"^\s*permissions:\s*write-all\s*$", line):
                findings.append(
                    finding(
                        rule_id,
                        relative,
                        "permissions: write-all is forbidden",
                        ctx,
                        line_no,
                    )
                )
            permission_match = re.match(r"^\s*([a-z-]+):\s*write\s*$", line)
            if permission_match and permission_match.group(1) != "security-events":
                findings.append(
                    finding(
                        rule_id,
                        relative,
                        f"write permission '{permission_match.group(1)}: write' is not allowed; "
                        "keep read-only permissions (only security-events: write is allowed "
                        "for CodeQL)",
                        ctx,
                        line_no,
                    )
                )
            if re.match(r"^\s*runs-on:\s*ubuntu-latest\s*$", line):
                findings.append(
                    finding(
                        rule_id,
                        relative,
                        "pin runner to ubuntu-24.04 instead of ubuntu-latest",
                        ctx,
                        line_no,
                    )
                )

        in_run_block = False
        run_indent = 0
        for line_no, line in enumerate(lines, start=1):
            stripped = line.strip()
            indent = len(line) - len(line.lstrip())
            if re.match(r"^\s*run:\s*", line):
                in_run_block = True
                run_indent = indent
            elif in_run_block and stripped and not stripped.startswith("#"):
                if indent <= run_indent and not re.match(r"^\s*run:\s*", line):
                    in_run_block = False
            if in_run_block and untrusted_re.search(line):
                findings.append(
                    finding(
                        rule_id,
                        relative,
                        "untrusted expression interpolated directly in a run block; pass it "
                        "through an env variable instead",
                        ctx,
                        line_no,
                    )
                )
    return findings


def check_ci_test_gates(ctx: ReviewContext) -> list[Finding]:
    rule_id = "RA-013"
    findings: list[Finding] = []
    ci_path = ".github/workflows/ci.yml"
    ci_text = ctx.read(ci_path)
    if ci_text is None:
        return [finding(rule_id, ci_path, "ci.yml workflow missing")]
    ci_lines = ci_text.splitlines()
    for token, description in (
        ("windows-msvc-debug", "Windows MSVC Debug build/test job"),
        ("linux-gcc-debug", "Linux GCC Debug build/test job"),
        ("linux-gcc-release", "Linux GCC Release build/test job"),
        ("linux-gcc-sanitize", "Linux ASan/UBSan sanitizer job"),
        ("linux-gcc-coverage", "Linux gcov coverage job"),
        ("linux-gcc-tsan", "Linux ThreadSanitizer job"),
        ("linux-gcc-ubsan-release", "Linux optimized Release UBSan job"),
        ("tools/run_clang_tidy.py", "clang-tidy static analysis job"),
        ("linux-loongarch64-cross", "LoongArch64 cross-compilation job"),
        ("tools/check_arch_behavior.py", "cross-architecture behavior diff gate"),
        ("FOGRE_BUILD_FUZZERS=ON", "libFuzzer parser smoke job"),
        ("tests/fuzz_json.dict", "parser fuzzer dictionary"),
        ("build-windows-gui-release", "Windows renderer/GUI Release build job"),
        ("FOGRE_BUILD_WORKBENCH_GUI=ON", "GUI build job enables workbench GUI"),
        ("FOGRE_BUILD_RENDER_POC=ON", "GUI build job enables render demo targets"),
        ("tools/check_coverage.py", "coverage threshold gate"),
        ("--min-lines", "explicit coverage threshold"),
        ("--min-functions", "explicit function coverage threshold"),
        ("--min-file-lines", "explicit per-file line coverage threshold"),
        ("python -m compileall -q tools", "Python tool syntax check"),
        ("test_check_review_rules.py", "review rule self-tests"),
        ("test_check_coverage.py", "coverage gate self-tests"),
    ):
        if token not in ci_text:
            findings.append(finding(rule_id, ci_path, f"ci.yml missing {description}: {token}"))
    logical_commands: list[tuple[int, str]] = []
    command_buffer = ""
    command_start = 0
    for line_no, line in enumerate(ci_lines, start=1):
        stripped = line.rstrip()
        if not command_buffer:
            command_start = line_no
            command_buffer = stripped
        else:
            command_buffer += " " + stripped.strip()
        if stripped.endswith("\\") or stripped.endswith("`"):
            command_buffer = command_buffer[:-1].rstrip()
            continue
        logical_commands.append((command_start, command_buffer))
        command_buffer = ""
    if command_buffer:
        logical_commands.append((command_start, command_buffer))
    for line_no, command in logical_commands:
        if re.search(r"\bctest\b", command):
            if "--output-on-failure" not in command:
                findings.append(
                    finding(
                        rule_id,
                        ci_path,
                        "ctest must run with --output-on-failure",
                        ctx,
                        line_no,
                    )
                )
            if "--no-tests=error" not in command:
                findings.append(
                    finding(
                        rule_id,
                        ci_path,
                        "ctest must run with --no-tests=error (no silent empty test suite)",
                        ctx,
                        line_no,
                    )
                )
    lint_path = ".github/workflows/workflow-lint.yml"
    lint_text = ctx.read(lint_path)
    if lint_text is None:
        findings.append(finding(rule_id, lint_path, "workflow-lint.yml missing"))
    else:
        for token, description in (
            ("shellcheck", "shellcheck integration for actionlint"),
            ("-shellcheck=shellcheck", "actionlint shellcheck invocation"),
            ("actionlint@v1.7.7", "pinned actionlint version"),
            ("--category ci", "review workflow policy step"),
            ("test_check_review_rules.py", "review rule self-test step"),
        ):
            if token not in lint_text:
                findings.append(
                    finding(rule_id, lint_path, f"workflow-lint.yml missing {description}: {token}")
                )
    return findings


def check_workflow_least_privilege_hygiene(ctx: ReviewContext) -> list[Finding]:
    rule_id = "RA-014"
    findings: list[Finding] = []
    workflows_dir = ctx.path(".github/workflows")
    if not workflows_dir.is_dir():
        return [finding(rule_id, ".github/workflows", "workflows directory missing")]
    workflows = sorted(
        path for path in workflows_dir.iterdir() if path.suffix in {".yml", ".yaml"}
    )
    for workflow in workflows:
        relative = workflow.relative_to(ctx.root).as_posix()
        lines = workflow.read_text(encoding="utf-8", errors="replace").splitlines()
        if not any(re.match(r"^permissions:\s*\{\s*\}\s*$", line) for line in lines):
            findings.append(
                finding(
                    rule_id,
                    relative,
                    "workflow must default-deny top-level permissions with 'permissions: {}'",
                )
            )
        for line_no, line in enumerate(lines, start=1):
            if re.match(r"^\s*continue-on-error:\s*true\s*$", line):
                findings.append(
                    finding(
                        rule_id,
                        relative,
                        "continue-on-error: true is forbidden in CI gates",
                        ctx,
                        line_no,
                    )
                )
        jobs_lines: list[tuple[str, int, list[str]]] = []
        in_jobs = False
        current_name = ""
        current_start = 0
        current_lines: list[str] = []
        for idx, line in enumerate(lines, start=1):
            if re.match(r"^jobs\s*:\s*$", line):
                in_jobs = True
                continue
            if not in_jobs:
                continue
            if re.match(r"^\S", line):
                if current_name:
                    jobs_lines.append((current_name, current_start, current_lines))
                    current_name = ""
                    current_lines = []
                in_jobs = False
                continue
            job_match = re.match(r"^  ([A-Za-z0-9_-]+)\s*:\s*$", line)
            if job_match:
                if current_name:
                    jobs_lines.append((current_name, current_start, current_lines))
                current_name = job_match.group(1)
                current_start = idx
                current_lines = []
            elif current_name:
                current_lines.append(line)
        if current_name:
            jobs_lines.append((current_name, current_start, current_lines))
        for job_name, start_line, job_lines in jobs_lines:
            has_permissions = False
            for index, job_line in enumerate(job_lines):
                if not re.match(r"^    permissions:\s*$", job_line):
                    continue
                following = job_lines[index + 1] if index + 1 < len(job_lines) else ""
                if re.match(r"^      [a-z-]+:\s*(read|write|none)\s*$", following):
                    has_permissions = True
                    break
            if not has_permissions:
                findings.append(
                    finding(
                        rule_id,
                        relative,
                        f"job '{job_name}' must declare explicit least-privilege permissions",
                        ctx,
                        start_line,
                    )
                )
    return findings


def check_invariant_tests_present(ctx: ReviewContext) -> list[Finding]:
    rule_id = "RA-010"
    anchors: list[tuple[str, str, str]] = [
        ("tests/test_vehicle.cpp", "test_command_timing_boundaries", "causality timing boundary test"),
        ("tests/test_vehicle.cpp", "Zero-delay command effective", "zero-delay causality test"),
        ("tests/test_vehicle.cpp", "Same-timestamp multiple commands", "same-timestamp command test"),
        ("tests/test_vehicle.cpp", "NaN command is rejected", "invalid command world-safety test"),
        ("tests/test_vehicle.cpp", "test_vehicle_camera_mapping", "vehicle pose camera mapping test"),
        ("tests/test_workbench.cpp", "test_bounded_runtime_history", "bounded runtime history test"),
        ("tests/test_workbench.cpp", "test_world_mission_integration", "world mission integration test"),
        ("tests/test_workbench.cpp", "Session-generation aware replay", "cross-session replay test"),
        ("tests/test_dynamic_algorithm.cpp", "Concurrent on_step calls", "hot reload concurrency test"),
        ("tests/test_scene.cpp", "physical_collision()", "physical interaction semantics test"),
        ("tests/test_scene.cpp", "virtual_task_collision()", "virtual interaction semantics test"),
        ("tests/test_command_channel.cpp", "Invalid (NaN/Inf/unknown-kind) commands", "invalid command rejection test"),
        ("tests/test_command_channel.cpp", "Older-sequence commands", "out-of-order command test"),
        ("tests/test_algorithm_slot.cpp", "Failed replacement keeps the current backend untouched",
         "active algorithm slot failure fallback test"),
        ("tests/test_entity_dynamics.cpp", "Runtime commits entity states atomically each step",
         "dynamic entity runtime state test"),
        ("tests/test_sensors.cpp", "Runtime attaches sensor readings to ObservationBundle",
         "sensor observation bundle wiring test"),
        ("tests/test_localization.cpp",
         "measurement at t uses the true pose from t - latency",
         "localization historical-pose latency test"),
        ("tests/test_localization.cpp",
         "Runtime attaches delayed measurement to ObservationBundle without touching truth pose",
         "localization observation isolation test"),
        ("tests/test_workbench_logic.cpp", "one in-flight job is preserved",
         "latest-wins async workspace worker test"),
        ("tests/test_workbench_logic.cpp", "cancel_and_wait drops pending",
         "async workspace cancellation test"),
        ("tests/test_entity_dynamics.cpp", "Waypoint path modes: closed loop, ping-pong reversal",
         "dynamic entity waypoint path test"),
        ("tests/test_collision.cpp", "edge-triggered physical and virtual task interactions",
         "collision interaction semantics test"),
        ("tests/test_collision.cpp",
         "collision mission rules record", "collision mission/runtime integration test"),
        ("tests/test_mission.cpp", "Collision rules consume objective collision events",
         "mission collision rule test"),
        ("tests/test_workbench_logic.cpp", "an exception thrown by the task must not terminate",
         "async worker exception containment test"),
        ("tests/test_sensors.cpp", "Near-maximum timestamps saturate schedules",
         "sensor schedule overflow saturation test"),
        ("tests/test_localization.cpp", "Near-maximum timestamps saturate the sample schedule",
         "localization schedule overflow saturation test"),
        ("tests/test_model_profile.cpp", "Dimensions that narrow out of int range",
         "model profile narrowing guard test"),
        ("tests/test_c_algorithm_adapter.cpp", "Debug sink output is bounded per step",
         "C ABI debug sink bounds test"),
        ("tests/test_observation.cpp", "throws_overflow", "checked pixel-size overflow test"),
        ("tests/test_c_header.c", "must remain compatible with CAlgorithmAdapter",
         "C ABI field ordering test"),
        ("tests/fuzz_parsers.cpp", "LLVMFuzzerTestOneInput", "parser fuzz harness"),
        ("tests/behavior_probe.cpp", "probe_schema_version",
         "cross-architecture behavior probe"),
        ("tests/test_target_timing.cpp", "Runtime integration: deterministic target service delay",
         "target timing runtime scheduling test"),
        ("tests/test_target_timing.cpp", "Realtime deadline miss",
         "target timing realtime miss test"),
        ("tests/test_fog.cpp", "Pure geometric path through all fog zones",
         "fog zone geometric path test"),
        ("tests/test_sensors.cpp", "Virtual fog zones are competition/visual semantics",
         "physical atmospheric fog separation test"),
        ("tests/test_sensors.cpp", "Encoder integrates true per-physics-step wheel travel",
         "encoder physics-step integration test"),
        ("tests/test_workbench.cpp", "Ring-buffer policy keeps the newest events",
         "workbench event log ring-buffer overflow test"),
        ("tests/test_workbench.cpp", "Even after a full ring-buffer log",
         "workbench reset records session_reset after saturation test"),
        ("tests/test_workbench.cpp", "manifest_version", "experiment manifest v3 metadata test"),
        ("tests/test_workbench.cpp", "FRS-29: when the ring buffer evicts",
         "recording pixel budget reclamation test"),
        ("tests/test_workbench_logic.cpp", "Replay workspace: strict log loading",
         "replay workspace scrubbing/playback/frame preview test"),
        ("tests/test_workbench_logic.cpp", "FRS-34: replay timeline index",
         "replay chronological index sorting test"),
        ("tests/test_target_timing.cpp", "FRS-26: a later arrival",
         "target service causality ordering test"),
        ("tests/test_target_timing.cpp", "FRS-25: execution-service emulation",
         "stateful target execution service call-count test"),
        ("tests/test_target_timing.cpp", "FRS-32: a stale old-epoch async result",
         "stale epoch result target service isolation test"),
        ("tests/test_runtime_control.cpp", "FRS-27: virtual task/collision",
         "virtual frame pose contract and task pose source test"),
        ("tests/test_runtime_control.cpp", "FRS-28: fixed-period decision/control",
         "multi-rate independent decision/control task scheduling test"),
        ("tests/test_sensors.cpp", "FRS-31: explicit initial pose",
         "encoder initial-pose integration baseline test"),
        ("tests/test_render_observation_source.cpp", "FRS-30: missing/invalid localization policies",
         "localization missing/invalid pose policy test"),
        ("tests/test_demo_vision.cpp", "Workbench demo mode opts into an explicit safe stop",
         "demo vision stop on road loss test"),
        ("tests/test_sensors.cpp", "Latest-sample cache persists between sampling instants",
         "sensor latest-sample cache test"),
        ("tests/test_geometry.cpp", "Long thin boundary (2.8m x 0.05m)",
         "entity geometry collision consistency test"),
        ("tests/test_geometry.cpp", "Explicit PhysicalFrame -> VirtualFrame mapping",
         "physical-to-virtual transform test"),
        ("tests/test_render_observation_source.cpp",
         "Localization measurement drives competition display/vehicle camera pose",
         "localization drives competition render chain test"),
        ("tests/test_runtime_control.cpp", "Sensor-triggered algorithm scheduling without any camera frames",
         "multi-rate sensor-triggered algorithm test"),
        ("tests/test_runtime_control.cpp", "Controller epoch change discards queued old commands",
         "algorithm epoch and control handoff test"),
        ("tests/test_dynamic_algorithm.cpp", "C ABI v2 plugin: sensor observations reach plugins",
         "C ABI v2 plugin sensor observation test"),
        ("tests/test_c_algorithm_adapter.cpp", "C ABI v2 multi-sensor translation",
         "C ABI v2 adapter sensor translation test"),
        ("tests/test_runtime_async.cpp", "Results completing while paused remain isolated until resume",
         "async pause isolation test"),
        ("tests/test_mission.cpp", "Retained event history is bounded", "bounded mission history test"),
        ("tests/test_time.cpp", "Timestamp overflow is detected", "clock overflow test"),
        ("tests/test_random.cpp", "Steering noise is unit-aware", "steering unit noise test"),
        ("tests/test_detection.cpp", "Non-finite raw model output is rejected", "non-finite decode test"),
    ]
    findings: list[Finding] = []
    for path, needle, description in anchors:
        text = ctx.read(path)
        if text is None:
            findings.append(finding(rule_id, path, f"missing invariant test file ({description})"))
        elif needle not in text:
            findings.append(finding(rule_id, path, f"missing {description}: '{needle}'"))
    return findings


def check_audit_invariants(ctx: ReviewContext) -> list[Finding]:
    rule_id = "RA-015"
    findings: list[Finding] = []
    # Abstract previous and current audit findings (FRS-39..FRS-61) into
    # permanent regression anchors and structural guards.
    frs_anchors: dict[int, str] = {
        39: "tests/test_resimulation.cpp",
        40: "tests/test_resimulation.cpp",
        41: "tests/test_workbench.cpp",
        42: "tests/test_frame_store.cpp",
        43: "tests/test_frame_store.cpp",
        44: "tests/test_runtime_async.cpp",
        45: "tests/test_target_timing.cpp",
        46: "tests/test_runtime_async.cpp",
        47: "tests/test_mission.cpp",
        48: "tests/test_video_export_cli.cpp",
        49: "tests/test_video_export_cli.cpp",
        50: "tests/test_video_export.cpp",
        51: "tests/fuzz_parsers.cpp",
        52: "tests/test_video_export.cpp",
        53: "tests/test_resimulation.cpp",
        54: "tests/test_resimulation.cpp",
        55: "tests/test_resimulation.cpp",
        56: "tests/test_resimulation.cpp",
        57: "tests/test_frame_store.cpp",
        58: "tests/test_workbench_frame_store.cpp",
        59: "tests/test_workbench.cpp",
        60: "tests/test_runtime_async.cpp",
        61: "tests/test_mission.cpp",
    }
    for number, rel_path in sorted(frs_anchors.items()):
        text = ctx.read(rel_path)
        token = f"FRS-{number}"
        if text is None:
            findings.append(finding(rule_id, rel_path, f"missing audit regression test {token}"))
        elif token not in text:
            findings.append(finding(rule_id, rel_path, f"missing {token} regression anchor"))
    guards: list[tuple[str, tuple[str, ...], tuple[str, ...]]] = [
        (
            "src/core/resimulation.cpp",
            (
                "fixed_sensor_tape_provider",
                "fixed_localization_tape_provider",
                "snapshot_at_or_before",
                "manifest_epoch",
                "ClosedLoopStepProvider",
                "ResimulationAlgorithmIdentity",
                "parent_experiment",
            ),
            ("observation_input_timeline.front()",),
        ),
        (
            "src/core/workbench.cpp",
            (
                "sync_frame_store_receipts",
                "frame_store_state",
                "resimulation_capable",
                "manifest_epoch",
                "update_event_payload",
            ),
            ("(void)frame_store_->flush()",),
        ),
        (
            "src/core/experiment_log.cpp",
            ("replace_file_safely", "update_event_payload", "set_integrity"),
            ("std::ofstream output(path",),
        ),
        (
            "src/core/frame_store.cpp",
            ("FrameStoreRecordState::kQueued", "record_receipt_locked", "pending_evicted_indices_"),
            (),
        ),
        (
            "src/core/runtime.cpp",
            (
                "fixed_sensor_tape_provider",
                "on_measurement_delivery",
                "host_execution_start_ns",
                "delivery_deadline_missed",
                "late_result_policy",
                "pending_emergency_",
            ),
            (),
        ),
        ("src/core/mission.cpp", ("recovery_policy", "prev_known"), ()),
        ("src/core/target_timing.cpp", ("service_time_for",), ()),
        (
            "src/workbench_ui/workbench_session.cpp",
            ("refresh_active_algorithm_metadata", "replace_file_safely"),
            (),
        ),
        ("poc/resim/main.cpp", ("ResimulationAlgorithmIdentity", "sha256_file_hex"), ()),
        ("poc/resim_rerender/main.cpp", ("RenderObservationSource", "closed_loop"), ()),
        (
            "poc/video_export/main.cpp",
            ("--generation=", "speedEl", "times[idx]"),
            ("const interval=1000/fps",),
        ),
        (
            "poc/video_export/h264_pipe.cpp",
            ("sigpipe_changed", "TerminateProcess", "writer_stop"),
            (),
        ),
        ("tests/fuzz_parsers.cpp", ("fuzz_dimension", "byte % 65U"), ()),
    ]
    for rel_path, required, forbidden in guards:
        text = ctx.read(rel_path)
        if text is None:
            findings.append(finding(rule_id, rel_path, "required audit-guard source missing"))
            continue
        for token in required:
            if token not in text:
                findings.append(
                    finding(rule_id, rel_path, f"missing audit invariant guard: '{token}'")
                )
        for token in forbidden:
            if token in text:
                findings.append(
                    finding(rule_id, rel_path, f"forbidden regression pattern present: '{token}'")
                )
    return findings


def check_review_architecture_docs(ctx: ReviewContext) -> list[Finding]:
    rule_id = "RA-011"
    findings: list[Finding] = []
    doc_path = "docs/REVIEW_ARCHITECTURE.md"
    doc = ctx.read(doc_path)
    if doc is None:
        findings.append(finding(rule_id, doc_path, "review architecture documentation missing"))
    else:
        for category in (
            "causality",
            "world",
            "memory",
            "concurrency",
            "control",
            "numeric",
            "isolation",
            "ci",
        ):
            if category not in doc:
                findings.append(
                    finding(rule_id, doc_path, f"documentation missing category: {category}")
                )
        for rule in (
            "RA-001",
            "RA-002",
            "RA-003",
            "RA-004",
            "RA-005",
            "RA-006",
            "RA-007",
            "RA-008",
            "RA-009",
            "RA-010",
            "RA-011",
            "RA-012",
            "RA-013",
            "RA-014",
            "RA-015",
        ):
            if rule not in doc:
                findings.append(finding(rule_id, doc_path, f"documentation missing rule: {rule}"))
    docs_index = ctx.read("docs/README.md") or ""
    if "REVIEW_ARCHITECTURE.md" not in docs_index:
        findings.append(
            finding(rule_id, "docs/README.md", "docs index must link REVIEW_ARCHITECTURE.md")
        )
    template = ctx.read(".github/pull_request_template.md") or ""
    if "tools/review/check_review_rules.py" not in template:
        findings.append(
            finding(
                rule_id,
                ".github/pull_request_template.md",
                "PR template must record the review architecture gate command",
            )
        )
    issue_template = ctx.read(".github/ISSUE_TEMPLATE/review_finding.md")
    if issue_template is None:
        findings.append(
            finding(
                rule_id,
                ".github/ISSUE_TEMPLATE/review_finding.md",
                "review finding issue template missing",
            )
        )
    else:
        for token in ("类别", "规则 ID", "证据", "处理"):
            if token not in issue_template:
                findings.append(
                    finding(
                        rule_id,
                        ".github/ISSUE_TEMPLATE/review_finding.md",
                        f"review issue template missing section: {token}",
                    )
                )
    return findings


RULES: list[ReviewRule] = [
    ReviewRule(
        "RA-001",
        "world",
        "error",
        "Scene world-layer membership and interaction attrs",
        "Virtual course/sign/entity/fog must be virtual; only real obstacles physical; "
        "virtual entities cannot claim physical collision.",
        "Fix the scene JSON layer/collidable fields; see config/scenes and docs/03_WORLD.md.",
        check_scene_world_membership,
    ),
    ReviewRule(
        "RA-002",
        "memory",
        "error",
        "Runtime/mission histories are bounded",
        "Runtime history vectors use bounded push helper; mission events use bounded retention.",
        "Use push_bounded/ RuntimeHistoryConfig or max_retained_events; never append directly to runtime histories.",
        check_runtime_bounded_history,
    ),
    ReviewRule(
        "RA-003",
        "causality",
        "error",
        "Step transaction time causality order",
        "Integrate [t,t+dt) with previous effective command, commit state, then process due "
        "observations and collect commands for the next interval.",
        "Keep simulation runtime step transaction order; add regression tests if refactored.",
        check_causality_transaction,
    ),
    ReviewRule(
        "RA-004",
        "control",
        "error",
        "Control command validity/order/steering-unit safety",
        "Reject non-finite/unknown control commands, discard older out-of-order sequences, "
        "and select steering noise sigma by SteeringKind.",
        "Keep validation in CommandChannel::submit/collect_effective and unit-specific noise config.",
        check_control_safety,
    ),
    ReviewRule(
        "RA-005",
        "numeric",
        "error",
        "Time/clock and mission timeout overflow checks",
        "SimClock step/advance and mission timeout/stay arithmetic must check overflow.",
        "Use checked time arithmetic and overflow_error; see ADR-016.",
        check_time_and_mission_overflow,
    ),
    ReviewRule(
        "RA-006",
        "concurrency",
        "error",
        "Dynamic algorithm lifecycle/hot reload mutex",
        "All lifecycle callbacks and reload/library_path must be guarded by the lifecycle mutex.",
        "Keep DynamicAlgorithm mutex protection; add concurrency tests when changing reload.",
        check_hot_reload_sync,
    ),
    ReviewRule(
        "RA-007",
        "numeric",
        "error",
        "Model quantization and finite output guards",
        "Quantization clamps in float before llround; classification/detection/decode reject "
        "non-finite values.",
        "Clamp in double range then round; validate model outputs before softmax/decode.",
        check_model_numeric_safety,
    ),
    ReviewRule(
        "RA-008",
        "isolation",
        "error",
        "Algorithm boundary observation-only isolation",
        "Algorithms and C ABI headers must not access scene/world truth or runtime snapshots.",
        "Pass only ObservationBundle/DebugOutput/command intents across the algorithm boundary.",
        check_observation_isolation,
    ),
    ReviewRule(
        "RA-009",
        "ci",
        "error",
        "Workflow lint policy: pinned actions, timeouts, review gate",
        "All actions pinned to full SHA + version comment; permissions/concurrency/timeouts; "
        "ci and workflow-lint run the review gate.",
        "Keep workflows pinned and include review gate steps in ci.yml/workflow-lint.yml.",
        check_ci_workflow_policy,
    ),
    ReviewRule(
        "RA-010",
        "causality",
        "error",
        "Required invariant test anchors present",
        "Review-derived invariant tests must remain present in the test suite.",
        "Restore or intentionally update the test anchor and rule together with reviewer approval.",
        check_invariant_tests_present,
    ),
    ReviewRule(
        "RA-011",
        "ci",
        "error",
        "Review architecture docs, PR and issue templates",
        "Review taxonomy, PR gate command and review-finding issue template must stay available.",
        "Update docs/REVIEW_ARCHITECTURE.md, PR template and review issue template.",
        check_review_architecture_docs,
    ),
    ReviewRule(
        "RA-012",
        "ci",
        "error",
        "Workflow security hardening",
        "Checkout must disable persisted credentials; no write-all/unsafe write permissions; "
        "pin ubuntu-24.04; no untrusted expressions interpolated directly in run blocks.",
        "Set persist-credentials: false, keep read-only permissions, pin runner labels, and pass "
        "untrusted values through env variables.",
        check_workflow_security_hardening,
    ),
    ReviewRule(
        "RA-013",
        "ci",
        "error",
        "CI test, sanitizer, release and coverage gates",
        "ci.yml must cover Windows Debug, Linux Debug/Release, sanitizer and gcov coverage "
        "threshold; ctest must use --output-on-failure and --no-tests=error; workflow lint must "
        "run actionlint with shellcheck.",
        "Keep the required CI jobs/flags and workflow-lint steps in place.",
        check_ci_test_gates,
    ),
    ReviewRule(
        "RA-014",
        "ci",
        "error",
        "Workflow least-privilege permissions and gate hygiene",
        "Workflows must default-deny top-level permissions, declare explicit job permissions, "
        "and never set continue-on-error: true on CI gates.",
        "Use permissions: {} at workflow level, explicit read-only job permissions, and remove "
        "continue-on-error from gate steps.",
        check_workflow_least_privilege_hygiene,
    ),
    ReviewRule(
        "RA-015",
        "ci",
        "error",
        "Audit-derived causality, integrity and identity invariants",
        "Previous/current audit findings (FRS-39..FRS-61) must stay covered by "
        "regression test anchors and source guards: no future input backfill, "
        "Observation Tape replay, causal closed-loop snapshots, receipt-based "
        "frame persistence, atomic log replacement, identity epochs/assets, "
        "time-domain separation and configurable recovery semantics.",
        "Restore the audit regression tests/guards and update this rule with "
        "reviewer approval when intentionally changing the invariant.",
        check_audit_invariants,
    ),
]


def parse_categories(values: Iterable[str] | None) -> set[str]:
    categories: set[str] = set()
    for value in values or []:
        for item in value.split(","):
            item = item.strip().lower()
            if item:
                categories.add(item)
    return categories


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--root",
        type=Path,
        default=ROOT,
        help="repository root (default: repository containing this script)",
    )
    parser.add_argument(
        "--category",
        action="append",
        help="restrict to category/categories (comma-separated or repeated)",
    )
    parser.add_argument("--list", action="store_true", help="list rules and exit")
    parser.add_argument("--json", action="store_true", help="emit JSON summary")
    args = parser.parse_args(argv)

    categories = parse_categories(args.category)
    selected = [
        rule for rule in RULES if not categories or rule.category.lower() in categories
    ]
    if not selected:
        print(f"FAIL: no review rules match categories: {sorted(categories)}")
        return 2
    if args.list:
        for rule in selected:
            print(
                f"{rule.rule_id} [{rule.category}/{rule.severity}] {rule.title}: {rule.description}"
            )
        return 0

    context = ReviewContext(args.root.resolve())
    failures: list[Finding] = []
    reviewed: list[tuple[Finding, str]] = []
    for rule in selected:
        for item in rule.check(context):
            reason = allow_reason(context, item, rule.rule_id)
            if reason is not None:
                reviewed.append((item, reason))
            else:
                failures.append(item)

    if args.json:
        payload = {
            "rules_checked": [rule.rule_id for rule in selected],
            "reviewed": [
                {
                    "rule_id": item.rule_id,
                    "path": item.path,
                    "line": item.line,
                    "reason": reason,
                }
                for item, reason in reviewed
            ],
            "failures": [
                {
                    "rule_id": item.rule_id,
                    "path": item.path,
                    "line": item.line,
                    "message": item.message,
                    "source_line": item.source_line,
                    "remediation": item.remediation,
                }
                for item in failures
            ],
        }
        print(json.dumps(payload, ensure_ascii=False, indent=2))
        return 1 if failures else 0

    for item, reason in reviewed:
        print(f"REVIEWED {item.location()}: [{item.rule_id}] {reason}")
    for item in failures:
        print(f"FAIL {item.location()}: [{item.rule_id}] {item.message}")
        if item.source_line:
            print(f"     {item.source_line}")
        rule = next(rule for rule in selected if rule.rule_id == item.rule_id)
        guidance = item.remediation or rule.remediation
        print(f"     remediation: {guidance}")
        path = context.path(item.path)
        if item.line > 0 and path.suffix.lower() in SOURCE_EXTENSIONS:
            print(
                "     documented exception: // fogre-review: allow "
                f"{item.rule_id}: <reason> on this or the previous line"
            )
    if failures:
        print(
            f"RESULT: FAIL ({len(failures)} finding(s) across "
            f"{len({item.rule_id for item in failures})} rule(s))"
        )
        return 1
    rule_ids = ", ".join(rule.rule_id for rule in selected)
    category_set = sorted({rule.category for rule in selected})
    print(
        f"PASS: review architecture gate ({len(selected)} rules [{rule_ids}] "
        f"in categories {category_set}, {len(reviewed)} reviewed exception(s))"
    )
    print("RESULT: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
