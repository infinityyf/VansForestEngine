"""Report one current Editor capture and join retained intervals by frame identity."""

import argparse
from bisect import bisect_right
from collections import defaultdict
import csv
import json
from math import isclose
from pathlib import Path
from statistics import mean, median, quantiles


def read_json(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def write_csv(path, rows):
    if rows:
        with path.open("w", encoding="utf-8", newline="") as output:
            writer = csv.DictWriter(output, fieldnames=list(rows[0]))
            writer.writeheader()
            writer.writerows(rows)


def summarize_cadence(directory):
    capture = read_json(directory / "cadence.json")
    if not capture["complete"] or capture["detailedProfilerFrames"]:
        raise ValueError("cadence requires complete measurement with detailed profiling disabled")
    begin, end = capture["beginNs"], capture["endNs"]
    rows = []
    previous_end = None
    with (directory / "present.jsonl").open(encoding="utf-8-sig") as source:
        for line in source:
            chunk = json.loads(line)
            if chunk["event"] != "intervals":
                continue
            start = chunk["startNs"]
            if previous_end is not None and previous_end != start:
                raise ValueError("present timing chunks are discontinuous")
            for duration in chunk["intervalsNs"]:
                finish = start + duration
                if duration <= 0:
                    raise ValueError("present interval is nonpositive")
                if begin <= start and finish <= end:
                    rows.append({"begin_ns": start, "end_ns": finish, "interval_ms": duration / 1e6})
                start = finish
            if start != chunk["endNs"]:
                raise ValueError("present chunk end does not match its intervals")
            previous_end = start
    if len(rows) < 2:
        raise ValueError("cadence has fewer than two complete intervals inside the measurement")
    intervals = [row["interval_ms"] for row in rows]
    percentiles = quantiles(intervals, n=100, method="inclusive")
    ends = [row["end_ns"] for row in rows]
    five_seconds_ns = 5_000_000_000
    five_second_cadences = []
    for index, row in enumerate(rows):
        cutoff = row["begin_ns"] + five_seconds_ns
        if cutoff > ends[-1]:
            break
        after = bisect_right(ends, cutoff, lo=index)
        if after > index:
            elapsed = ends[after - 1] - row["begin_ns"]
            five_second_cadences.append((after - index) * 1e9 / elapsed)
    result = {
        "intervals": len(intervals),
        "seconds": (rows[-1]["end_ns"] - rows[0]["begin_ns"]) / 1e9,
        "meanFps": 1000 / mean(intervals),
        "medianMs": median(intervals),
        "p95Ms": percentiles[94],
        "p99Ms": percentiles[98],
        "maxMs": max(intervals),
        "worstFiveSecondFps": min(five_second_cadences) if five_second_cadences else None,
        "overBudgetFrames": sum(interval > 1000 / 60 for interval in intervals),
        "meets60FpsAndP95": 1000 / mean(intervals) >= 60 and percentiles[94] <= 1000 / 60,
        "detailedProfilerFrames": capture["detailedProfilerFrames"],
        "camera": capture["metadata"]["renderedCamera"],
        "rendering": capture["metadata"]["rendering"],
        "scope": "Consecutive successful Vulkan Present enqueues within the fixed camera window.",
    }
    write_csv(directory / "present_frames.csv", rows)
    (directory / "cadence_analysis.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")


def verify_scope_series(profile, capture, trace, tracks, cutoff_ns):
    if "frameScopesFile" not in capture:
        return None
    series = read_json(profile / capture["frameScopesFile"])
    indices = series["frameIndices"]
    if indices != [sample["frameIndex"] for sample in capture["samples"]]:
        raise ValueError("scope series is not aligned to measurement frames")

    def valid_series(values, summary):
        return len(values) == len(indices) and isclose(mean(values), summary["mean"], abs_tol=1e-7)

    def cpu_key(scope):
        return scope["trackId"], scope["category"], scope["name"]

    cpu = {cpu_key(scope): scope for scope in series["cpuScopes"]}
    gpu = series["gpuScopesUs"]
    for summary in capture["cpuScopes"]:
        values = cpu[cpu_key(summary)]
        if not all(valid_series(values[key], summary[key]) for key in ("inclusiveUs", "exclusiveUs", "callsPerFrame")):
            raise ValueError(f"CPU scope aggregates do not match: {summary['name']}")
        if any(exclusive > inclusive + 1e-7 for inclusive, exclusive in
               zip(values["inclusiveUs"], values["exclusiveUs"])):
            raise ValueError(f"CPU self time exceeds inclusive time: {summary['name']}")
    for key, summary in capture["gpuScopesUs"].items():
        if not valid_series(gpu[key], summary):
            raise ValueError(f"GPU scope aggregates do not match: {key}")

    sample_positions = {value: i for i, value in enumerate(indices)}
    complete = [frame for frame in trace["frames"] if frame["frameIndex"] in sample_positions and
                frame["frameStartNs"] > cutoff_ns and not frame["overflow"] and
                not frame["droppedCpuEvents"] and not frame["droppedGpuEvents"] and frame["gpuStatus"] == "Complete"]
    cpu_names = {"Profiler::Collect", "Render::BuildFrame", "Vulkan::WaitFence.FrameGraph"}
    gpu_names = {"SSR.Trace", "GI Data"}
    checked_cpu, checked_gpu = 0, 0
    selected = complete[-5:]
    for frame in selected:
        index = frame["frameIndex"]
        position = sample_positions[index]
        begin, end = frame["frameStartNs"] / 1000, frame["frameEndNs"] / 1000
        cpu_us, gpu_us = defaultdict(float), defaultdict(float)
        for event in trace["events"]:
            name = event["name"]
            track = tracks[event["trackId"]]
            if name in cpu_names and track["type"] == "CpuThread":
                elapsed = max(0, min(event["endUs"], end) - max(event["startUs"], begin))
                if elapsed > 0:
                    cpu_us[cpu_key(event)] += elapsed
            if name in gpu_names and track["type"] == "GpuQueue" and event["logicalFrameIndex"] == index:
                gpu_us[f"{track['name']}/{name}"] += event["durationUs"]
        for key, elapsed in cpu_us.items():
            if not isclose(cpu[key]["inclusiveUs"][position], elapsed, abs_tol=0.1):
                raise ValueError(f"CPU host-window integral differs from the trace for frame {index}: {key}")
            checked_cpu += 1
        for key, elapsed in gpu_us.items():
            if not isclose(gpu[key][position], elapsed, abs_tol=0.1):
                raise ValueError(f"GPU logical-frame integral differs from the trace for frame {index}: {key}")
            checked_gpu += 1
    if capture["accepted"] and (not checked_cpu or not checked_gpu):
        raise ValueError("no retained CPU/GPU intervals for the scope-series oracle")
    return {"sampleCount": len(indices), "cpuScopeSeries": len(cpu), "gpuScopeSeries": len(gpu),
            "rawTraceFrames": len(selected), "cpuScopeIntegrals": checked_cpu, "gpuScopeIntegrals": checked_gpu}


def summarize(profile):
    capture = read_json(profile / "profile_capture.json")
    trace = read_json(profile / "profiler_trace.json")
    frames = {row["frameIndex"]: row for row in trace["frames"]}
    tracks = {row["trackId"]: row for row in trace["tracks"]}
    scopes = defaultdict(lambda: defaultdict(list))
    for event in trace["events"]:
        scopes[event["logicalFrameIndex"]][event["name"]].append(event)

    def event(frame, name):
        matches = scopes[frame][name]
        return matches[0] if len(matches) == 1 else None

    window_rows, chain = [], []
    previous = None
    cutoff_ns = max(trace["retainedStartNs"], trace["lossMetadataBeforeNs"])
    for sample in capture["samples"]:
        index = sample["frameIndex"]
        present = sample["presentQueuedNs"]
        interval = None
        if (previous and previous["frameIndex"] + 1 == index and
                previous["presentCount"] == sample["presentCount"] == 1 and present > previous["presentQueuedNs"] > 0):
            interval = (present - previous["presentQueuedNs"]) / 1e6
        previous = sample
        spans = sample["gpuQueueSpansUs"]
        window_rows.append({
            "frame": index, "main_elapsed_ms": sample["cpuUs"] / 1000,
            "gpu_recorded_span_ms": sample["gpuUs"] / 1000, "present_interval_ms": interval,
            "rendered_graphics_span_ms": ((spans["graphics"]["lastUs"] - spans["graphics"]["firstUs"]) / 1000
                                          if spans["graphics"] else None),
            "rendered_compute_span_ms": ((spans["compute"]["lastUs"] - spans["compute"]["firstUs"]) / 1000
                                         if spans["compute"] else None),
        })
        current, producer, retired = (frames.get(index - offset) for offset in range(3))
        if not all(frame and frame["frameStartNs"] > cutoff_ns and not frame["overflow"]
                   and not frame["droppedCpuEvents"] and not frame["droppedGpuEvents"]
                   and frame["gpuStatus"] == "Complete" for frame in (current, producer, retired)):
            continue
        main_wait = event(index, "Render::WaitPreviousFrameOutcome")
        producer_fence = event(index - 1, "Vulkan::WaitFence.FrameGraph")
        slot_fence = event(index, "Vulkan::WaitFence.FrameGraph")
        retired_overlay = event(index - 2, "Editor Overlay")
        retired_transfer = event(index - 2, "Editor WSI Transfer")
        if (not all((main_wait, producer_fence, slot_fence, retired_overlay, retired_transfer)) or
                not retired["cpuGpuTimelineCorrelated"] or
                any(part["clockDomain"] != "Host" for part in (retired_overlay, retired_transfer))):
            continue
        overlap = max(0, min(main_wait["endUs"], producer_fence["endUs"]) -
                      max(main_wait["startUs"], producer_fence["startUs"]))
        chain.append({
            "frame": index,
            "previous_render_frame": index - 1,
            "retired_slot_frame": index - 2,
            "main_wait_ms": main_wait["durationUs"] / 1000,
            "main_wait_end_after_previous_render_end_ms": (main_wait["endUs"] - producer["renderEndNs"] / 1000) / 1000,
            "main_wait_overlap_previous_render_fence_ms": overlap / 1000,
            "render_slot_fence_ms": slot_fence["durationUs"] / 1000,
            "render_fence_end_after_retired_overlay_ms": (slot_fence["endUs"] - retired_overlay["endUs"]) / 1000,
            "render_fence_end_after_retired_transfer_ms": (slot_fence["endUs"] - retired_transfer["endUs"]) / 1000,
            "retired_gpu_clock_max_deviation_ms": retired["gpuCalibrationMaxDeviationNs"] / 1e6,
        })
    write_csv(profile / "measurement_frames.csv", window_rows)
    write_csv(profile / "retained_wait_chain.csv", chain)
    result = {
        "units": "microseconds except waitChain.medianMs and framesPerSecond",
        "accepted": capture["accepted"],
        "sampleCount": capture["sampleCount"],
        "invalidFrames": capture["invalidFrames"],
        "missingFrames": capture["missingFrames"],
        "completeCpuGpuClockFramesInTrace": sum(frame["cpuGpuTimelineCorrelated"] for frame in trace["frames"]),
        "main": capture["mainWorkUs"],
        "gpuRecordedSpan": capture["gpuTimestampSpanUs"],
        "present": capture["presentQueueTiming"],
        "scopeSeriesVerification": verify_scope_series(profile, capture, trace, tracks, cutoff_ns),
        "cpuPhases": [{key: scope[key] for key in ("trackId", "track", "name", "inclusiveUs", "exclusiveUs", "callsPerFrame")}
                      for scope in capture["cpuScopes"] if scope["name"].startswith("Profiler::")
                      or scope["name"] in ("Editor::ProfilerWindow", "Render::WaitPreviousFrameOutcome",
                                           "Vulkan::WaitFence.FrameGraph", "Render::BuildFrame", "Cloth::CompleteFrame")],
        "waitChain": {
            "rows": len(chain),
            "scope": "Current two-slot Editor. GPU tail is a calibrated observation, not a Vulkan fence signal.",
            "medianMs": {key: median(row[key] for row in chain) for key in chain[0] if key.endswith("_ms")} if chain else {},
        },
    }
    (profile / "editor_profile_analysis.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("profile", type=Path, nargs="+")
    for directory in parser.parse_args().profile:
        if (directory / "cadence.json").exists():
            summarize_cadence(directory)
        else:
            summarize(directory)
