"""Summarize accepted native RVT captures and retain per-frame timing evidence."""
import argparse
import csv
import gzip
import hashlib
import json
import math
import re
import statistics
from collections import defaultdict
from pathlib import Path


def read_json(path):
    if not path.is_file():
        return None
    return json.loads(path.read_text(encoding="utf-8-sig"))


def stats_ms(values):
    values = sorted(value / 1000 for value in values if value is not None)
    if not values:
        return {"count": 0}
    def percentile(fraction):
        index = fraction * (len(values) - 1)
        first, last = math.floor(index), math.ceil(index)
        return values[first] + (values[last] - values[first]) * (index - first)
    return {"count": len(values), "mean": statistics.fmean(values), "median": statistics.median(values),
            "p95": percentile(.95), "p99": percentile(.99), "minimum": values[0], "maximum": values[-1]}


def union_us(spans):
    last = -math.inf
    total = 0.0
    for start, end in sorted(spans):
        total += max(0, end - max(start, last))
        last = max(last, end)
    return total


def aggregate_ms(values, count):
    return {"count": count, **{key: value / 1000 for key, value in values.items()}}


def selected_gpu(name):
    return "RVT" in name or name in {"GBuffer Terrain", "Decal Pass", "GBuffer Pass", "GBuffer Material", "Graphics Frame Tail"}


def selected_cpu(name):
    return "Terrain RVT" in name or name in {"Frame::Upload.RecordCommands", "Vulkan::RetireSlot.BeforeAcquire", "Vulkan::AcquireSwapchainImage"}


def load_trace(path):
    if path.is_file():
        payload = path.read_bytes()
    elif path.with_suffix(path.suffix + ".gz").is_file():
        with gzip.open(path.with_suffix(path.suffix + ".gz"), "rb") as stream:
            payload = stream.read()
    else:
        return None, None
    return json.loads(payload), hashlib.sha256(payload).hexdigest()


def verify_runtime(folder, launch, profile):
    lines = []
    for path in (folder / "native.log", folder / "native.stderr.log"):
        if path.is_file():
            lines.extend(path.read_text(encoding="utf-8", errors="replace").splitlines())
    issues = []
    camera = None
    prefix = "Automation Play camera" if launch.get("mode") == "Play" else "Preview camera pose"
    expected_pose = [float(value) for value in launch.get("cameraPose", "").split()]
    for line in lines:
        if prefix.lower() in line.lower() and "position=" in line:
            values = [float(value) for value in re.findall(r"[-+]?\d+(?:\.\d+)?(?:[eE][-+]?\d+)?", line.split("position=", 1)[1])]
            if len(expected_pose) == 6 and len(values) >= 6 and all(abs(a - b) <= .001 for a, b in zip(expected_pose, values)):
                camera = values[:6]
    if camera is None:
        issues.append("native camera application was not verified")

    upscaler = None
    pattern = re.compile(r"\[Upscaler\] desired=(\S+) effective=(\S+) quality=(\S+) output=(\d+)x(\d+) render=(\d+)x(\d+) mipBias=([-+\d.]+)")
    for line in lines:
        match = pattern.search(line)
        if match:
            desired, effective, quality, width, height, render_width, render_height, bias = match.groups()
            upscaler = {"desired": desired, "effective": effective, "quality": quality,
                        "output": [int(width), int(height)], "render": [int(render_width), int(render_height)],
                        "mipBias": float(bias)}
    settings = launch.get("projectRenderSettings", {})
    requested = settings.get("upscaler", {})
    resolution = settings.get("outputResolution", {})
    expected_output = [resolution.get("width"), resolution.get("height")]
    expected_quality = "NativeAA" if requested.get("backend") == "Off" else requested.get("quality")
    if upscaler is None or upscaler["desired"] != requested.get("backend") or upscaler["effective"] != requested.get("backend") or upscaler["quality"] != expected_quality or upscaler["output"] != expected_output:
        issues.append("final native upscaler/output does not match the requested rendering configuration")
    elif not all(value > 0 for value in upscaler["render"]):
        issues.append("native render extent is invalid")

    scene = launch.get("scene", "").replace("\\", "/")
    scene_verified = bool(scene) and any("Loading deferred scene" in line and scene in line.replace("\\", "/") for line in lines)
    if not scene_verified:
        issues.append("native scene load was not verified")
    rvt = (profile.get("metadata") or {}).get("terrainRvt", {})
    if "rvt" in launch and (not rvt.get("available") or rvt.get("effective") != (launch["rvt"] == "On")):
        issues.append("accepted render-frame RVT state differs from the requested On/Off state")
    errors = [line for line in lines if "[ERROR]" in line or "VUID-" in line]
    if errors:
        issues.append("native run reported errors")
    return {"camera": camera, "upscaler": upscaler, "sceneVerified": scene_verified,
            "rvt": rvt, "nativeErrorCount": len(errors), "nativeErrors": errors[:30]}, issues


