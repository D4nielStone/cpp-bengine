#!/usr/bin/env python3
"""Summarize a Bubble Engine profiler JSON capture (schema version 1)."""

import argparse
from collections import Counter, defaultdict
import json
import math
import statistics
import sys


RENDER_PASSES = ("Shadows", "Geometry and lighting", "SSAO/HBAO", "Post processing")


def summarize(samples):
    values = sorted(samples)
    if not values:
        return None
    return {
        "samples": len(values),
        "min": values[0],
        "mean": statistics.mean(values),
        "median": statistics.median(values),
        "p95": values[math.ceil(0.95 * len(values)) - 1],
        "p99": values[math.ceil(0.99 * len(values)) - 1],
        "max": values[-1],
    }


def query_coverage(frames):
    groups = defaultdict(lambda: {"expected": 0, "completed": 0, "skipped": 0, "present_frames": 0, "complete_frames": 0, "samples": []})
    residuals = defaultdict(list)
    for frame in frames:
        views = defaultdict(list)
        for q in frame.get("queries", []):
            key = (q["view"], q.get("camera_entity", 0), q.get("width", 0), q.get("height", 0), q["pass"], q["detail"])
            row = groups[key]
            for field in ("expected", "completed", "skipped"):
                value = q[field]
                if not isinstance(value, int) or value < 0:
                    raise ValueError("Invalid query count")
                row[field] += value
            valid = (q["expected"] > 0 and q["completed"] == q["expected"] and not q["skipped"]
                     and not frame.get("dropped_query_updates", 0))
            if valid and (q["ms"] is None or not math.isfinite(q["ms"]) or q["ms"] < 0):
                raise ValueError("Invalid completed query duration")
            row["present_frames"] += 1
            row["complete_frames"] += bool(valid)
            if valid:
                row["samples"].append(q["ms"])
            views[key[0]].append((q, valid))
        for key, queries in views.items():
            if not all(valid for _, valid in queries):
                continue
            render = [q for q, _ in queries if q["pass"] == "Render"]
            if len(render) != 1:
                continue
            # Intervals include GPU idle gaps; this residual is not attributed work.
            sizes = tuple(sorted({(q.get("camera_entity",0),q.get("width",0),q.get("height",0)) for q,_ in queries if q.get("width",0)>0 and q.get("height",0)>0}))
            residuals[(key,sizes)].append(render[0]["ms"] - sum(q["ms"] for q, _ in queries if q["pass"] != "Render"))
    result = []
    for key, row in sorted(groups.items()):
        samples = row.pop("samples")
        result.append(dict(zip(("view", "camera_entity", "width", "height", "pass", "detail"), key),
                           **row, complete_frame_ms=summarize(samples)))
    return {"has_query_coverage": all("queries" in f for f in frames),
            "queries": result,
            "complete_view_residual_interval_ms": [{"view": key[0], "viewports": key[1], "statistics": summarize(values)} for key, values in sorted(residuals.items())]}


