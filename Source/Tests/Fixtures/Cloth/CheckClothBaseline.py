"""Validate uninstrumented reference and adverse runs from --cloth-source-physics."""
import argparse
import hashlib
import json
import math
import statistics
from pathlib import Path


def require(valid, reason):
    if not valid:
        raise ValueError(reason)


def read_run(path, frames, expected_pass=True):
    run = json.loads((path / "cloth-source-physics.json").read_text(encoding="utf-8"))
    require(run["accepted"] is expected_pass, f"{path} result mismatch")
    require(run["profileEnabled"] is False, f"{path} includes profiler time")
    require(run["frames"] == frames == len(run["advanceMs"]), f"{path} incomplete")
    require(run["diagnosticFrames"] == 0, f"{path} diagnostics")
    names = {s["name"] for s in run["surfaces"]}
    require(len(run["surfaces"]) == len(names) == 45, f"{path} incomplete surface set")
    require(sum(s["particles"] for s in run["surfaces"]) == 14400, "Wrong proxy count")
    require(sum(s["renderVertices"] for s in run["surfaces"]) == 77250, "Wrong visible count")
    require(len(run["samples"]) == frames*45, "Missing samples")
    for f in range(frames):
        samples = run["samples"][f*45:(f+1)*45]
        require({s["name"] for s in samples} == names, f"{path} missing garment at frame {f}")
        for s in samples:
            require(s["frame"] == f and s["droppedSeconds"] == 0 and not s["diagnostic"],
                    f"{path} untrustworthy sample {s}")
            require(all(math.isfinite(s[field]) for field in ("meanZ", "stretch", "renderStretch")),
                    f"{path} nonfinite motion")
    return run


def statistics_ms(run):
    values = sorted(run["advanceMs"])
    require(all(math.isfinite(t) and t > 0 for t in values), "Invalid wall time")
    return dict(frames=len(values), p50=statistics.median(values),
                p95=values[math.ceil(.95*len(values))-1], p99=values[math.ceil(.99*len(values))-1])


def compare_motion(reference, other):
    require(reference["wind"] == other["wind"] and reference["fixedTimeStep"] == other["fixedTimeStep"],
            "Weather or time step changed")
    index = {(s["name"], s["frame"]): s for s in reference["samples"]}
    diff = {}
    for sample in other["samples"]:
        name = sample["name"]
        base = index.pop((name, sample["frame"]))
        require(base["steps"] == sample["steps"], "Simulation time changed")
        mm = abs(base["meanZ"] - sample["meanZ"]) * 1000
        row = diff.setdefault(name, dict(maximumMm=-1, sumSquared=0))
        if mm > row["maximumMm"]:
            row.update(maximumMm=mm, frame=sample["frame"])
        row["sumSquared"] += mm * mm
    require(not index, "Unpaired samples")
    for entry in diff.values():
        entry["rmsMm"] = math.sqrt(entry.pop("sumSquared") / reference["frames"])
    return diff


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("directory", type=Path)
    args = parser.parse_args()
    base = args.directory
    short = read_run(base / "smoke", 240)
    off = read_run(base / "off", 240, expected_pass=False)
    reference = read_run(base / "long", 1200)
    pink = read_run(base / "pink", 1200)
    failed = [s for s in off["surfaces"] if not s["visualEdgeLimitsPassed"]]
    require(len(failed) == 5 and all("PinkCloth" in s["name"] for s in failed), "Wrong negative control")
    worst = failed[0]["worstRenderEdge"]
    require(set(worst["vertices"]) == {1358, 997} and worst["frame"] == 135 and
            worst["displayLength"] / worst["restLength"] > 6.5, "Pink damage did not recur")
    diff = compare_motion(reference, pink)
    peak = max(diff, key=lambda name: diff[name]["maximumMm"])
    require("SmallRug" in peak and diff[peak]["maximumMm"] > 30, "Lost motion sensitivity")
    runs = dict(smoke=short, off=off, long=reference, pink=pink)
    summary = dict(wallTimeMs={name: statistics_ms(run) for name, run in runs.items()},
                   negativeControl=dict(failed=len(failed), firstEdge=worst),
                   meanZDeviation=diff, largestMotionChange=peak,
                   sha256={name: hashlib.sha256((base/name/"cloth-source-physics.json").read_bytes()).hexdigest()
                           for name in runs})
    (base/"reference-summary.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
    print(summary["wallTimeMs"], worst, peak, diff[peak])


if __name__ == "__main__":
    main()
