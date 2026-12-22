#!/usr/bin/env python3
"""Validate the published sky readback from the engine's native profile capture."""

import argparse
import hashlib
import json
import math
from pathlib import Path

import numpy as np


FACE_ORDER = ["+X", "-X", "+Y", "-Y", "+Z", "-Z"]
LUMINANCE = np.array([0.2126, 0.7152, 0.0722])


def cube_directions(side):
    x, y = np.meshgrid(2.0 * (np.arange(side) + 0.5) / side - 1.0,
                       1.0 - 2.0 * (np.arange(side) + 0.5) / side)
    one = np.ones_like(x)
    axes = ((one, y, -x), (-one, y, x), (x, one, -y),
            (x, -one, y), (x, y, one), (-x, y, -one))
    directions = np.stack([np.stack(face, axis=-1) for face in axes])
    return directions / np.linalg.norm(directions, axis=-1, keepdims=True)


def cube_solid_angles(side):
    x, y = np.meshgrid(np.linspace(-1.0, 1.0, side + 1), np.linspace(-1.0, 1.0, side + 1))
    corner = np.arctan2(x * y, np.sqrt(1.0 + x * x + y * y))
    face = corner[1:, 1:] - corner[1:, :-1] - corner[:-1, 1:] + corner[:-1, :-1]
    return np.broadcast_to(face, (6, side, side)).reshape(-1)


def sh_basis(directions):
    x, y, z = directions.T
    return np.stack((np.full_like(x, 0.282095), 0.488603 * z, 0.488603 * y, 0.488603 * x,
                     1.092548 * x * y, 1.092548 * y * z, 0.315392 * (3 * z * z - 1),
                     1.092548 * x * z, 0.546274 * (x * x - y * y)), axis=-1)


def load_cube(directory, entry):
    side = entry["side"]
    data = (directory / entry["file"]).read_bytes()
    if not side or len(data) != entry["bytes"] or len(data) != 6 * side * side * 8:
        raise ValueError(f"Incomplete cube payload for {entry['file']}")
    return data, np.frombuffer(data, dtype="<f2").reshape((6, side, side, 4)).astype(np.float64)


