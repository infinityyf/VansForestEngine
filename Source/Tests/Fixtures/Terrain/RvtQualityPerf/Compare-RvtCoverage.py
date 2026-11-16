"""2026-11-05 CPU counterfactual admission study; never runs the renderer.

The isolated C++ executable includes the production pair-selection helper.
Captured decal alpha approximates PCG receiver coverage because GBuffer1 and
the GPU occupancy mask were not exported. This is not GPU request evidence.
"""
import argparse
import collections
import json
from pathlib import Path
import runpy
import subprocess

import numpy as np


def key(mip, x, z):
    return (int(mip) * 4096 + int(x)) * 4096 + int(z) + 1


def simulate(executable, data_path, budget, resident, resident_path):
    resident_path.write_text("\n".join(str(x) for x in sorted(resident)), encoding="ascii")
    result = subprocess.run([str(executable), str(data_path), str(budget), str(resident_path)], check=True, capture_output=True, text=True)
    return json.loads(result.stdout)


def capture_data(reader, footprint_reader, directory, scene, mask_mode):
    images = reader(directory, "Feedback_" + scene + "_Off")
    g = images["GBuffer2"]
    color = images["DecalColor"]
    valid = (g[..., 3] > 0) & (color[..., 3] > .99)
    if mask_mode == "darkRoad":
        valid &= color[..., :3].max(axis=2) < .2
    else:
        valid = (g[..., 3] > 0) & (np.maximum.reduce([images[name][..., 3] for name in
            ("DecalColor", "DecalNormal", "DecalRoughness")]) > .01)
    footprint = footprint_reader(g, 55)
    height, width = valid.shape
    oy, ox = np.meshgrid(np.arange(0, height, 4), np.arange(0, width, 4), indexing="ij")
    sy = np.full(oy.shape, -1)
    sx = np.full(ox.shape, -1)
    for dx, dy in ((1, 1), (2, 0), (0, 2), (3, 3)):
        x, y = np.minimum(ox + dx, width - 1), np.minimum(oy + dy, height - 1)
        use = (sy < 0) & valid[y, x]
        sy[use], sx[use] = y[use], x[use]
    use = sy >= 0
    sy, sx = sy[use], sx[use]
    uv = g[sy, sx][:, [0, 2]] / 2048 + .5
    within = (uv >= 0).all(axis=1) & (uv <= 1).all(axis=1)
    sy, sx, uv = sy[within], sx[within], uv[within]
    lod = np.clip(np.log2(np.maximum(footprint[sy, sx] * 512, 1)), 0, 12)
    mips = lod.astype(int)
    addresses = np.empty((len(mips), 13), dtype=np.uint32)
    requests = collections.Counter()
    for mip in range(13):
        axis = 4096 >> mip
        tile = np.minimum((uv * axis).astype(int), axis - 1)
        addresses[:, mip] = (mip * 4096 + tile[:, 0]) * 4096 + tile[:, 1] + 1
    rows = np.arange(len(mips))
    floor = addresses[rows, mips]
    ceil = addresses[rows, np.minimum(mips + 1, 12)]
    for value, count in zip(*np.unique(floor, return_counts=True)):
        requests[int(value)] += int(count)
    for value, count in zip(*np.unique(ceil[mips < 12], return_counts=True)):
        requests[int(value)] += int(count)
    return {"requests": requests, "addresses": addresses, "floor": floor, "ceil": ceil,
            "mips": mips, "depth": g[sy, sx, 3], "samples": len(mips)}


def decode(value):
    value -= 1
    return value // (4096 * 4096), (value // 4096) % 4096, value % 4096


