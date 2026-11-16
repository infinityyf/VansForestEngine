"""CPU analysis of paired native Terrain RVT attachment captures; does not run the engine.

Date: 2026-11-05. Type: validation tool. Status: ready for final candidate captures.
Baseline: DemoHall2 K03 close and street poses in RvtQualityPerf/DemoHall2.json.
Scope: raw pre-lighting attachments, fixed-pose spectral quality and approximate
footprint distributions. Actual request/residency and frame performance require
the native contract log, mapped page metadata and separate profiler evidence.
Supersedes: no renderer or acceptance evidence; preserves the StableNormal128 FFT method.
"""

import argparse
import json
from pathlib import Path

import numpy as np


CAPTURES = ("Feedback_Close", "Feedback_Street")
CROP = (30, 550, 750, 150)


def read_attachments(directory, prefix):
    path = directory / (prefix + "_attachments.json")
    metadata = json.loads(path.read_text(encoding="utf-8-sig"))
    images = {}
    for item in metadata["attachments"]:
        dtype = {"uint8_unorm": "u1", "float16": "<f2", "float32": "<f4"}[item["type"]]
        value = np.fromfile(directory / item["file"], dtype=dtype).reshape(item["height"], item["width"], 4)
        value = value.astype(np.float32)
        if item["type"] == "uint8_unorm":
            value /= 255.0
        images[item["name"]] = value
    return images


def unpremultiplied_normal(image):
    return image[..., :3] / np.maximum(image[..., 3:4], 1e-6)


def spectrum(image, crop=CROP):
    x, y, width, height = crop
    normal = unpremultiplied_normal(image)[y:y + height, x:x + width][..., [0, 2]]
    if normal.shape[:2] != (height, width):
        raise ValueError("FFT crop lies outside the native attachment")
    centered = normal - normal.mean(axis=(0, 1))
    window = np.outer(np.hanning(height), np.hanning(width))
    transform = np.fft.fftshift(np.fft.fft2(centered * window[..., None], axes=(0, 1)), axes=(0, 1))
    power = (abs(transform) ** 2).sum(axis=2)
    fx, fy = np.meshgrid(np.fft.fftshift(np.fft.fftfreq(width)), np.fft.fftshift(np.fft.fftfreq(height)))
    radius = np.hypot(fx, fy)
    band = (radius >= .035) & (radius <= .45)
    direction = np.mod(np.degrees(np.arctan2(fy, fx)), 180)
    bins = np.minimum((direction / 5).astype(int), 35)
    density = np.array([power[band & (bins == index)].mean() for index in range(36)])
    radial_edges = np.linspace(.035, .45, 17)
    radial = [float(power[(radius >= lo) & (radius < hi)].mean()) for lo, hi in zip(radial_edges[:-1], radial_edges[1:])]
    return {
        "peakDensityOverMean": float(density.max() / density.mean()),
        "peakAngleDegrees": int(density.argmax()) * 5,
        "normalStdXZ": normal.std(axis=(0, 1)).tolist(),
        "totalBandPower": float(power[band].sum()),
        "angularDensity": density.tolist(),
        "radialFrequencyEdges": radial_edges.tolist(),
        "radialDensity": radial,
    }


def receiver_footprint(gbuffer, vertical_fov):
    """Replays the depth/nearer-neighbor rule without unavailable GBuffer1 receiver IDs.

    This is a density diagnostic, not proof of actual GPU requests. The raw capture
    does not include receiver filtering, occupancy, sparse 4x4 sample choice or
    resident fallback. Reported mask restricts evaluation to shared road pixels.
    """
    height, width = gbuffer.shape[:2]
    inverse_focal = 2 * np.tan(np.radians(vertical_fov) / 2) / height
    valid = gbuffer[..., 3] > 0
    coordinates = np.indices((height, width))
    steps = []
    for axis in (1, 0):
        coordinate = coordinates[axis]
        side = 1 - 2 * (coordinate & 1)
        paired_coordinate = np.clip(coordinate + side, 0, (width if axis else height) - 1)
        opposite_coordinate = np.clip(coordinate - side, 0, (width if axis else height) - 1)
        pair_index = (coordinates[0], paired_coordinate) if axis else (paired_coordinate, coordinates[1])
        opposite_index = (coordinates[0], opposite_coordinate) if axis else (opposite_coordinate, coordinates[1])
        paired = gbuffer[pair_index]
        opposite = gbuffer[opposite_index]
        paired_valid = valid[pair_index]
        opposite_valid = valid[opposite_index]
        paired_delta = paired[..., :3] - gbuffer[..., :3]
        opposite_delta = opposite[..., :3] - gbuffer[..., :3]
        depth_ok = abs(paired[..., 3] - gbuffer[..., 3]) <= gbuffer[..., 3] * max(8 * inverse_focal, .02)
        use_opposite = ~(paired_valid & depth_ok) & opposite_valid & (
            ~paired_valid | (np.linalg.norm(opposite_delta, axis=2) < np.linalg.norm(paired_delta, axis=2)))
        delta = np.where(use_opposite[..., None], opposite_delta, paired_delta)
        delta[~paired_valid & ~use_opposite] = 0
        steps.append(np.linalg.norm(delta[..., [0, 2]], axis=2))
    return np.maximum(np.maximum(steps[0], steps[1]), gbuffer[..., 3] * inverse_focal)