def validate(directory, expect_daylight):
    capture_file = directory / "capture.json"
    capture_bytes = capture_file.read_bytes()
    capture = json.loads(capture_bytes)
    images = capture["images"]
    if capture["faceOrder"] != FACE_ORDER or len(images["radiance"]) != 1 or len(images["diffuse"]) != 1:
        raise ValueError("Unexpected face order or image inventory")

    raw_bytes, raw = load_cube(directory, images["radiance"][0])
    _, diffuse = load_cube(directory, images["diffuse"][0])
    specular = [load_cube(directory, entry) for entry in images["specular"]]
    raw_side = raw.shape[1]
    sh_bytes = (directory / "sh.bin").read_bytes()
    sh = np.frombuffer(sh_bytes, dtype="<f4").astype(np.float64).reshape(3, 9)
    cubes = [raw, diffuse] + [cube for _, cube in specular]
    checks = {
        "completeSpecularChain": [cube.shape[1] for _, cube in specular] ==
                                 [raw_side >> mip for mip in range(raw_side.bit_length())],
        "specularMip0BitwiseMatchesRaw": bool(specular) and raw_bytes == specular[0][0],
        "finiteNonNegativeRgba": all(bool(np.isfinite(cube).all() and (cube >= 0.0).all()) for cube in cubes),
        "finiteSh": bool(np.isfinite(sh).all()),
    }
    if expect_daylight:
        checks["daylightSourceEnabled"] = capture["enabled"]
    report = {
        "sourceCaptureSha256": hashlib.sha256(capture_bytes).hexdigest(),
        "payloadSha256": {entry["file"]: hashlib.sha256((directory / entry["file"]).read_bytes()).hexdigest()
                          for entries in images.values() for entry in entries},
        "enabled": capture["enabled"], "faceOrder": FACE_ORDER,
        "renderFrame": capture["renderFrame"], "checks": checks,
        "rawSide": raw_side, "specularMipSides": [cube.shape[1] for _, cube in specular],
        "diffuseSide": diffuse.shape[1],
    }
    report["payloadSha256"]["sh.bin"] = hashlib.sha256(sh_bytes).hexdigest()
    if not capture["enabled"]:
        checks["disabledOutputBlack"] = all(not cube.any() for cube in cubes) and not sh.any()
        return report
    checks["allEnabledTexelsWritten"] = all(bool((cube[..., 3] == 1.0).all()) for cube in cubes)

    directions = cube_directions(raw_side).reshape(-1, 3)
    solid_angle = cube_solid_angles(raw_side)
    weighted_rgb = raw[..., :3].reshape(-1, 3) * solid_angle[:, None]
    center = np.asarray(capture["planetCenterRelativeToCaptureMeters"], dtype=np.float64)
    center_length = np.linalg.norm(center)
    bottom_radius = capture["planetBottomRadiusMeters"]
    if not 0.0 < bottom_radius <= center_length:
        raise ValueError("Invalid captured planet geometry")
    up = -center / center_length
    horizon = -math.acos(bottom_radius / center_length)
    elevation = np.arcsin(np.clip(directions @ up, -1.0, 1.0))
    deep = elevation < horizon - math.radians(18.05)
    down_max = raw[..., :3].reshape(-1, 3)[deep].max(axis=0)
    cap = np.asarray(capture["groundRadianceLimit"], dtype=np.float16).astype(np.float64)
    checks["deepGroundCap"] = bool((down_max <= cap + 2e-5).all())

    sh_reference = weighted_rgb.T @ sh_basis(directions)
    sh_error_by_channel = np.max(np.abs(sh - sh_reference), axis=1)
    sh_tolerance = 0.035 * np.abs(sh_reference[:, 0]) + 0.003
    checks["shMatchesSolidAngleProjection"] = bool((sh_error_by_channel <= sh_tolerance).all())

    def axis_samples(cube):
        side = cube.shape[1]
        cube_dirs = cube_directions(side).reshape(-1, 3)
        indices = [(cube_dirs @ axis).argmax() for axis in (up, -up)]
        return cube_dirs[indices], cube[..., :3].reshape(-1, 3)[indices]

    _, raw_samples = axis_samples(raw)
    normals, diffuse_samples = axis_samples(diffuse)
    diffuse_reference = np.maximum(0.0, normals @ directions.T) @ weighted_rgb
    diffuse_tolerance = 0.15 * diffuse_reference + 0.01
    checks["diffuseMatchesCosineIntegral"] = bool((np.abs(diffuse_samples - diffuse_reference) <= diffuse_tolerance).all())
    stride = max(1, diffuse.shape[1] // 8)
    offset = (stride - 1) // 2
    strata = np.s_[:, offset::stride, offset::stride, :3]
    diffuse_directions = cube_directions(diffuse.shape[1])[strata].reshape(-1, 3)
    diffuse_texels = diffuse[strata].reshape(-1, 3)
    diffuse_error = np.empty_like(diffuse_texels)
    for start in range(0, len(diffuse_directions), 8):
        rows = slice(start, start + 8)
        reference = np.maximum(0.0, diffuse_directions[rows] @ directions.T) @ weighted_rgb
        diffuse_error[rows] = np.abs(diffuse_texels[rows] - reference) / (0.15 * reference + 0.01)
    checks["diffuseSixFaceStrataMatchCosineIntegral"] = bool((diffuse_error <= 1.0).all())
    if expect_daylight:
        checks["upwardSkyBrighterThanGround"] = bool(raw_samples[0] @ LUMINANCE > 2 * (raw_samples[1] @ LUMINANCE))

    mip_samples = []
    coarse_matches = []
    for mip, (_, cube) in enumerate(specular):
        _, colors = axis_samples(cube)
        roughness = mip / (len(specular) - 1)
        sample = {"mip": mip, "roughness": roughness, "upDownRgb": colors.tolist()}
        if roughness >= 0.6:
            # V=N. The half-vector reflection Jacobian gives D/4, which cancels in normalization.
            alpha_squared = roughness ** 4
            mip_side = cube.shape[1]
            all_directions = cube_directions(mip_side).reshape(-1, 3)
            actual = cube[..., :3].reshape(-1, 3)
            reference = np.empty_like(actual)
            for start in range(0, len(all_directions), 8):
                rows = slice(start, start + 8)
                cosine = np.maximum(0.0, all_directions[rows] @ directions.T)
                ggx_cosine = cosine / (1.0 + (0.5 + 0.5 * cosine) * (alpha_squared - 1.0)) ** 2
                reference[rows] = (ggx_cosine @ weighted_rgb) / (ggx_cosine @ solid_angle)[:, None]
            tolerance = 0.20 * reference + 0.012
            normalized = np.abs(actual - reference) / tolerance
            maximum = np.unravel_index(normalized.argmax(), normalized.shape)
            mip_indices = [(all_directions @ axis).argmax() for axis in (up, -up)]
            coarse_matches.append(bool((normalized <= 1.0).all()))
            sample["upDownSolidAngleReferenceRgb"] = reference[mip_indices].tolist()
            sample["maxErrorFractionOfTolerance"] = float(normalized[maximum])
            sample["worstFaceRowColumnChannel"] = [FACE_ORDER[maximum[0] // (mip_side ** 2)],
                                                  int((maximum[0] // mip_side) % mip_side),
                                                  int(maximum[0] % mip_side), int(maximum[1])]
        mip_samples.append(sample)
    checks["coarseSpecularMatchesGgxIntegral"] = bool(coarse_matches) and all(coarse_matches)
    report.update({
        "deepGroundTexelCount": int(deep.sum()), "deepGroundRgbMax": down_max.tolist(),
        "groundCapRoundedToHalf": cap.tolist(), "horizonDegrees": math.degrees(horizon),
        "rawUpDownRgb": raw_samples.tolist(), "specularUpDown": mip_samples,
        "diffuseUpDownRgb": diffuse_samples.tolist(), "diffuseUpDownReferenceRgb": diffuse_reference.tolist(),
        "diffuseRgbTolerance": diffuse_tolerance.tolist(),
        "diffuseSixFaceDirectionCount": len(diffuse_directions),
        "diffuseSixFaceMaxErrorFractionOfTolerance": float(diffuse_error.max()),
        "shGpu": sh.tolist(), "shSolidAngleReference": sh_reference.tolist(),
        "shMaxErrorByChannel": sh_error_by_channel.tolist(), "shToleranceByChannel": sh_tolerance.tolist(),
    })
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path, help="sky_lighting directory written by the native profile capture")
    parser.add_argument("--expect-daylight", action="store_true", help="require a brighter zenith for a daylight scene")
    args = parser.parse_args()
    result = validate(args.capture, args.expect_daylight)
    result["status"] = "PASS" if all(result["checks"].values()) else "FAIL"
    (args.capture / "validation.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({key: result[key] for key in ("status", "checks", "rawSide", "specularMipSides", "diffuseSide")}, indent=2))
    return int(result["status"] != "PASS")


if __name__ == "__main__":
    raise SystemExit(main())
