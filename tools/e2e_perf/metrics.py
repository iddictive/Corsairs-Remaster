"""Metric distributions and parsers for Metal traces, perf reports, CSVs, and /usr/bin/sample."""

from __future__ import annotations

import csv
import math
import re
import statistics
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Callable, Iterable, Sequence

EXPECTED_RENDERER_TRACE_HEADER = [
    "record",
    "frame",
    "draws",
    "vertices",
    "buffers",
    "upload_bytes",
    "sails",
    "animated",
    "gpu_memory",
    "drawable_wait_ms",
    "gpu_wait_ms",
    "gpu_start_s",
    "gpu_end_s",
    "status",
    "sea_draws",
    "sky_current",
    "shadow_cubes_complete",
]

EXPECTED_CPU_FRAMES_HEADER = [
    "frame",
    "cpu_wall_ms",
    "rss_bytes",
    "peak_rss_bytes",
    "commit_bytes",
]

IDLE_WAIT_SYMBOLS = (
    "__workq_kernreturn",
    "__psynch_cvwait",
    "mach_msg2_trap",
    "semaphore_wait_signal_trap",
    "kevent_id",
    "kevent64",
    "mach_wait_until",
    "__semwait_signal",
    "swtch_pri",
)


def compute_distribution(values: Sequence[float]) -> dict[str, float]:
    """Compute nearest-rank distribution matching run_sea_benchmark.py & measurements.json."""
    vals = list(values)
    if not vals or not all(isinstance(v, (int, float)) and math.isfinite(float(v)) for v in vals):
        raise ValueError("missing or invalid timing population")
    ordered = sorted(float(v) for v in vals)
    n = len(ordered)
    mean_val = float(statistics.mean(ordered))
    return {
        "count": n,
        "min": ordered[0],
        "mean": mean_val,
        "median": float(statistics.median(ordered)),
        "p95": ordered[math.ceil(0.95 * n) - 1],
        "p99": ordered[math.ceil(0.99 * n) - 1],
        "max": ordered[-1],
        "fps": (1000.0 / mean_val) if mean_val > 0.0 else 0.0,
    }


def _merge_intervals(intervals: Iterable[tuple[float, float]]) -> list[tuple[float, float]]:
    merged: list[tuple[float, float]] = []
    for start, end in sorted(intervals):
        if merged and start <= merged[-1][1]:
            merged[-1] = (merged[-1][0], max(merged[-1][1], end))
        else:
            merged.append((start, end))
    return merged