def evaluate_pair(directory, capture, density, vertical_fov):
    on = read_attachments(directory, capture + "_On")
    off = read_attachments(directory, capture + "_Off")
    delta_world = np.linalg.norm(on["GBuffer2"][..., :3] - off["GBuffer2"][..., :3], axis=2)
    mask = (on["DecalColor"][..., 3] > .99) & (off["DecalColor"][..., 3] > .99)
    mask &= (on["DecalColor"][..., :3].max(axis=2) < .2) & (off["DecalColor"][..., :3].max(axis=2) < .2)
    mask &= (on["GBuffer2"][..., 3] > 0) & (off["GBuffer2"][..., 3] > 0) & (delta_world < .05)
    if not mask.any():
        raise ValueError("No shared full-alpha road pixels found")
    normal_on = unpremultiplied_normal(on["DecalNormal"])
    normal_off = unpremultiplied_normal(off["DecalNormal"])
    unit_on = normal_on / np.maximum(np.linalg.norm(normal_on, axis=2, keepdims=True), 1e-6)
    unit_off = normal_off / np.maximum(np.linalg.norm(normal_off, axis=2, keepdims=True), 1e-6)
    angles = np.degrees(np.arccos(np.clip((unit_on * unit_off).sum(axis=2), -1, 1)))
    footprint = receiver_footprint(on["GBuffer2"], vertical_fov)
    result = {
        "matchedRoadPixels": int(mask.sum()),
        "matchedWorldDeltaP50P95Metres": np.percentile(delta_world[mask], [50, 95]).tolist(),
        "deltaRms": {key: np.sqrt(np.mean((on[key][mask] - off[key][mask]) ** 2, axis=0)).tolist() for key in on},
        "deltaMean": {key: np.mean(on[key][mask] - off[key][mask], axis=0).tolist() for key in on},
        "normalAngleP50P95Degrees": np.percentile(angles[mask], [50, 95]).tolist(),
        "approximateWorldFootprintP5P50P95Metres": np.percentile(footprint[mask], [5, 50, 95]).tolist(),
        "approximateMip0MagnificationFraction": float((footprint[mask] * density < 1).mean()),
        "approximateDesiredMipHistogram": np.bincount(np.minimum(31, np.floor(np.log2(np.maximum(footprint[mask] * density, 1))).astype(int)), minlength=16).tolist(),
    }
    depth = on["GBuffer2"][..., 3]
    bins = []
    for lo, hi in ((0, 2), (2, 4), (4, 8), (8, 16), (16, 32), (32, 64), (64, 1e9)):
        selected = mask & (depth >= lo) & (depth < hi)
        if not selected.any():
            continue
        bins.append({
            "linearDepthRangeMetres": [lo, hi if hi < 1e9 else None], "pixels": int(selected.sum()),
            "normalStdXZOn": normal_on[selected][:, [0, 2]].std(axis=0).tolist(),
            "normalStdXZOff": normal_off[selected][:, [0, 2]].std(axis=0).tolist(),
            "normalAngleP50P95Degrees": np.percentile(angles[selected], [50, 95]).tolist(),
            "roughnessStdOnOff": [float(on["DecalRoughness"][..., 0][selected].std()), float(off["DecalRoughness"][..., 0][selected].std())],
        })
    result["byDepth"] = bins
    if capture == "Feedback_Close":
        result["spectral"] = {"On": spectrum(on["DecalNormal"]), "Off": spectrum(off["DecalNormal"])}
        result["spectralBandPowerOnOverOff"] = result["spectral"]["On"]["totalBandPower"] / result["spectral"]["Off"]["totalBandPower"]
    return result


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--candidate-dir", type=Path, required=True)
    parser.add_argument("--baseline-dir", type=Path)
    workspace = Path(__file__).resolve().parents[7]
    parser.add_argument("--output", type=Path,
                        default=workspace / "EngineDoc/07_Evidence/Terrain/TerrainRVT_QualityPerf_20261105/QualityAnalysis.json")
    parser.add_argument("--density", type=float, default=512)
    parser.add_argument("--baseline-density", type=float, default=128)
    parser.add_argument("--vertical-fov", type=float, default=55)
    args = parser.parse_args()
    result = {
        "date": "2026-11-05", "type": "native attachment quality analysis", "status": "measured raw-attachment evidence",
        "method": {"fftCropXYWH": CROP, "frequencyBandCyclesPerPixel": [.035, .45], "angularBinDegrees": 5,
                   "roadMask": "Both alpha>.99, both maxRGB<.2, both positive depth, world position difference<.05m",
                   "scope": "Same fixed pose; internal raster pixels and pre-lighting attachments. Temporal jitter and filtering prevent exact pixel equivalence. Angular normal error alone is not an acceptance gate.",
                   "footprintLimitations": "GBuffer1 receiver IDs, occupancy and sparse feedback positions unavailable; density histogram is approximate and does not replace actual GPU mip/page feedback."},
        "candidateDirectory": str(args.candidate_dir.resolve()), "candidateDensityTexelsPerMetre": args.density,
        "candidate": {capture: evaluate_pair(args.candidate_dir, capture, args.density, args.vertical_fov) for capture in CAPTURES},
    }
    if args.baseline_dir:
        result["baselineDirectory"] = str(args.baseline_dir.resolve())
        result["baselineDensityTexelsPerMetre"] = args.baseline_density
        result["baseline"] = {capture: evaluate_pair(args.baseline_dir, capture, args.baseline_density, args.vertical_fov) for capture in CAPTURES}
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, ensure_ascii=False, indent=2), encoding="utf-8")
    print(json.dumps({key: {"matchedRoadPixels": value["matchedRoadPixels"],
                           "normalAngleP50P95Degrees": value["normalAngleP50P95Degrees"],
                           "spectralBandPowerOnOverOff": value.get("spectralBandPowerOnOverOff"),
                           "peakDensityOnOff": [value["spectral"][mode]["peakDensityOverMean"] for mode in ("On", "Off")] if "spectral" in value else None}
                      for key, value in result["candidate"].items()}, indent=2))


if __name__ == "__main__":
    main()