def summarize(folder):
    launch, exit_info = read_json(folder / "launch.json"), read_json(folder / "exit.json")
    profile = read_json(folder / "profile/profile_capture.json")
    issues = []
    diagnostic_issues = []
    if not launch:
        issues.append("launch metadata missing")
        launch = {}
    if not exit_info:
        issues.append("exit metadata missing")
    elif exit_info.get("exitCode") != 0 or exit_info.get("timedOut"):
        issues.append("native run failed or timed out")
    if exit_info:
        for name in ("sourcePreserved", "fixtureRestored", "stagedShadersPreserved", "binariesPreserved"):
            if not exit_info.get(name):
                issues.append(name + " is false or missing")
    if not profile:
        issues.append("profile missing")
        return {"run": str(folder), "usable": False, "issues": issues}
    if not profile.get("accepted") or profile.get("phase", "").lower() != "complete":
        issues.append("native stable timing capture was not accepted")
    samples = profile.get("samples", [])
    if len(samples) < launch.get("measurementFrames", 1):
        issues.append("fewer accepted timing samples than requested")
    runtime, runtime_issues = verify_runtime(folder, launch, profile)
    issues.extend(runtime_issues)
    sample_ids = {sample["frameIndex"] for sample in samples}
    rows = {sample["frameIndex"]: {"frameIndex": sample["frameIndex"], "mainWorkMs": sample["cpuUs"] / 1000,
            "gpuTimestampSpanMs": sample["gpuUs"] / 1000} for sample in samples}
    presents = []
    for first, second in zip(samples, samples[1:]):
        if second["frameIndex"] == first["frameIndex"] + 1 and first.get("presentCount") == second.get("presentCount") == 1:
            delta = second.get("presentQueuedNs", 0) - first.get("presentQueuedNs", 0)
            if delta > 0:
                presents.append(delta / 1000)
                rows[second["frameIndex"]]["presentEnqueueIntervalMs"] = delta / 1e6
    trace, trace_hash = load_trace(folder / "profile/profiler_trace.json")
    per_frame = defaultdict(lambda: defaultdict(float))
    target_spans = defaultdict(lambda: defaultdict(list))
    retained = set()
    if trace:
        tracks = {track["trackId"]: track for track in trace["tracks"]}
        valid = {frame["frameIndex"] for frame in trace["frames"] if frame["frameIndex"] in sample_ids and
                 frame.get("gpuStatus", "").lower() == "complete" and not frame.get("overflow") and
                 not frame.get("droppedCpuEvents") and not frame.get("droppedGpuEvents")}
        anchors = defaultdict(set)
        for event in trace["events"]:
            frame_id = event["logicalFrameIndex"]
            if frame_id not in valid:
                continue
            track = tracks.get(event["trackId"], {})
            name = event["name"]
            gpu = track.get("type") == "GpuQueue"
            if gpu and name in {"GBuffer Pass", "Graphics Frame Tail"}:
                anchors[frame_id].add(name)
            if (gpu and selected_gpu(name)) or (not gpu and selected_cpu(name)):
                key = ("GPU/" if gpu else "CPU/") + track.get("name", "unknown") + "/" + name
                per_frame[frame_id][key] += event["durationUs"]
                if gpu and ("RVT" in name or name in {"GBuffer Terrain", "Decal Pass"}):
                    target_spans[frame_id][track.get("name", "unknown")].append((event["startUs"], event["endUs"]))
        retained = {frame_id for frame_id in valid if anchors[frame_id] == {"GBuffer Pass", "Graphics Frame Tail"}}
        keys = sorted({key for frame_id in retained for key in per_frame[frame_id]})
        target_tracks = sorted({track for frame_id in retained for track in target_spans[frame_id]})
        for frame_id in retained:
            for key in keys:
                rows[frame_id][key + "Ms"] = per_frame[frame_id].get(key, 0) / 1000
            for track in target_tracks:
                rows[frame_id]["GPU/" + track + "/TerrainDecalRvtUnionMs"] = union_us(target_spans[frame_id].get(track, [])) / 1000
    else:
        diagnostic_issues.append("scope trace missing; full capture aggregates remain available")
        keys, target_tracks = [], []
    memory = read_json(folder / "profile/gpu_memory_snapshot.json")
    memory_fields = ("allocationBytes", "blockBytes", "deviceLocalAllocationBytes", "deviceLocalBlockBytes")
    memory_result = None
    if memory:
        memory_result = {
            "source": memory.get("source"), "samplePoint": memory.get("samplePoint"),
            "allocationCount": memory.get("allocationCount"), "blockCount": memory.get("blockCount"),
            "bytes": {key: memory[key] for key in memory_fields if key in memory},
            "MiB": {key: memory[key] / (1024 * 1024) for key in memory_fields if key in memory},
        }
    else:
        diagnostic_issues.append("post-capture VMA snapshot missing")
    full_gpu = {key: aggregate_ms(values, len(samples)) for key, values in profile.get("gpuScopesUs", {}).items()
                if selected_gpu(key.rsplit("/", 1)[-1])}
    full_cpu = [{"track": scope["track"], "name": scope["name"], "wait": scope.get("wait", False),
                 "inclusiveMs": aggregate_ms(scope["inclusiveUs"], len(samples)),
                 "exclusiveMs": aggregate_ms(scope["exclusiveUs"], len(samples)),
                 "callsPerFrame": scope["callsPerFrame"]}
                for scope in profile.get("cpuScopes", []) if selected_cpu(scope["name"])]
    fields = ["frameIndex", "mainWorkMs", "gpuTimestampSpanMs", "presentEnqueueIntervalMs"] + sorted({key for row in rows.values() for key in row} -
              {"frameIndex", "mainWorkMs", "gpuTimestampSpanMs", "presentEnqueueIntervalMs"})
    csv_path = folder / "timing-frames.csv"
    with csv_path.open("w", newline="", encoding="utf-8") as stream:
        writer = csv.DictWriter(stream, fieldnames=fields)
        writer.writeheader()
        writer.writerows(rows[frame_id] for frame_id in sorted(rows))
    result = {
        "run": str(folder), "usable": not issues, "issues": issues, "diagnosticIssues": diagnostic_issues, "launch": launch,
        "sampleCount": len(samples), "retainedScopeFrames": len(retained),
        "scope": "Normal native Editor stable frames. GPU timestamp span and individual phase timings are separate from actual Present enqueue intervals.",
        "mainWorkMs": stats_ms([sample["cpuUs"] for sample in samples]),
        "gpuTimestampSpanMs": stats_ms([sample["gpuUs"] for sample in samples]),
        "presentEnqueueIntervalMs": stats_ms(presents),
        "presentEnqueueRateHz": 1e6 / statistics.fmean(presents) if presents else None,
        "fullCaptureGpuPhasesMs": full_gpu, "fullCaptureCpuPhases": full_cpu,
        "fullCaptureScopeAccounting": profile.get("scopeAccounting"),
        "retainedTailScope": "Only complete retained trace frames with both GBuffer Pass and Graphics Frame Tail anchors. Per-frame CSV scope columns are blank outside this tail.",
        "phaseTimingsMs": {key: stats_ms([per_frame[frame_id].get(key, 0) for frame_id in retained]) for key in keys},
        "phaseActiveFrames": {key: sum(per_frame[frame_id].get(key, 0) > 0 for frame_id in retained) for key in keys},
        "terrainDecalRvtUnionMs": {track: stats_ms([union_us(target_spans[frame_id].get(track, [])) for frame_id in retained]) for track in target_tracks},
        "profileMetadata": profile.get("metadata"), "memory": memory_result, "runtimeVerification": runtime,
        "traceSha256": trace_hash, "frameCsv": str(csv_path),
    }
    if len(retained) < 30:
        result["diagnosticIssues"].append("fewer than 30 retained complete scope frames; tail comparison is weak")
    result["nativeErrorCount"] = runtime["nativeErrorCount"]
    result["nativeErrors"] = runtime["nativeErrors"]
    return result