def parse_renderer_frames_csv(
    path: Path,
    warmup: int = 0,
    strict: bool = False,
    active_sea_only: bool = False,
) -> dict[str, Any]:
    """Parse STORM_METAL_FRAME_TRACE CSV (`renderer-frames.csv`)."""
    with path.open("r", encoding="utf-8-sig", newline="") as handle:
        reader = csv.reader(handle)
        try:
            header = next(reader)
        except StopIteration as exc:
            raise ValueError(f"{path}: empty renderer-frames CSV") from exc
        if header != EXPECTED_RENDERER_TRACE_HEADER:
            raise ValueError(
                f"{path}: unexpected header {header!r}; expected {EXPECTED_RENDERER_TRACE_HEADER!r}"
            )
        dict_reader = csv.DictReader(handle, fieldnames=header)
        frames: dict[int, dict[str, Any]] = {}
        commands: dict[int, list[tuple[float, float]]] = {}
        failed_commands: list[dict[str, Any]] = []
        total_commands = 0

        for line_no, row in enumerate(dict_reader, start=2):
            rec = (row.get("record") or "").strip()
            frame_raw = (row.get("frame") or "").strip()
            if not frame_raw:
                raise ValueError(f"{path}:{line_no}: missing frame index")
            frame_idx = int(frame_raw)

            if rec == "frame":
                frames[frame_idx] = {
                    "frame": frame_idx,
                    "draws": int(row["draws"]),
                    "vertices": int(row["vertices"]),
                    "buffers": int(row["buffers"]),
                    "upload_bytes": int(row["upload_bytes"]),
                    "sails": int(row["sails"]),
                    "animated": int(row["animated"]),
                    "gpu_memory": int(row["gpu_memory"]),
                    "drawable_wait_ms": float(row["drawable_wait_ms"]),
                    "gpu_wait_ms": float(row["gpu_wait_ms"]),
                    "sea_draws": int(row["sea_draws"]),
                    "sky_current": int(row["sky_current"]),
                    "shadow_cubes_complete": int(row["shadow_cubes_complete"]),
                }
            elif rec == "command":
                total_commands += 1
                status_raw = (row.get("status") or "").strip()
                start_raw = (row.get("gpu_start_s") or "").strip()
                end_raw = (row.get("gpu_end_s") or "").strip()
                try:
                    status = int(status_raw)
                    start = float(start_raw)
                    end = float(end_raw)
                except ValueError:
                    failed_commands.append(
                        {"line": line_no, "frame": frame_idx, "reason": "non-numeric command fields", "row": row}
                    )
                    continue
                if status != 4 or not math.isfinite(start) or not math.isfinite(end) or start <= 0.0 or end < start:
                    failed_commands.append(
                        {
                            "line": line_no,
                            "frame": frame_idx,
                            "status": status,
                            "gpu_start_s": start,
                            "gpu_end_s": end,
                            "reason": "incomplete or invalid GPU command timestamps",
                        }
                    )
                    continue
                commands.setdefault(frame_idx, []).append((start, end))
            else:
                raise ValueError(f"{path}:{line_no}: unsupported record type {rec!r}")

    if strict and failed_commands:
        raise ValueError(f"{path}: {len(failed_commands)} invalid/incomplete GPU commands: {failed_commands[0]}")

    if not frames:
        raise ValueError(f"{path}: no frame rows found")

    all_sorted = sorted(frames)
    mid_sea_zero_frames = 0
    if active_sea_only:
        # Scope to the first sustained active sea window (preferring frames with sails > 0
        # so MainMenu InterfaceBackScene with sea_draws>0, sails==0 is skipped), and count
        # any mid-voyage sea_draws==0 dropouts before trailing shutdown frames.
        sail_sea_idx = next(
            (i for i, f in enumerate(all_sorted) if frames[f]["sea_draws"] > 0 and frames[f]["sails"] > 0),
            None,
        )
        if sail_sea_idx is not None:
            start_pos = sail_sea_idx
            while start_pos > 0 and frames[all_sorted[start_pos - 1]]["sea_draws"] > 0:
                start_pos -= 1
        else:
            first_sea_idx = next(
                (i for i, f in enumerate(all_sorted) if frames[f]["sea_draws"] > 0),
                None,
            )
            start_pos = first_sea_idx if first_sea_idx is not None else len(all_sorted)

        last_sea_pos = max(
            (i for i, f in enumerate(all_sorted) if frames[f]["sea_draws"] > 0),
            default=-1,
        )
        if start_pos <= last_sea_pos:
            voyage_slice = all_sorted[start_pos : last_sea_pos + 1]
            mid_sea_zero_frames = sum(
                1 for f in voyage_slice if f >= warmup and frames[f]["sea_draws"] == 0
            )
            warm_indices = [
                f for f in voyage_slice if f >= warmup and frames[f]["sea_draws"] > 0
            ]
        else:
            warm_indices = []
    else:
        warm_indices = [f for f in all_sorted if f >= warmup]
        if not warm_indices:
            raise ValueError(f"{path}: no warmed frame rows (warmup={warmup}, max_frame={max(frames)})")

    gpu_union_ms: list[float] = []
    completions: list[float] = []
    frames_missing_commands: list[int] = []
    for f in warm_indices:
        cmds = commands.get(f, [])
        if not cmds:
            frames_missing_commands.append(f)
            continue
        merged = _merge_intervals(cmds)
        gpu_union_ms.append(sum(end - start for start, end in merged) * 1000.0)
        completions.append(max(end for _, end in cmds))

    cadence_deltas_ms: list[float] = []
    non_monotonic_completions = 0
    for i in range(1, len(completions)):
        if completions[i] > completions[i - 1]:
            cadence_deltas_ms.append((completions[i] - completions[i - 1]) * 1000.0)
        else:
            non_monotonic_completions += 1

    if warm_indices:
        pass_minima = {
            key: min(frames[f][key] for f in warm_indices)
            for key in ("sails", "animated", "sea_draws", "sky_current", "shadow_cubes_complete")
        }
    else:
        pass_minima = {
            key: 0
            for key in ("sails", "animated", "sea_draws", "sky_current", "shadow_cubes_complete")
        }

    return {
        "total_frames": len(frames),
        "warm_frames": len(warm_indices),
        "warmup": warmup,
        "active_sea_only": active_sea_only,
        "total_commands": total_commands,
        "failed_commands": failed_commands,
        "all_commands_completed": len(failed_commands) == 0 and total_commands > 0,
        "frames_missing_commands": frames_missing_commands,
        "non_monotonic_completions": non_monotonic_completions,
        "mid_sea_zero_frames": mid_sea_zero_frames,
        "gpu_union_ms": compute_distribution(gpu_union_ms) if gpu_union_ms else None,
        "cadence_ms": compute_distribution(cadence_deltas_ms) if cadence_deltas_ms else None,
        "draws": compute_distribution([frames[f]["draws"] for f in warm_indices]) if warm_indices else None,
        "vertices": compute_distribution([frames[f]["vertices"] for f in warm_indices]) if warm_indices else None,
        "buffers": compute_distribution([frames[f]["buffers"] for f in warm_indices]) if warm_indices else None,
        "upload_bytes": compute_distribution([frames[f]["upload_bytes"] for f in warm_indices]) if warm_indices else None,
        "drawable_wait_ms": compute_distribution([frames[f]["drawable_wait_ms"] for f in warm_indices]) if warm_indices else None,
        "gpu_wait_ms": compute_distribution([frames[f]["gpu_wait_ms"] for f in warm_indices]) if warm_indices else None,
        "max_gpu_memory_bytes": max(frames[f]["gpu_memory"] for f in warm_indices) if warm_indices else 0,
        "pass_minima": pass_minima,
        "frames": frames,
        "commands": commands,
    }


