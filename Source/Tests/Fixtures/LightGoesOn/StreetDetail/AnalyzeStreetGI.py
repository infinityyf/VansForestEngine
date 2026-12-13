"""Read-only native GI before/after regression; never launches Editor or rewrites assets."""
from pathlib import Path
import argparse
import hashlib
import itertools
import json
import re
import sys

import numpy as np


LUMA = np.array([.2126, .7152, .0722], dtype=np.float32)
REGIONS = (2, 3)
SAMPLE_STRIDE = 16


def read_json(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def stats(values):
    values = np.asarray(values, dtype=np.float32)
    finite = values[np.isfinite(values)]
    return {"samples": int(values.size), "nonfinite": int(values.size - finite.size),
            **({"median": float(np.median(finite)), "p5": float(np.quantile(finite, .05)),
                "p95": float(np.quantile(finite, .95)), "max": float(np.max(finite))}
               if finite.size else {})}


def image(directory, capture, name):
    meta = capture["images"][name]
    if meta["layers"] != 1:
        raise ValueError(f"{name}: expected one receiver image layer")
    dtype = {"float16": "<f2", "float32": "<f4"}[meta["dtype"]]
    path = directory / (name + ".bin")
    if path.stat().st_size != meta["bytes"]:
        raise ValueError(f"{name}: raw image byte count differs from capture metadata")
    return np.memmap(path, dtype=dtype, mode="r").reshape(
        meta["height"], meta["width"], meta["components"])


def geometry_masks(position, normal):
    # 两轮使用完全相同的世界空间和正面法线条件，排除屋檐底面及窗侧框。
    p = position[..., :3]
    n = normal[..., :3].astype(np.float32)
    normal_length = np.linalg.norm(n, axis=-1)
    front = np.isfinite(p).all(-1) & np.isfinite(n).all(-1)
    front &= (n[..., 2] < -.5) & (normal_length > .8) & (normal_length < 1.2)
    base = front & (p[..., 0] >= 30) & (p[..., 0] <= 43.6)
    base &= (p[..., 2] >= 13.6) & (p[..., 2] <= 16) & (p[..., 1] >= .3) & (p[..., 1] <= 6.5)
    wall = base & (p[..., 2] >= 14.35) & (p[..., 2] <= 14.75)
    return {"facadeFront": base, "lowerWallFront": wall & (p[..., 1] < 2.4),
            "upperWallFront": wall & (p[..., 1] >= 3.2),
            "doorRecess": base & (p[..., 0] >= 35.3) & (p[..., 0] <= 37.8)
            & (p[..., 2] >= 15.1) & (p[..., 1] < 2.7)}


def validate_follow_view(run_directory, regions):
    """核验真实相机日志及现行滚动政策，不把运行时包络漂移当作作者参数变化。"""
    log_path = run_directory / "stdout.log"
    log = log_path.read_text(encoding="utf-8", errors="replace")
    pattern = (r"\[StreetDetailNative\] SAMPLE case=gi step=gi_backlit_facade_settled "
               r"t=([\d.]+)[^\r\n]* camera=([-\d.]+),([-\d.]+),([-\d.]+)")
    samples = [(float(match[0]), np.array([float(v) for v in match[1:]]))
               for match in re.findall(pattern, log)]
    recent = [(time, camera) for time, camera in samples if time >= samples[-1][0] - 5] if samples else []
    if len(recent) < 3:
        raise ValueError(f"{run_directory}: insufficient stationary camera log samples")
    cameras = np.array([camera for _, camera in recent])
    logged = cameras[-1]
    # Driver 以四位小数打印；容差只覆盖十进制舍入，不容许任意相机移动。
    rounding = .000051
    checks = {"loggedCameraStationary": bool(np.all(np.ptp(cameras, axis=0) <= .0001))}
    results = []
    for region in regions:
        counts = np.array(region["counts"], dtype=np.int64)
        spacing = region["minimum"][3]
        center = np.array(region["scrollWords"][1], dtype=np.uint32).view(np.float32)[:3].astype(np.float64)
        minimum = np.array(region["minimum"][:3])
        # 日志整个舍入区间必须落入同一格，避免边界处用GPU结果反证自己。
        low_origin = np.floor((logged - rounding) / spacing).astype(np.int64) - counts // 2
        high_origin = np.floor((logged + rounding) / spacing).astype(np.int64) - counts // 2
        origin = np.floor(center / spacing).astype(np.int64) - counts // 2
        expected_minimum = origin * spacing
        expected_ring = origin % counts
        expected_size = counts * spacing
        expected_blend_size = (counts - 4) * spacing
        expected_blend_minimum = center - expected_blend_size / 2
        index = region["index"]
        own_checks = {
            "centerMatchesCameraLogRounding": bool(np.all(np.abs(center - logged) <= rounding)),
            "cameraRoundingCannotChangeCell": bool(np.array_equal(low_origin, origin) and np.array_equal(high_origin, origin)),
            "physicalMinimumMatchesViewCell": bool(np.array_equal(minimum, expected_minimum)),
            "ringMatchesViewCell": bool(np.array_equal(region["ring"], expected_ring)),
            "physicalSizeMatchesCountsAndSpacing": bool(np.array_equal(region["sizeAndNormalBias"][:3], expected_size)),
            "blendSizeMatchesPolicy": bool(np.array_equal(region["blendSize"], expected_blend_size)),
            "continuousBlendMinimumMatchesView": bool(np.allclose(region["blendMin"], expected_blend_minimum, atol=.00001, rtol=0)),
        }
        checks.update({f"region{index}/" + key: value for key, value in own_checks.items()})
        results.append({"region": index, "capturedCenter": center.tolist(),
                        "cameraRoundedLog": logged.tolist(), "centerMinusLog": (center - logged).tolist(),
                        "derivedWorldCellOrigin": origin.tolist(), "expectedMinimum": expected_minimum.tolist(),
                        "expectedRing": expected_ring.tolist(), "checks": own_checks})
    return {"stdoutSHA256": sha(log_path), "lastFiveSecondSampleCount": len(recent),
            "loggedTimeRange": [recent[0][0], recent[-1][0]], "loggedCameraRange": np.ptp(cameras, axis=0).tolist(),
            "logRoundingTolerance": rounding, "checks": checks, "regions": results}


def author_region_parameters(regions):
    return [{"index": region["index"], "spacing": region["minimum"][3],
             "sizeAndNormalBias": region["sizeAndNormalBias"], "counts": region["counts"],
             "metadataWords": region["layoutRegionWords"][3], "traceWords": region["layoutRegionWords"][4],
             "scrollEnabled": region["scrollWords"][0][3]} for region in regions]


def physical_region_parameters(regions):
    return [{**{key: value for key, value in region.items() if key not in ("blendMin", "scrollWords")},
             "scrollHeaderWords": region["scrollWords"][0]} for region in regions]


def inspect(run_directory):
    directory = run_directory / "GIDiagnostic/gi_views"
    capture = read_json(directory / "capture.json")
    run = read_json(run_directory / "run.json")
    identity = capture["captureIdentity"]
    accepted = identity["latestAcceptedFrame"]
    queue = accepted["queueCPUInput"]
    frame = capture["renderFrame"]
    serial = queue["queueInputSerial32"]
    checks = {
        "sameSubmittedFrameProven": identity.get("sameSubmittedFrameProven") is True,
        "acceptedResourceSelectionProven": identity.get("acceptedResourceSelectionProven") is True,
        "acceptedFrameMatches": accepted.get("available") is True and accepted["renderFrameSerial"] == frame,
        "retiredConsumerMatches": identity["retiredConsumer"].get("wasFinalSubmitAccepted") is True
        and identity["retiredConsumer"]["renderFrame"] == frame,
        "retiredProbesMatch": identity["retiredProbes"].get("available") is True
        and identity["retiredProbes"]["renderFrame"] == frame,
        "retiredSupportMatches": capture["probeSupport"].get("available") is True
        and capture["probeSupport"]["renderFrame"] == frame,
        "queueInputMatches": queue.get("available") is True and queue["renderFrameSerial"] == frame
        and accepted["expectedQueueSerial32"] == serial,
        "nativeRunCompleted": run.get("routeFinished") is True and run.get("exitCode") == 0
        and run.get("editorClosed") is True and not run.get("errors"),
        "runRestoredSceneAndAssets": all(run.get(k) is True for k in
                                         ("sceneRestored", "projectConfigUnchanged", "ownRuntimeResourcesUnchangedDuringRun")),
    }
    layout = np.fromfile(directory / "samplingLayout.bin", dtype="<u4").reshape(-1, 4)
    if int(layout[4, 1]) == 0x46574447:
        raise ValueError("This regression expects the street's scrolling clipmap, not fixed-world topology")
    region_data = []
    state_data = []
    state_summary = []
    for region in range(int(layout[0, 1])):
        offset = int(layout[0, 2]) + region * 5
        minimum = layout[offset].view("<f4")
        size = layout[offset + 1].view("<f4")
        counts = layout[offset + 2, :3].astype(np.int64)
        scroll = int(layout[3, 3]) + region * 2
        if not layout[scroll, 3]:
            raise ValueError("A street clipmap region does not have the expected ring mapping")
        ring = layout[scroll, :3].astype(np.int64)
        center = layout[scroll + 1].view("<f4")[:3]
        blend_size = size[:3] - 4 * minimum[3]
        blend_minimum = center - blend_size / 2
        raw_path = directory / f"probeState_{region}.bin"
        if raw_path.stat().st_size != capture["buffers"][f"probeState_{region}"]["bytes"]:
            raise ValueError("Probe-state raw bytes differ from capture metadata")
        floats = np.fromfile(raw_path, dtype="<f4").reshape(-1, 12)
        words = floats.view("<u4")
        published = words[:, 8] == 1
        contributes = published & (floats[:, 3] > 0)
        historical = published & (words[:, 9] != serial)
        rays, ray_counts = np.unique(words[published, 10], return_counts=True)
        state_data.append((published, contributes))
        region_data.append({"index": region, "minimum": minimum.tolist(), "sizeAndNormalBias": size.tolist(),
                            "counts": counts.tolist(), "ring": ring.tolist(), "blendMin": blend_minimum.tolist(),
                            "blendSize": blend_size.tolist(), "layoutRegionWords": layout[offset:offset + 5].tolist(),
                            "scrollWords": layout[scroll:scroll + 2].tolist()})
        state_summary.append({"region": region, "slots": int(len(floats)), "published": int(published.sum()),
                              "contributing": int(contributes.sum()), "historicalPublished": int(historical.sum()),
                              "currentPublished": int((published & ~historical).sum()),
                              "publishedRays": dict(zip(map(str, rays.tolist()), ray_counts.tolist()))})
    pictures = {name: image(directory, capture, name) for name in
                ("position", "normal", "albedo", "material", "gtao", "filtered", "diffuseExitant")}
    shapes = {tuple(im.shape[:2]) for im in pictures.values()}
    if len(shapes) != 1:
        raise ValueError("Receiver images have different dimensions")
    metrics = {}
    support = {}
    for label, mask in geometry_masks(pictures["position"], pictures["normal"]).items():
        points = pictures["position"][mask, :3].astype(np.float32)[::SAMPLE_STRIDE]
        normals = pictures["normal"][mask, :3].astype(np.float32)[::SAMPLE_STRIDE]
        metrics[label] = {"pixels": int(mask.sum()),
                          "albedoY": stats(pictures["albedo"][mask, :3].astype(np.float32) @ LUMA),
                          "filteredIndirectY": stats(pictures["filtered"][mask, :3].astype(np.float32) @ LUMA),
                          "diffuseExitantY": stats(pictures["diffuseExitant"][mask, :3].astype(np.float32) @ LUMA),
                          "materialAO": stats(pictures["material"][mask, 1]),
                          "GTAO": stats(pictures["gtao"][mask, 0])}
        support[label] = {"samples": len(points), "regions": []}
        any_corner = np.zeros(len(points), dtype=bool)
        for region in REGIONS:
            data = region_data[region]
            minimum = np.array(data["minimum"])
            counts = np.array(data["counts"])
            ring = np.array(data["ring"])
            biased = points + normals * data["sizeAndNormalBias"][3]
            inside = np.all((biased >= data["blendMin"])
                            & (biased <= np.array(data["blendMin"]) + data["blendSize"]), axis=1)
            lower = np.floor((biased - minimum[:3]) / minimum[3] - .5).astype(np.int64)
            corners = []
            ids = []
            published, contributes = state_data[region]
            for corner in itertools.product((0, 1), repeat=3):
                logical = lower + corner
                valid = np.all((logical >= 0) & (logical < counts), axis=1)
                physical = (logical + ring) % counts
                address = physical[:, 0] + counts[0] * (physical[:, 1] + counts[1] * physical[:, 2])
                corners.append(contributes[address] & valid)
                ids.append(address)
            count = np.sum(corners, axis=0)
            relevant = count[inside]
            unique = np.unique(np.array(ids)[:, inside])
            any_corner |= inside & (count > 0)
            support[label]["regions"].append({"region": region, "insideBlend": int(inside.sum()),
                                               "contributingCornerHistogram": {str(i): int((relevant == i).sum()) for i in range(9)},
                                               "uniqueStencilProbes": int(unique.size),
                                               "uniquePublished": int(published[unique].sum()),
                                               "uniqueContributing": int(contributes[unique].sum())})
        support[label]["anyContributingCornerL2OrL3Ratio"] = float(any_corner.mean()) if len(points) else None
    stable_queue = {key: queue[key] for key in
                    ("gpuManagedResidency", "maxProbeUpdates", "maxLightingDirections", "scratchRayCapacity",
                     "activeCandidates", "regionCount", "regions")}
    consumed_raw = [directory / (name + ".bin") for name in pictures]
    consumed_raw += [directory / "samplingLayout.bin"]
    consumed_raw += [directory / f"probeState_{region}.bin" for region in range(len(state_data))]
    return {"runDirectory": str(run_directory.resolve()), "captureSHA256": sha(directory / "capture.json"),
            "runSHA256": sha(run_directory / "run.json"), "nativeRun": run, "identityChecks": checks,
            "consumedRawSHA256": {path.name: sha(path) for path in consumed_raw},
            "renderFrame": frame, "queueSerial": serial, "queueCPUInput": queue,
            "probeSupport": capture["probeSupport"], "probeStates": state_summary, "regionParameters": region_data,
            "stableQueueInput": stable_queue,
            "receiverImageFormats": {name: {k: capture["images"][name][k] for k in
                                             ("width", "height", "components", "dtype", "layers", "bytes")}
                                     for name in pictures},
            "runtimeAssets": read_json(run_directory / "runtime_assets_at_launch.json"),
            "receivers": metrics, "nominalEightCornerSupport": support}


def compare(before, after, follow_view=False):
    checks = {"before/" + key: value for key, value in before["identityChecks"].items()}
    checks.update({"after/" + key: value for key, value in after["identityChecks"].items()})
    for key in ("formalSceneSha256", "controllerSha256", "driverSha256", "layoutSha256", "routeCase"):
        checks["unchanged/" + key] = before["nativeRun"].get(key) == after["nativeRun"].get(key)
    for key in ("stableQueueInput", "receiverImageFormats", "runtimeAssets"):
        checks["unchanged/" + key] = before[key] == after[key]
    if follow_view:
        checks["unchanged/authorRegionParameters"] = author_region_parameters(before["regionParameters"]) == author_region_parameters(after["regionParameters"])
        checks["unchanged/physicalRegionParameters"] = physical_region_parameters(before["regionParameters"]) == physical_region_parameters(after["regionParameters"])
        for label, capture in (("before", before), ("after", after)):
            checks.update({label + "/followView/" + key: value for key, value in capture["followViewValidation"]["checks"].items()})
    else:
        checks["unchanged/regionParameters"] = before["regionParameters"] == after["regionParameters"]
    checks["bothStreetGIRoute"] = before["nativeRun"].get("routeCase") == after["nativeRun"].get("routeCase") == "gi"
    # 光照程序修复预期改变 Editor 二进制；不要求两轮 Editor hash 相等。
    checks["afterL2HistoryRetained"] = after["probeStates"][2]["historicalPublished"] > 0
    deltas = {}
    for name in ("lowerWallFront", "upperWallFront", "doorRecess"):
        b, a = before["receivers"][name], after["receivers"][name]
        bs = before["nominalEightCornerSupport"][name]["anyContributingCornerL2OrL3Ratio"]
        ass = after["nominalEightCornerSupport"][name]["anyContributingCornerL2OrL3Ratio"]
        bi = b["filteredIndirectY"].get("median", 0)
        ai = a["filteredIndirectY"].get("median", 0)
        checks[name + "/sufficientReceiverSamples"] = min(b["pixels"], a["pixels"]) >= 100
        checks[name + "/localSupportRecovered"] = bs is not None and ass is not None and ass >= .5 and ass - bs >= .2
        checks[name + "/indirectRecovered"] = ai > max(bi * 2, bi + .00001)
        checks[name + "/finiteIndirect"] = a["filteredIndirectY"]["nonfinite"] == 0
        deltas[name] = {"beforeIndirectMedian": bi, "afterIndirectMedian": ai,
                        "indirectMedianRatio": ai / bi if bi > 0 else None,
                        "beforeLocalSupportRatio": bs, "afterLocalSupportRatio": ass,
                        "beforeAlbedoMedian": b["albedoY"].get("median"), "afterAlbedoMedian": a["albedoY"].get("median")}
    return checks, deltas


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--before", required=True, type=Path, help="Native run directory, e.g. FacadeGI03")
    parser.add_argument("--after", required=True, type=Path, help="Native run directory, e.g. FacadeGI04")
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--validate-follow-view", action="store_true",
                        help="Explicitly validate each run's logged camera and scrolling policy instead of requiring identical continuous blend center")
    parser.add_argument("--strict-report", type=Path, help="Preserved original strict comparison, required with --validate-follow-view")
    args = parser.parse_args()
    if args.validate_follow_view and (not args.strict_report or not args.strict_report.is_file()):
        parser.error("--validate-follow-view requires an existing --strict-report; do not overwrite the original")
    if args.strict_report and args.output.resolve() == args.strict_report.resolve():
        parser.error("The view-validated output must not overwrite the original strict report")
    before, after = inspect(args.before), inspect(args.after)
    if args.validate_follow_view:
        before["followViewValidation"] = validate_follow_view(args.before, before["regionParameters"])
        after["followViewValidation"] = validate_follow_view(args.after, after["regionParameters"])
    checks, deltas = compare(before, after, args.validate_follow_view)
    report = {"date": "2026-12-07", "type": "Same-project native GI state-lifetime regression",
              "status": "PASS_SCOPED_REGRESSION" if all(checks.values()) else "FAIL_OR_INCOMPLETE",
              "analyzerSHA256": sha(Path(__file__)), "checks": checks, "receiverDeltas": deltas,
              "comparisonMode": "EXPLICIT_VIEW_POLICY_VALIDATION" if args.validate_follow_view else "STRICT_REGION_BYTE_VALUES",
              "strictRegionParametersIdentical": before["regionParameters"] == after["regionParameters"],
              "preservedStrictReport": {"path": str(args.strict_report.resolve()), "sha256": sha(args.strict_report)} if args.strict_report else None,
              "scope": "Same native facade, scene/assets/parameters and Accepted-resource proof; no GPU execution by this analyzer.",
              "supportScope": "Deterministic every-16th front-normal XYZ receiver; nominal regular 8-corner state support with true ring and normal bias. Not relocated/visibility-weighted interpolation or per-probe request proof.",
              "thresholdScope": "Regression guards only: >=100 receiver pixels, >=50% any nominal L2/L3 corner support and >=20 percentage-point recovery; indirect median >2x and >1e-5 absolute rise. These are not an artistic brightness or whole-scene quality target.",
              "limitations": ["No claim of whole-street image quality, enclosed-interior GI, performance, or every-frame convergence.",
                              "A missing/zero captured probe state is distinguished from geometric ineligibility; this script does not infer queue demand from visibility alone.",
                              "Scene/assets equality proves authoring GI/lights/materials unchanged; Editor source isolation is recorded separately by the build owner."],
              "before": before, "after": after}
    if args.validate_follow_view:
        root = Path(__file__).resolve().parents[5]
        policy_paths = ["Source/EngineCore/RenderCore/GICore/VansGIScrollingGrid.h",
                        "Source/EngineCore/RenderCore/GICore/VansGIProbeClipmap.cpp",
                        "Source/EngineCore/RenderCore/VulkanCore/VansVKRayTracingPipeline.cpp"]
        bc = np.array(before["followViewValidation"]["regions"][0]["capturedCenter"])
        ac = np.array(after["followViewValidation"]["regions"][0]["capturedCenter"])
        report["followViewDifference"] = {"beforeCenter": bc.tolist(), "afterCenter": ac.tolist(),
                                          "deltaXYZMeters": (ac - bc).tolist(), "deltaLengthMeters": float(np.linalg.norm(ac - bc)),
                                          "scope": "Different continuous camera landing from ordinary input time steps; physical cell minimum, ring and all five region words still exactly identical. Only continuous blend center/minimum differs.",
                                          "policySourceSHA256": {name: sha(root / name) for name in policy_paths}}
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({"status": report["status"], "output": str(args.output.resolve()),
                      "failedChecks": [key for key, value in checks.items() if not value], "receiverDeltas": deltas},
                     ensure_ascii=False, indent=2))
    return 0 if all(checks.values()) else 1


if __name__ == "__main__":
    sys.exit(main())