def compare(first, second):
    issues = []
    if not first.get("usable") or not second.get("usable"):
        issues.append("one or both captures unusable")
    left, right = first.get("launch", {}), second.get("launch", {})
    for field in ("mode", "cameraPose", "scene", "editorSha256", "runtimeSha256", "shaderHashesBefore", "authoringHashesBefore", "projectRenderSettings"):
        if left.get(field) != right.get(field):
            issues.append(field + " differs")
    actual_a = first.get("runtimeVerification", {})
    actual_b = second.get("runtimeVerification", {})
    if actual_a.get("upscaler") != actual_b.get("upscaler"):
        issues.append("actual native upscaler/render extent differs")
    comparisons = {}
    for key in ("mainWorkMs", "gpuTimestampSpanMs", "presentEnqueueIntervalMs"):
        a, b = first.get(key, {}), second.get(key, {})
        comparisons[key] = {stat: {"baseline": a.get(stat), "candidate": b.get(stat),
                                   "delta": b[stat] - a[stat] if stat in a and stat in b else None}
                            for stat in ("mean", "median", "p95", "p99")}
    memory_a = (first.get("memory") or {}).get("bytes", {})
    memory_b = (second.get("memory") or {}).get("bytes", {})
    memory_delta = {key: memory_b[key] - value for key, value in memory_a.items() if key in memory_b}
    return {"baseline": first["run"], "candidate": second["run"], "comparable": not issues,
            "issues": issues, "timingsMs": comparisons, "memoryDeltaBytes": memory_delta,
            "memoryDeltaMiB": {key: value / (1024 * 1024) for key, value in memory_delta.items()}}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("runs", nargs="+", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    summaries = [summarize(path.resolve()) for path in args.runs]
    comparisons = [compare(summaries[0], item) for item in summaries[1:]]
    args.output.write_text(json.dumps({"runs": summaries, "comparisons": comparisons}, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    for item in summaries:
        print(Path(item["run"]).name, "usable=" + str(item["usable"]), "samples=" + str(item.get("sampleCount", 0)))


if __name__ == "__main__":
    main()