def parse_cpu_frames_csv(path: Path, warmup: int = 0) -> dict[str, Any]:
    """Parse `cpu-frames.csv` produced by sea-fleet-benchmark."""
    with path.open("r", encoding="utf-8-sig", newline="") as handle:
        reader = csv.reader(handle)
        try:
            header = next(reader)
        except StopIteration as exc:
            raise ValueError(f"{path}: empty cpu-frames CSV") from exc
        if header != EXPECTED_CPU_FRAMES_HEADER:
            raise ValueError(f"{path}: unexpected header {header!r}")
        dict_reader = csv.DictReader(handle, fieldnames=header)
        rows = [
            {
                "frame": int(r["frame"]),
                "cpu_wall_ms": float(r["cpu_wall_ms"]),
                "rss_bytes": int(r["rss_bytes"]),
                "peak_rss_bytes": int(r["peak_rss_bytes"]),
                "commit_bytes": int(r["commit_bytes"]),
            }
            for r in dict_reader
        ]
    warm = [r for r in rows if r["frame"] >= warmup]
    if not warm:
        raise ValueError(f"{path}: no warmed cpu-frames rows (warmup={warmup})")
    return {
        "total_frames": len(rows),
        "warm_frames": len(warm),
        "warmup": warmup,
        "cpu_wall_ms": compute_distribution([r["cpu_wall_ms"] for r in warm]),
        "max_rss_bytes": max(r["rss_bytes"] for r in warm),
        "max_peak_rss_bytes": max(r["peak_rss_bytes"] for r in warm),
        "max_commit_bytes": max(r["commit_bytes"] for r in warm),
    }


def parse_frame_times_csv(
    path: Path,
    scene: str | None = None,
    version: str | None = None,
    run: str | None = None,
) -> dict[str, Any]:
    """Parse `frame-times.csv` (`scene,version,run,gameplay_frame,real_delta_ms`)."""
    with path.open("r", encoding="utf-8-sig", newline="") as handle:
        reader = csv.DictReader(handle)
        deltas: list[float] = []
        for row in reader:
            if scene is not None and row["scene"] != scene:
                continue
            if version is not None and row["version"] != version:
                continue
            if run is not None and str(row["run"]) != str(run):
                continue
            deltas.append(float(row["real_delta_ms"]))
    if not deltas:
        raise ValueError(f"{path}: no matching frame-times rows")
    dist = compute_distribution(deltas)
    dist["frames_at_least_20ms"] = sum(1 for d in deltas if d >= 20.0)
    return dist


