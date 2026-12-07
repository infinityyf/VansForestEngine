"""Summarize native steady-window scopes without treating GPU envelopes as FPS."""
import argparse
import hashlib
import json
from pathlib import Path


def read_run(root):
    path = root / "data/profile_capture.json"
    raw = path.read_bytes()
    data = json.loads(raw)
    assert data["accepted"] and data["phase"] == "complete"
    assert data["presentQueueTiming"]["comparable"]
    result = {"source": str(path), "sha256": hashlib.sha256(raw).hexdigest(),
              "samples": data["sampleCount"], "present": data["presentQueueTiming"],
              "main_work_us": data["mainWorkUs"], "rendering": data["metadata"]["rendering"],
              "cpu_per_frame": [], "gpu_per_frame_us": {},
              "scope": "Native detailed profiler steady window; recorded GPU scopes overlap and are not additive critical-frame time"}
    for row in data["cpuScopes"]:
        if "Crowd::" in row["name"] or row["name"] in ("Script::Update", "Script::UpdateCameraScripts"):
            result["cpu_per_frame"].append({k: row[k] for k in ("name", "track", "inclusiveUs", "exclusiveUs", "callsPerFrame")})
    result["gpu_per_frame_us"] = {k: v for k, v in data["gpuScopesUs"].items() if "Crowd" in k}
    memory = root / "data/gpu_memory_snapshot.json"
    if memory.is_file():
        result["gpu_memory"] = json.loads(memory.read_bytes())
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--baseline", type=Path, required=True)
    parser.add_argument("--enabled", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    before, after = read_run(args.baseline), read_run(args.enabled)
    assert before["rendering"] == after["rendering"], "Render settings differ"
    b, a = before["present"]["intervalUs"]["mean"], after["present"]["intervalUs"]["mean"]
    report = {"baseline": before, "enabled": after,
              "mean_present_delta_us": a - b, "mean_present_delta_percent": (a / b - 1) * 100,
              "limits": "Same binary and content, purpose manager disabled at startup versus enabled. Agent positions and visible collection change with behavior; total scene delta is screening evidence, not isolated algorithm causality or complete 60FPS acceptance."}
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({"baseline_fps": before["present"]["renderedFramesPerSecond"],
                      "enabled_fps": after["present"]["renderedFramesPerSecond"],
                      "mean_present_delta_us": report["mean_present_delta_us"],
                      "mean_present_delta_percent": report["mean_present_delta_percent"]}))


if __name__ == "__main__":
    main()