def analyze(capture):
    if capture["version"] != 1 or not capture["frames"]:
        raise ValueError("Expected a nonempty Bubble Engine capture in schema version 1")
    frames = capture["frames"]
    frame_ids = [frame["id"] for frame in frames]
    if any(left >= right for left, right in zip(frame_ids, frame_ids[1:])):
        raise ValueError("Frame IDs must be in strictly increasing order")

    intervals = [
        (frame["id"], frame["frametime_ms"])
        for frame in frames
        if math.isfinite(frame["frametime_ms"]) and frame["frametime_ms"] > 0
    ]
    if not intervals:
        raise ValueError("Capture has no positive frame intervals")
    frametime_by_id = dict(intervals)
    frame_stats = summarize(ms for _, ms in intervals)
    gpu = defaultdict(list)
    cpu = defaultdict(list)
    threads = set()
    roots = []
    shadow_share = []
    gpu_unattributed = []
    panel_frames = {True: [], False: []}
    render_by_parent = defaultdict(list)
    cpu_views = defaultdict(list)
    counter_views = defaultdict(list)
    for frame in frames:
        by_view = defaultdict(list)
        for event in frame["events"]:
            args = event["args"]
            by_view[(args.get("view",""),args.get("phase",""),event["cat"],event["name"])].append(event["dur"]/1000)
        for key, samples in by_view.items(): cpu_views[key].append(sum(samples))
        for row in frame.get("counters",[]): counter_views[(row["view"],row["phase"],row["name"])].append(row["value"])
        passes = frame["gpu_passes_ms"]
        for name, ms in passes.items():
            gpu[name].append(ms)
        render = frame["gpu_ms"]
        if render is not None and render > 0 and "Shadows" in passes:
            shadow_share.append(100 * passes["Shadows"] / render)
        if render is not None and all(name in passes for name in RENDER_PASSES):
            gpu_unattributed.append(render - sum(passes[name] for name in RENDER_PASSES))

        totals = defaultdict(list)
        names_by_id = {e["args"]["id"]: e["name"] for e in frame["events"]}
        for event in frame["events"]:
            args = event["args"]
            threads.add(event["tid"])
            totals[event["cat"], event["name"]].append(
                (event["dur"] / 1000, args["self_us"] / 1000)
            )
            if event["name"] == "Render" and args["parent"] in names_by_id:
                render_by_parent[names_by_id[args["parent"]]].append(event["dur"] / 1000)
        for scope, durations in totals.items():
            total, own = zip(*durations)
            cpu[scope].append((len(durations), sum(total), sum(own)))
        roots.append(sum(e["dur"] for e in frame["events"] if e["args"]["parent"] == 0) / 1000)
        if frame["id"] in frametime_by_id:
            has_update = ("Editor", "Profiler panel") in totals
            panel_frames[has_update].append(frametime_by_id[frame["id"]])

    cpu_scopes = []
    for (category, name), samples in sorted(cpu.items()):
        calls, total, own = zip(*samples)
        cpu_scopes.append({
            "category": category,
            "scope": name,
            "calls_per_present_frame": summarize(calls),
            "total_ms_per_present_frame": summarize(total),
            "self_ms_per_present_frame": summarize(own),
        })

    return {
        "cpu_by_view": [dict(zip(("view","phase","category","scope"),key), total_ms_per_present_frame=summarize(values)) for key,values in sorted(cpu_views.items())],
        "counters_by_view": [dict(zip(("view","phase","name"),key), per_present_frame=summarize(values)) for key,values in sorted(counter_views.items())],
        "query_coverage": query_coverage(frames),
        "legacy_gpu_aggregates": "unverified; use query_coverage complete-frame samples for comparisons",
        "frames": len(frames),
        "first_frame": frame_ids[0],
        "last_frame": frame_ids[-1],
        "missing_frame_ids": frame_ids[-1] - frame_ids[0] + 1 - len(frames),
        "frametime_ms": frame_stats,
        "frametime_windows_60_ms": [
            summarize(ms for _, ms in intervals[start:start + 60])
            for start in range(0, len(intervals), 60)
        ],
        "fps": 1000 / frame_stats["mean"],
        "over_budget_frames": {
            fps: sum(ms > 1000 / fps for _, ms in intervals)
            for fps in (60, 30, 20, 15, 10)
        },
        "stutter_frame_ids": [
            frame_id for frame_id, ms in intervals
            if ms > 2 * frame_stats["median"] and ms > 1000 / 60
        ],
        "worst_frames": sorted(intervals, key=lambda sample: sample[1], reverse=True)[:5],
        "gpu_render_ms": summarize(f["gpu_ms"] for f in frames if f["gpu_ms"] is not None),
        "gpu_pass_ms": {name: summarize(values) for name, values in sorted(gpu.items())},
        "shadow_share_percent": summarize(shadow_share),
        "gpu_render_minus_named_passes_ms": summarize(gpu_unattributed),
        "cpu": cpu_scopes,
        "cpu_root_sum_ms": summarize(roots),
        "cpu_render_ms_per_call_by_parent": {
            name: summarize(samples) for name, samples in sorted(render_by_parent.items())
        },
        "frametime_by_profiler_panel_update_ms": {
            "with_update": summarize(panel_frames[True]),
            "without_update": summarize(panel_frames[False]),
        },
        "threads": len(threads),
        "events": sum(len(f["events"]) for f in frames),
        "dropped_events": sum(f["dropped_events"] for f in frames),
        "mesh_counter_frequencies": {
            name: dict(sorted(Counter(f[name] for f in frames).items()))
            for name in ("draw_calls_mesh", "triangles_submitted", "vertices_submitted")
        },
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=argparse.FileType("r", encoding="utf-8"))
    args = parser.parse_args()
    try:
        with args.capture as source:
            result = analyze(json.load(source))
        print(json.dumps(result, indent=2, allow_nan=False))
    except (OSError, KeyError, TypeError, ValueError, AttributeError) as error:
        print(f"Invalid profiler capture: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