def parse_perf_capture_md(path: Path) -> dict[str, Any]:
    """Parse StormPerf markdown report (`perf-capture-latest.md`)."""
    text = path.read_text(encoding="utf-8-sig")
    summary: dict[str, Any] = {
        "frames": 0,
        "elapsed_s": 0.0,
        "avg_fps": 0.0,
        "avg_ms": 0.0,
        "median_ms": None,
        "p95_ms": None,
        "p99_ms": None,
        "max_ms": None,
        "phases": {},
        "execute_entities": {},
        "realize_entities": {},
        "gpu": {},
        "draws_zero_anomaly": False,
    }

    m_frames = re.search(r"-\s*Frames:\s*\*\*(\d+)\*\*\s*over\s*\*\*([0-9.]+)\s*s\*\*", text)
    if not m_frames:
        raise ValueError(f"{path}: missing Frames summary line")
    summary["frames"] = int(m_frames.group(1))
    summary["elapsed_s"] = float(m_frames.group(2))

    m_fps = re.search(r"Avg FPS:\s*\*\*([0-9.]+)\*\*", text)
    m_avg = re.search(r"Avg frame:\s*\*\*([0-9.]+)\s*ms\*\*", text)
    if not m_fps or not m_avg:
        raise ValueError(f"{path}: missing Avg FPS / Avg frame summary")
    summary["avg_fps"] = float(m_fps.group(1))
    summary["avg_ms"] = float(m_avg.group(1))

    for key, label in (
        ("median_ms", r"(?:Median|P50)"),
        ("p95_ms", "P95"),
        ("p99_ms", "P99"),
        ("max_ms", "Max"),
    ):
        m = re.search(rf"{label}:\s*\*\*([0-9.]+)\s*ms\*\*", text)
        if m:
            summary[key] = float(m.group(1))

    section = None
    phase_headers: list[str] = []
    for raw_line in text.splitlines():
        line = raw_line.strip()
        if line.startswith("## "):
            if line.startswith("## Frame Phases"):
                section = "phases"
                phase_headers = []
            elif line.startswith("## Execute Entities"):
                section = "execute"
            elif line.startswith("## Realize Entities"):
                section = "realize"
            elif line.startswith("## GPU / Metal"):
                section = "gpu"
                m_gf = re.search(r"\((\d+)\s+frames\)", line)
                if m_gf:
                    summary["gpu"]["frames"] = int(m_gf.group(1))
            else:
                section = None
            continue

        if section == "phases" and line.startswith("|"):
            cols = [c.strip() for c in line.strip("|").split("|")]
            if not phase_headers:
                phase_headers = cols
                continue
            if all(set(c) <= set("-: ") for c in cols):
                continue
            if len(cols) >= 5:
                name = cols[0]
                row_data: dict[str, float] = {"avg_ms": float(cols[1])}
                # Support both 5-col (Phase|Avg|P95|Max|%) and 6-col (with P99 or Median)
                if len(cols) == 5:
                    row_data["p95_ms"] = float(cols[2])
                    row_data["max_ms"] = float(cols[3])
                    row_data["pct_of_frame"] = float(cols[4].rstrip("%"))
                else:
                    for h, val in zip(phase_headers[2:], cols[2:]):
                        hl = h.lower()
                        if "median" in hl or "p50" in hl:
                            row_data["median_ms"] = float(val)
                        elif "p95" in hl:
                            row_data["p95_ms"] = float(val)
                        elif "p99" in hl:
                            row_data["p99_ms"] = float(val)
                        elif "max" in hl:
                            row_data["max_ms"] = float(val)
                        elif "%" in hl:
                            row_data["pct_of_frame"] = float(val.rstrip("%"))
                summary["phases"][name] = row_data
        elif section in ("execute", "realize") and line.startswith("|"):
            cols = [c.strip() for c in line.strip("|").split("|")]
            if cols[0] == "Class" or all(set(c) <= set("-: ") for c in cols):
                continue
            if len(cols) >= 5:
                target = summary["execute_entities"] if section == "execute" else summary["realize_entities"]
                target[cols[0]] = {
                    "calls_per_frame": float(cols[1]),
                    "avg_ms_per_frame": float(cols[2]),
                    "max_call_ms": float(cols[3]),
                    "pct_of_frame": float(cols[4].rstrip("%")),
                }
        elif section == "gpu" and line.startswith("- "):
            if "Avg draws/frame:" in line:
                m = re.search(
                    r"Avg draws/frame:\s*\*\*([0-9.]+)\*\*\s*\(max\s+(\d+)\)\s*\|\s*Avg verts/frame:\s*\*\*([0-9.]+)\*\*\s*\|\s*Avg upload:\s*\*\*([0-9.]+)\s*MB/frame\*\*",
                    line,
                )
                if m:
                    summary["gpu"]["avg_draws_per_frame"] = float(m.group(1))
                    summary["gpu"]["max_draws"] = int(m.group(2))
                    summary["gpu"]["avg_verts_per_frame"] = float(m.group(3))
                    summary["gpu"]["avg_upload_mb_per_frame"] = float(m.group(4))
            elif "Avg GPU cmd time:" in line:
                m = re.search(
                    r"Avg GPU cmd time:\s*\*\*([0-9.]+)\s*ms\*\*\s*\("
                    r"(?:p50\s+([0-9.]+)\s*ms,\s*)?"
                    r"(?:p95\s+([0-9.]+)\s*ms,\s*)?"
                    r"(?:p99\s+([0-9.]+)\s*ms,\s*)?"
                    r"max\s+([0-9.]+)\s*ms,\s*samples=(\d+)\)",
                    line,
                )
                if m:
                    summary["gpu"]["avg_gpu_cmd_ms"] = float(m.group(1))
                    if m.group(2) is not None:
                        summary["gpu"]["gpu_cmd_p50_ms"] = float(m.group(2))
                    if m.group(3) is not None:
                        summary["gpu"]["gpu_cmd_p95_ms"] = float(m.group(3))
                    if m.group(4) is not None:
                        summary["gpu"]["gpu_cmd_p99_ms"] = float(m.group(4))
                    summary["gpu"]["max_gpu_cmd_ms"] = float(m.group(5))
                    summary["gpu"]["gpu_cmd_samples"] = int(m.group(6))
            elif "Avg GPU waitMs:" in line:
                m = re.search(
                    r"Avg GPU waitMs:\s*\*\*([0-9.]+)\s*ms\*\*\s*\(max\s+([0-9.]+)\s*ms\)\s*\|\s*Avg drawableMs:\s*\*\*([0-9.]+)\s*ms\*\*\s*\(max\s+([0-9.]+)\s*ms\)\s*\|\s*Avg syncs:\s*\*\*([0-9.]+)\*\*",
                    line,
                )
                if m:
                    summary["gpu"]["avg_gpu_wait_ms"] = float(m.group(1))
                    summary["gpu"]["max_gpu_wait_ms"] = float(m.group(2))
                    summary["gpu"]["avg_drawable_ms"] = float(m.group(3))
                    summary["gpu"]["max_drawable_ms"] = float(m.group(4))
                    summary["gpu"]["avg_syncs"] = float(m.group(5))
            elif "Legacy3D draws/frame:" in line:
                m = re.search(
                    r"Legacy3D draws/frame:\s*\*\*([0-9.]+)\*\*\s*\|\s*LegacyShadow draws/frame:\s*\*\*([0-9.]+)\*\*",
                    line,
                )
                if m:
                    summary["gpu"]["legacy3d_draws_per_frame"] = float(m.group(1))
                    summary["gpu"]["legacy_shadow_draws_per_frame"] = float(m.group(2))
            elif "Avg ClusterImpacts:" in line:
                m = re.search(
                    r"Avg ClusterImpacts:\s*\*\*([0-9.]+)\*\*\s*\(max\s+(\d+)\)\s*\|\s*Avg MissileVfx heads:\s*\*\*([0-9.]+)\*\*\s*\|\s*puffs:\s*\*\*([0-9.]+)\*\*",
                    line,
                )
                if m:
                    summary["gpu"]["avg_cluster_impacts"] = float(m.group(1))
                    summary["gpu"]["max_cluster_impacts"] = int(m.group(2))
                    summary["gpu"]["avg_missile_heads"] = float(m.group(3))
                    summary["gpu"]["avg_missile_puffs"] = float(m.group(4))

    gpu = summary["gpu"]
    frames_count = gpu.get("frames", 0) or summary["frames"]
    if (
        frames_count > 0
        and "avg_draws_per_frame" in gpu
        and gpu["avg_draws_per_frame"] == 0.0
    ):
        summary["draws_zero_anomaly"] = True
    return summary