def evaluate(data, result):
    selected = set(result["selected"])
    pair = np.isin(data["floor"], result["selected"]) & np.isin(data["ceil"], result["selected"])
    available = np.isin(data["addresses"], result["selected"])
    valid_mip = np.arange(13)[None, :] >= data["mips"][:, None]
    choices = np.where(available & valid_mip, np.arange(13), 99)
    resolved = choices.min(axis=1)
    error = resolved - data["mips"]
    error[resolved == 99] = 99
    out = {"selectedSlots": len(selected), "coveragePages": result["coverage"],
           "floorPairSamples": int(pair.sum()), "floorPairFraction": float(pair.mean()),
           "missingAnyFallbackSamples": int((resolved == 99).sum()),
           "coarseningMipErrorP50P95": np.percentile(error, [50, 95]).tolist(),
           "coarseningMoreThanTwoMipsSamples": int((error > 2).sum()), "selectedKeys": sorted(selected)}
    seed_pages = [decode(x["key"]) for x in result["coverage"]]
    out["redundantNestedCoveragePages"] = sum(any(other[0] > p[0] and p[1] >> (other[0] - p[0]) == other[1]
        and p[2] >> (other[0] - p[0]) == other[2] for other in seed_pages) for p in seed_pages)
    probe = np.array([515.15, 109.92]) / 2048 + .5
    probe_keys = []
    for mip in range(13):
        axis = 4096 >> mip
        tile = np.minimum((probe * axis).astype(int), axis - 1)
        if key(mip, *tile) in selected:
            probe_keys.append(mip)
    out["probeMappedMips"] = probe_keys
    out["probeM1M2"] = 1 in probe_keys and 2 in probe_keys
    groups = []
    for lo, hi in ((0, 2), (2, 4), (4, 8), (8, 16), (16, 32), (32, 64), (64, 1e9)):
        chosen = (data["depth"] >= lo) & (data["depth"] < hi)
        if chosen.any():
            groups.append({"depthMetres": [lo, hi if hi < 1e9 else None], "samples": int(chosen.sum()),
                "floorPairFraction": float(pair[chosen].mean()), "meanCoarseningMips": float(error[chosen].mean()),
                "moreThanTwoMipsSamples": int((error[chosen] > 2).sum())})
    out["byDepth"] = groups
    out["_pairMask"] = pair
    out["_error"] = error
    return out


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--capture-dir", type=Path, required=True)
    parser.add_argument("--selector-exe", type=Path, required=True)
    parser.add_argument("--output-dir", type=Path, required=True)
    args = parser.parse_args()
    args.output_dir.mkdir(parents=True, exist_ok=True)
    quality = runpy.run_path(str(Path(__file__).with_name("Analyze-RvtQuality.py")))
    report = {"date": "2026-11-05", "type": "CPU counterfactual selection study", "status": "approximate input; not GPU or visual acceptance",
        "scope": "Actual production pair helper, same32slots and512density. Decal alpha approximates receivers; GBuffer1/occupancy and non-decal tile demand unavailable. Capture Off avoids caching opacity influencing the mask. Admission is instant; no bake latency, in-flight pins or complete physical LRU simulation.",
        "history": "Close -> Street -> Close, up to16 CPU admission iterations each. Resident hysteresis uses preceding selected keys.", "masks": {}}
    for mode in ("darkRoad", "anyDecal"):
        datasets = {scene: capture_data(quality["read_attachments"], quality["receiver_footprint"], args.capture_dir, scene, mode) for scene in ("Close", "Street")}
        inputs = {}
        for scene, data in datasets.items():
            path = args.output_dir / (mode + scene + "Requests.txt")
            lines = [f"4096 32 {len(data['requests'])}"]
            lines += ["%u %u %u %u" % (*decode(value), count) for value, count in sorted(data["requests"].items())]
            path.write_text("\n".join(lines), encoding="ascii")
            inputs[scene] = path
        policies = {}
        for budget in (8, 1):
            resident, phases = set(), []
            for phase, scene in enumerate(("Close", "Street", "Close")):
                for iteration in range(16):
                    result = simulate(args.selector_exe, inputs[scene], budget, resident, args.output_dir / "ResidentKeys.txt")
                    following = set(result["selected"])
                    if following == resident:
                        break
                    resident = following
                evaluated = evaluate(datasets[scene], result)
                evaluated.update({"phase": phase, "scene": scene, "admissionIterations": iteration + 1,
                                  "samples": datasets[scene]["samples"], "inputAddresses": len(datasets[scene]["requests"])})
                phases.append(evaluated)
            policies[str(budget)] = phases
        comparisons = []
        for old, new in zip(policies["8"], policies["1"]):
            gained = new["_pairMask"] & ~old["_pairMask"]
            lost = old["_pairMask"] & ~new["_pairMask"]
            data = datasets[new["scene"]]
            comparisons.append({"phase": new["phase"], "scene": new["scene"],
                "gainedPairSamples": int(gained.sum()), "lostPairSamples": int(lost.sum()),
                "gainedDepthP50P95": np.percentile(data["depth"][gained], [50, 95]).tolist() if gained.any() else [],
                "lostDepthP50P95": np.percentile(data["depth"][lost], [50, 95]).tolist() if lost.any() else [],
                "worseThanOldSamples": int((new["_error"] > old["_error"]).sum()),
                "betterThanOldSamples": int((new["_error"] < old["_error"]).sum())})
        for phases in policies.values():
            for phase in phases:
                phase.pop("_pairMask")
                phase.pop("_error")
        report["masks"][mode] = {"policies": policies, "comparison": comparisons}
    path = args.output_dir / "CoverageBudgetComparison.json"
    path.write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps({mode: {"comparison": data["comparison"], "summary": {policy: [{"scene": p["scene"],
        "coverage": len(p["coveragePages"]), "nested": p["redundantNestedCoveragePages"], "pairFraction": p["floorPairFraction"],
        "probeM1M2": p["probeM1M2"], "probeMips": p["probeMappedMips"]} for p in phases] for policy, phases in data["policies"].items()}}
        for mode, data in report["masks"].items()}, indent=2))


if __name__ == "__main__":
    main()
