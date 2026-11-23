"""Analyze explicit native directional-light captures without changing engine state.

Usage:
  python AnalyzeDirectionalSceneLightingVisual.py CAPTURE_ROOT \
    --sky-roi .05 .03 .30 .20 --cloud-roi .45 .04 .80 .22 \
    --surface-roi .35 .55 .65 .85

ROIs are normalized x0 y0 x1 y1, chosen after inspecting the full native image.
This tool does not infer a sky mask from GBuffer position. It reports measurements
and repeat/restoration drift; it does not decide visual acceptance automatically.
"""

import argparse
from dataclasses import dataclass
import json
import math
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont


LUMA = np.array([.2126, .7152, .0722], dtype=np.float32)
DTYPES = {"float16": "<f2", "float32": "<f4", "uint32": "<u4"}


@dataclass
class Stage:
    label: str
    scale: float
    directory: Path
    native: dict
    views: dict


def load_json(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def finite_number(value):
    value = float(value)
    return value if math.isfinite(value) else None


def ratio(numerator, denominator):
    if not math.isfinite(float(denominator)) or float(denominator) == 0:
        return None
    return finite_number(float(numerator) / float(denominator))


def parse_roi(value):
    if value is None:
        return None
    result = tuple(float(v) for v in value)
    if (len(result) != 4 or not all(math.isfinite(v) for v in result)
            or not (0 <= result[0] < result[2] <= 1)
            or not (0 <= result[1] < result[3] <= 1)):
        raise ValueError("ROI must be finite normalized x0 y0 x1 y1 with positive area")
    return result


def pixel_box(width, height, roi):
    if roi is None:
        return (0, 0, width, height)
    return (max(0, int(math.floor(roi[0] * width))),
            max(0, int(math.floor(roi[1] * height))),
            min(width, int(math.ceil(roi[2] * width))),
            min(height, int(math.ceil(roi[3] * height))))


def crop_array(array, roi):
    x0, y0, x1, y1 = pixel_box(array.shape[-2], array.shape[-3], roi)
    return array[..., y0:y1, x0:x1, :]


def image_array(stage, name):
    info = stage.views.get("images", {}).get(name)
    if info is None:
        return None
    if info.get("dtype") not in DTYPES:
        raise ValueError(f"{stage.label}/{name}: unsupported dtype {info.get('dtype')}")
    shape = (int(info.get("layers", 1)), int(info["height"]),
             int(info["width"]), int(info["components"]))
    if any(value <= 0 for value in shape):
        raise ValueError(f"{stage.label}/{name}: invalid image shape")
    dtype = np.dtype(DTYPES[info["dtype"]])
    path = stage.directory / "views" / (name + ".bin")
    expected = math.prod(shape) * dtype.itemsize
    if path.stat().st_size != expected or int(info.get("bytes", expected)) != expected:
        raise ValueError(f"{stage.label}/{name}: image byte count disagrees with metadata")
    return np.memmap(path, dtype=dtype, mode="r", shape=shape)


def stats(array):
    values = np.asarray(array, dtype=np.float32)
    finite = np.isfinite(values)
    flat = values[finite]
    result = {"values": int(values.size), "finiteValues": int(finite.sum()),
              "nonfiniteValues": int(values.size - finite.sum())}
    if flat.size:
        result.update(min=finite_number(flat.min()), max=finite_number(flat.max()),
                      mean=finite_number(np.mean(flat, dtype=np.float64)),
                      median=finite_number(np.median(flat)),
                      p05=finite_number(np.quantile(flat, .05)),
                      p95=finite_number(np.quantile(flat, .95)))
    return result


def luminance(array):
    if array.shape[-1] < 3:
        raise ValueError("RGB luminance requires at least three components")
    rgb = np.asarray(array[..., :3], dtype=np.float32)
    return np.einsum("...c,c->...", rgb, LUMA)


def image_stats(array, roi):
    value = crop_array(array, roi)
    result = {"shape": list(value.shape), "rgb": stats(value[..., :3]),
              "luminance": stats(luminance(value))}
    result["pixelBox"] = list(pixel_box(array.shape[-2], array.shape[-3], roi))
    return result


def difference(reference, candidate, roi):
    if reference.shape != candidate.shape:
        raise ValueError("Compared images have different shapes")
    ref = np.asarray(crop_array(reference, roi)[..., :3], dtype=np.float32)
    current = np.asarray(crop_array(candidate, roi)[..., :3], dtype=np.float32)
    valid = np.isfinite(ref).all(axis=-1) & np.isfinite(current).all(axis=-1)
    delta = current - ref
    absolute = np.abs(delta[valid])
    signed_luma = np.einsum("...c,c->...", delta, LUMA)[valid]
    result = {"pixels": int(valid.size), "finitePixelPairs": int(valid.sum()),
              "nonfinitePixelPairs": int(valid.size - valid.sum()),
              "exactRGBEqual": bool(np.array_equal(ref, current)),
              "unequalFinitePixels": int(np.count_nonzero(np.any(ref[valid] != current[valid], axis=-1)))}
    if absolute.size:
        result.update(meanAbsoluteRGB=finite_number(np.mean(absolute, dtype=np.float64)),
                      maxAbsoluteRGB=finite_number(absolute.max()),
                      p99AbsoluteRGB=finite_number(np.quantile(absolute, .99)),
                      rmsRGB=finite_number(np.sqrt(np.mean(np.square(delta[valid], dtype=np.float64)))),
                      signedMeanLuminance=finite_number(np.mean(signed_luma, dtype=np.float64)))
    return result


def font(size):
    try:
        return ImageFont.truetype("C:/Windows/Fonts/arial.ttf", size)
    except OSError:
        return ImageFont.load_default()


def comparison_sheet(stages, paths, output, roi=None, title="Native display"):
    panels = []
    for stage in stages:
        with Image.open(paths[stage.label]) as original:
            panel = original.convert("RGB")
            if roi is not None:
                panel = panel.crop(pixel_box(panel.width, panel.height, roi))
            panel.thumbnail((960, 660), Image.Resampling.LANCZOS)
            panels.append((stage, panel))
    width = max(320, max(image.width for _, image in panels))
    height = max(image.height for _, image in panels)
    sheet = Image.new("RGB", (width * len(panels), height + 78), (23, 23, 23))
    draw = ImageDraw.Draw(sheet)
    draw.text((14, 8), title, fill="white", font=font(23))
    for index, (stage, panel) in enumerate(panels):
        suffix = " (repeat)" if "repeat" in stage.label else " (restored)" if "restor" in stage.label else ""
        draw.text((index * width + 14, 42), f"Scale {stage.scale:g}{suffix}",
                  fill="white", font=font(20))
        sheet.paste(panel, (index * width + (width - panel.width) // 2, 78))
    sheet.save(output)


def compare_cube_file(reference_path, current_path):
    reference_bytes = reference_path.read_bytes()
    current_bytes = current_path.read_bytes()
    result = {"referenceBytes": len(reference_bytes), "bytes": len(current_bytes),
              "bytesEqual": reference_bytes == current_bytes}
    if len(reference_bytes) != len(current_bytes) or len(current_bytes) % 2:
        result["numericComparisonUnavailable"] = "Byte count differs or is not float16-aligned"
        return result
    reference = np.frombuffer(reference_bytes, dtype="<f2").astype(np.float32)
    current = np.frombuffer(current_bytes, dtype="<f2").astype(np.float32)
    valid = np.isfinite(reference) & np.isfinite(current)
    result.update(values=int(reference.size), nonfinitePairs=int((~valid).sum()),
                  numericValuesEqual=bool(np.array_equal(reference, current)))
    if valid.any():
        error = np.abs(current[valid] - reference[valid])
        result.update(maxAbsoluteValue=finite_number(error.max()),
                      meanAbsoluteValue=finite_number(np.mean(error, dtype=np.float64)))
    return result


def sky_resources(stages, baseline):
    reference_path = baseline.directory / "sky" / "capture.json"
    if not reference_path.exists():
        return {"available": False, "reason": "Baseline sky capture is absent"}
    reference = load_json(reference_path)
    report = {"available": True, "comparison": "Raw bytes and float16 array values; no hash",
              "stages": {}}
    for stage in stages:
        path = stage.directory / "sky" / "capture.json"
        if not path.exists():
            report["stages"][stage.label] = {"available": False}
            continue
        current = load_json(path)
        row = {"available": True, "files": {}, "missingReferenceFiles": []}
        for resource, mips in reference.get("images", {}).items():
            if resource not in current.get("images", {}):
                row["missingReferenceFiles"].append(resource)
                continue
            current_files = {entry["file"]: entry for entry in current["images"][resource]}
            for entry in mips:
                name = entry["file"]
                if name not in current_files:
                    row["missingReferenceFiles"].append(name)
                    continue
                value = compare_cube_file(reference_path.parent / name, path.parent / name)
                value["captureShapeEqual"] = (entry["side"] == current_files[name]["side"]
                                              and entry["bytes"] == current_files[name]["bytes"])
                row["files"][name] = value
        source_sh = reference_path.parent / "sh.bin"
        current_sh = path.parent / "sh.bin"
        if source_sh.exists() and current_sh.exists():
            left, right = source_sh.read_bytes(), current_sh.read_bytes()
            row["sh"] = {"referenceBytes": len(left), "bytes": len(right), "bytesEqual": left == right}
        row["allComparedCubeBytesEqual"] = (bool(row["files"]) and not row["missingReferenceFiles"]
                                                   and all(value["bytesEqual"] for value in row["files"].values()))
        report["stages"][stage.label] = row
    return report


def analyze(root, rois):
    run = load_json(root / "run.json")
    stages = []
    for item in run["captures"]:
        label = item["label"]
        if not isinstance(label, str) or not label or Path(label).name != label:
            raise ValueError("Capture labels must be single directory names")
        directory = root / label
        stages.append(Stage(label, float(item["scale"]), directory, item,
                            load_json(directory / "views" / "capture.json")))
    if len({stage.label for stage in stages}) != len(stages):
        raise ValueError("Duplicate capture labels")
    ones = [stage for stage in stages if stage.scale == 1]
    halves = [stage for stage in stages if stage.scale == .5]
    zeros = [stage for stage in stages if stage.scale == 0]
    if not ones or not halves or not zeros:
        raise ValueError("Native captures must contain scales 1, 0.5 and 0")
    baseline, half, zero = ones[0], halves[0], zeros[0]
    repeat = next((stage for stage in ones[1:] if "repeat" in stage.label.lower()), None)
    restored = next((stage for stage in reversed(ones[1:]) if "restor" in stage.label.lower()), None)
    output = root / "analysis"
    output.mkdir(exist_ok=True)
    paths = {}
    report = {
        "scope": "Offline measurements of actual native scene captures; no automatic visual or Vulkan acceptance",
        "nativeRun": str(root / "run.json"), "baseline": baseline.label,
        "repeat": repeat.label if repeat else None, "restored": restored.label if restored else None,
        "rois": {name: {"normalized": roi,
                         "selection": "Manually inspected rectangular screen region; no inferred GBuffer sky mask"}
                 for name, roi in rois.items()},
        "limitations": [
            "The tool reports numeric differences and repeat/restoration drift, without inventing a PASS threshold.",
            "Sky/cloud screen regions require human confirmation that they exclude geometry, sun disk, foliage and boundaries.",
            "Fixed exposure does not remove bloom or temporal reconstruction influence from the final display.",
            "Raw opaque HDR includes direct plus existing indirect/local/reflection terms; its differences are not a separate direct-light render pass.",
            "Published sky cubemap/SH equality alone does not prove the on-screen sky or cloud view is unchanged.",
        ],
        "stages": {}, "comparisonsToBaseline": {},
    }
    for stage in stages:
        source = stage.directory / "display.ppm"
        destination = output / (stage.label + ".png")
        with Image.open(source) as image:
            image.convert("RGB").save(destination)
        paths[stage.label] = destination
        row = {"scale": stage.scale, "nativeInput": stage.native,
               "captureIdentity": stage.views.get("captureIdentity"), "images": {}}
        for name in ("rawOpaqueHDR", "finalDisplayLinear"):
            array = image_array(stage, name)
            if array is None:
                row["images"][name] = {"available": False}
                continue
            image_row = {"available": True, "full": image_stats(array, None), "rois": {}}
            for roi_name, roi in rois.items():
                image_row["rois"][roi_name] = image_stats(array, roi)
            row["images"][name] = image_row
        exposure = image_array(stage, "exposureEV")
        row["exposureEV"] = stats(exposure) if exposure is not None else {"available": False}
        report["stages"][stage.label] = row
    for stage in stages:
        comparisons = {}
        for name in ("rawOpaqueHDR", "finalDisplayLinear"):
            reference, current = image_array(baseline, name), image_array(stage, name)
            if reference is None or current is None:
                continue
            comparisons[name] = {}
            for roi_name, roi in rois.items():
                value = difference(reference, current, roi)
                reference_mean = report["stages"][baseline.label]["images"][name]["rois"][roi_name]["luminance"].get("mean")
                current_mean = report["stages"][stage.label]["images"][name]["rois"][roi_name]["luminance"].get("mean")
                value["meanLuminanceRelativeToBaseline"] = ratio(current_mean, reference_mean) if reference_mean is not None and current_mean is not None else None
                comparisons[name][roi_name] = value
        report["comparisonsToBaseline"][stage.label] = comparisons
    if repeat is not None:
        noise = report["comparisonsToBaseline"][repeat.label]
        for stage in stages:
            for image_name, regions in report["comparisonsToBaseline"][stage.label].items():
                for roi_name, value in regions.items():
                    reference_noise = noise.get(image_name, {}).get(roi_name, {}).get("meanAbsoluteRGB")
                    if reference_noise is not None:
                        value["repeatMeanAbsoluteRGB"] = reference_noise
                        signal = value.get("meanAbsoluteRGB")
                        value["differenceToRepeatNoiseRatio"] = ratio(signal, reference_noise) if signal is not None else None
                        value["repeatErrorIsExactlyZero"] = reference_noise == 0
    if "surface" in rois:
        surface = {"formula": "(mean_L_0.5 - mean_L_0) / (mean_L_1 - mean_L_0)",
                   "interpretation": "A linear isolated direct contribution predicts 0.5; assess against repeat/restored drift and other lighting terms.",
                   "images": {}}
        for name in ("rawOpaqueHDR", "finalDisplayLinear"):
            def mean(stage):
                entry = report["stages"][stage.label]["images"][name]
                return entry.get("rois", {}).get("surface", {}).get("luminance", {}).get("mean")
            values = [mean(stage) for stage in (baseline, half, zero)]
            if any(value is None for value in values):
                continue
            l1, lh, l0 = values
            direct_span = l1 - l0
            row = {"meanL1": l1, "meanLHalf": lh, "meanL0": l0,
                   "meanBaselineMinusZero": direct_span,
                   "halfDirectFraction": ratio(lh - l0, direct_span),
                   "halfDeviationFromArithmeticMidpoint": lh - .5 * (l1 + l0)}
            for label, stage in (("repeat", repeat), ("restored", restored)):
                if stage is not None and mean(stage) is not None:
                    drift = mean(stage) - l1
                    row[label + "MeanLuminanceDrift"] = drift
                    row[label + "DriftRelativeToBaselineMinusZero"] = ratio(drift, direct_span)
            surface["images"][name] = row
        report["surfaceResponse"] = surface
    artifacts = [path.name for path in paths.values()]
    comparison_sheet((baseline, half, zero), paths, output / "comparison_full.png")
    artifacts.append("comparison_full.png")
    for name, roi in rois.items():
        comparison_sheet((baseline, half, zero), paths, output / ("comparison_" + name + ".png"),
                         roi, f"Native {name} ROI")
        artifacts.append("comparison_" + name + ".png")
    controls = [stage for stage in (baseline, repeat, restored) if stage is not None]
    if len(controls) > 1:
        comparison_sheet(controls, paths, output / "comparison_controls.png", title="Repeat and restoration controls")
        artifacts.append("comparison_controls.png")
    report["skyResources"] = sky_resources(stages, baseline)
    report["artifacts"] = sorted(artifacts)
    destination = output / "measurements.json"
    destination.write_text(json.dumps(report, ensure_ascii=False, indent=2, allow_nan=False) + "\n", encoding="utf-8")
    return report, destination


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("root", type=Path, help="Native fixture output directory containing run.json")
    for name in ("sky", "cloud", "surface"):
        parser.add_argument("--" + name + "-roi", nargs=4, type=float, metavar=("X0", "Y0", "X1", "Y1"))
    args = parser.parse_args()
    rois = {name: parse_roi(getattr(args, name + "_roi")) for name in ("sky", "cloud", "surface")
            if getattr(args, name + "_roi") is not None}
    report, path = analyze(args.root.resolve(strict=True), rois)
    print(json.dumps({"measurementReport": str(path), "stages": len(report["stages"]),
                      "rois": list(rois), "surfaceResponse": report.get("surfaceResponse"),
                      "automaticAcceptance": False}, ensure_ascii=False, allow_nan=False))


if __name__ == "__main__":
    main()