@dataclass
class SampleNode:
    """Node in a /usr/bin/sample Call graph tree."""

    depth: int
    count: int
    raw_label: str
    symbol: str
    children: list["SampleNode"] = field(default_factory=list)

    @property
    def self_count(self) -> int:
        child_sum = sum(c.count for c in self.children)
        return max(0, self.count - child_sum)


_SAMPLE_THREAD_RE = re.compile(r"^ {4}(\d+)\s+(Thread_\S+.*)$")
_SAMPLE_NODE_RE = re.compile(r"^ {4}([+!:| ]+)(\d+)\s+(.+)$")
_SAMPLE_TOP_RE = re.compile(r"^\s+(.+?)\s{2,}(\d+)\s*$")


def _clean_sample_symbol(raw_label: str) -> str:
    # Strip trailing `(in module) + offset [0x...]` or `(in module) [0x...]`
    idx = raw_label.find("  (in ")
    if idx != -1:
        return raw_label[:idx].strip()
    idx2 = raw_label.find(" [0x")
    if idx2 != -1:
        return raw_label[:idx2].strip()
    return raw_label.strip()


def _is_idle_symbol(symbol: str) -> bool:
    return any(idle in symbol for idle in IDLE_WAIT_SYMBOLS)


def count_first_hit(
    nodes: Sequence[SampleNode],
    matcher: Callable[[SampleNode], bool],
    exclude_subtree_matcher: Callable[[SampleNode], bool] | None = None,
) -> int:
    """Top-down first-hit inclusive counting (never double-counts recursion)."""
    total = 0

    def walk(node: SampleNode) -> None:
        nonlocal total
        if exclude_subtree_matcher is not None and exclude_subtree_matcher(node):
            return
        if matcher(node):
            total += node.count
            return
        for child in node.children:
            walk(child)

    for root in nodes:
        walk(root)
    return total


def count_self_samples(
    nodes: Sequence[SampleNode],
    matcher: Callable[[SampleNode], bool],
) -> int:
    """Sum self-samples (node.count - sum(child.count)) across matching nodes."""
    total = 0

    def walk(node: SampleNode) -> None:
        nonlocal total
        if matcher(node):
            total += node.self_count
        for child in node.children:
            walk(child)

    for root in nodes:
        walk(root)
    return total


def parse_sample_txt(path: Path) -> dict[str, Any]:
    """Parse `/usr/bin/sample` output using depth-aware first-hit Call graph counting."""
    lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
    process_line = ""
    in_call_graph = False
    in_top_stack = False
    threads: list[SampleNode] = []
    stack: list[SampleNode] = []
    top_of_stack: dict[str, int] = {}

    for line in lines:
        if line.startswith("Process:"):
            process_line = line.split(":", 1)[1].strip()
            continue
        if line.strip() == "Call graph:":
            in_call_graph = True
            in_top_stack = False
            continue
        if line.startswith("Total number in stack"):
            in_call_graph = False
            in_top_stack = False
            continue
        if line.startswith("Sort by top of stack"):
            in_call_graph = False
            in_top_stack = True
            continue
        if line.startswith("Binary Images:"):
            in_call_graph = False
            in_top_stack = False
            break

        if in_call_graph:
            if not line.strip():
                continue
            m_thread = _SAMPLE_THREAD_RE.match(line)
            if m_thread:
                count = int(m_thread.group(1))
                label = m_thread.group(2).strip()
                node = SampleNode(depth=0, count=count, raw_label=label, symbol=label)
                threads.append(node)
                stack = [node]
                continue
            m_node = _SAMPLE_NODE_RE.match(line)
            if m_node and stack:
                prefix = m_node.group(1)
                depth = len(prefix) // 2
                count = int(m_node.group(2))
                raw_label = m_node.group(3).strip()
                sym = _clean_sample_symbol(raw_label)
                node = SampleNode(depth=depth, count=count, raw_label=raw_label, symbol=sym)
                while stack and stack[-1].depth >= depth:
                    stack.pop()
                if stack:
                    stack[-1].children.append(node)
                stack.append(node)
        elif in_top_stack:
            m_top = _SAMPLE_TOP_RE.match(line)
            if m_top:
                sym = _clean_sample_symbol(m_top.group(1))
                cnt = int(m_top.group(2))
                top_of_stack[sym] = top_of_stack.get(sym, 0) + cnt

    if not threads:
        raise ValueError(f"{path}: no Call graph threads found")

    main_threads = [
        t
        for t in threads
        if "Main Thread" in t.raw_label or "com.apple.main-thread" in t.raw_label
    ]
    main_thread_found = len(main_threads) > 0
    if main_thread_found:
        main_thread = main_threads[0]
        main_samples = main_thread.count
        main_thread_label = main_thread.raw_label
        main_list = [main_thread]
    else:
        main_samples = 0
        main_thread_label = ""
        main_list = []
    total_samples = sum(t.count for t in threads)

    idle_samples = 0
    non_idle_samples = 0

    def classify_self(node: SampleNode) -> None:
        nonlocal idle_samples, non_idle_samples
        sc = node.self_count
        if sc > 0:
            if _is_idle_symbol(node.symbol):
                idle_samples += sc
            else:
                non_idle_samples += sc
        for child in node.children:
            classify_self(child)

    for t in threads:
        classify_self(t)

    main_idle_samples = 0
    main_non_idle_samples = 0

    def classify_main_self(node: SampleNode) -> None:
        nonlocal main_idle_samples, main_non_idle_samples
        sc = node.self_count
        if sc > 0:
            if _is_idle_symbol(node.symbol):
                main_idle_samples += sc
            else:
                main_non_idle_samples += sc
        for child in node.children:
            classify_main_self(child)

    for t in main_list:
        classify_main_self(t)

    def _pct(num: int, denom: int) -> float:
        return round((num * 100.0 / denom), 2) if denom > 0 else 0.0

    # Target hotspot aggregations
    targets = {
        "SEA::EnvMap_Render": "SEA::EnvMap_Render",
        "TOUCH::TouchIsland": "TOUCH::TouchIsland",
        "TOUCH::IsIntersectIsland": "TOUCH::IsIntersectIsland",
        "Sailors::Realize": "Sailors::Realize",
        "SHIP::Realize": "SHIP::Realize",
        "SAIL::Realize": "SAIL::Realize",
        "ISLAND::Realize": "ISLAND::Realize",
        "ROPE::Realize": "ROPE::Realize",
        "ShipTracks::ShipTrack::Execute": "ShipTracks::ShipTrack::Execute",
        "convex::reconnect": "storm::ship::material::convex::reconnect",
        "convex::touching": "storm::ship::material::convex::touching",
        "convex::clip": "storm::ship::material::convex::clip",
        "storm_ship_laser::linearSplit": "storm_ship_laser::linearSplit",
        "mi_new": "mi_new",
        "residentBuffer": "residentBuffer",
        "__dynamic_cast": "__dynamic_cast",
        "_platform_memmove": "_platform_memmove",
    }

    hotspots: dict[str, dict[str, Any]] = {}
    for key, substr in targets.items():
        matcher = lambda n, s=substr: s in n.symbol
        main_hit = count_first_hit(main_list, matcher)
        all_hit = count_first_hit(threads, matcher)
        all_self = count_self_samples(threads, matcher)
        entry: dict[str, Any] = {
            "main_first_hit": main_hit,
            "main_pct": _pct(main_hit, main_samples),
            "all_threads_first_hit": all_hit,
            "all_threads_self": all_self,
            "non_idle_pct": _pct(all_hit, non_idle_samples),
            "self_non_idle_pct": _pct(all_self, non_idle_samples),
        }
        if key == "SHIP::Realize":
            direct_hit = count_first_hit(
                main_list,
                matcher,
                exclude_subtree_matcher=lambda n: "SEA::EnvMap_Render" in n.symbol,
            )
            entry["direct_main_first_hit"] = direct_hit
            entry["direct_main_pct"] = _pct(direct_hit, main_samples)
        hotspots[key] = entry

    return {
        "process": process_line,
        "thread_count": len(threads),
        "main_thread_found": main_thread_found,
        "main_thread_label": main_thread_label,
        "main_thread_samples": main_samples,
        "main_thread_idle_samples": main_idle_samples,
        "main_thread_non_idle_samples": main_non_idle_samples,
        "total_process_samples": total_samples,
        "idle_samples": idle_samples,
        "non_idle_samples": non_idle_samples,
        "hotspots": hotspots,
        "top_of_stack": top_of_stack,
        "threads": threads,
    }
