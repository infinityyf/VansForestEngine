"""Rebuild the Charlie/Estevez-Kulla Cloth LUT and verify its sampled integral.

Requires numpy and Pillow. Offline only; no second runtime shading path.
R: reciprocal, per-direction normalization (the BRDF uses min(Rv, Rl)).
B: integral of that normalized BRDF, rounded upward for base-layer budgeting.
G: cosine-weighted mean max(Ev, El), rounded upward.
A: cosine-weighted mean Fresnel(L)*max(Ev, El) / FresnelMean, rounded downward.
X=cbrt((NoV-.0001)/.9999), Y=(perceptual roughness-.045)/.955.
Endpoints are texel centers. The evaluator is an independent numeric reference
for EngineAssets/Shaders/BRDF/ClothBSDF.glsl, including alpha=r*r.
"""
import argparse
import hashlib
import json
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
SIZE = 128
NOV = 1e-4 + .9999 * np.linspace(0, 1, SIZE) ** 3
ROUGH = np.linspace(.045, 1, SIZE)
FRESNEL_MEAN = .04 + .96 / 21


def sequence(count):
    bits = np.arange(count, dtype=np.uint32)
    inverse = np.zeros(count)
    for shift in range(32):
        inverse += ((bits >> shift) & 1) * 2. ** (-shift - 1)
    return (np.arange(count) + .5) / count, inverse


def charlie_lambda(cosine, alpha):
    def fit(x):
        t = (1 - alpha) ** 2
        a, b, c, d, e = np.array([21.5473, 3.82987, .19823, -1.97760, -4.32054]) * (1 - t) + np.array([25.3245, 3.32435, .16801, -1.27393, -4.85967]) * t
        return a / (1 + b * np.maximum(x, 1e-4) ** c) + d * x + e
    x = np.clip(np.abs(cosine), 1e-4, 1)
    return np.exp(np.where(x < .5, fit(x), 2 * fit(.5) - fit(1 - x)))


def distribution(noh, alpha):
    return (2 + 1 / alpha) * np.maximum(1 - noh * noh, 1e-6) ** (.5 / alpha) / (2 * np.pi)


def integral(nov, roughness, count, normalization=None):
    """Equal-count balance MIS: uniform hemisphere L and Charlie NDF H.

    Sampling both avoids missing a grazing peak or wasting almost every sample
    when reflection of a grazing Charlie half-vector lies below the horizon.
    """
    u, v = sequence(count)
    alpha = max(roughness * roughness, 1e-4)
    V = np.array([np.sqrt(1 - nov * nov), 0, nov])
    angle = 2 * np.pi * v
    z = u
    radial = np.sqrt(1 - z * z)
    uniform = np.stack([radial * np.cos(angle), radial * np.sin(angle), z], axis=1)
    sin_h = u ** (1 / (2 + 1 / alpha))
    H = np.stack([sin_h * np.cos(angle), sin_h * np.sin(angle), np.sqrt(1 - sin_h * sin_h)], axis=1)
    reflected = 2 * np.sum(H * V, axis=1)[:, None] * H - V
    L = np.concatenate([uniform, reflected])
    NoL = L[:, 2]
    half = L + V
    half /= np.maximum(np.linalg.norm(half, axis=1)[:, None], 1e-30)
    NoH = np.maximum(half[:, 2], 0)
    VoH = np.maximum(np.sum(half * V, axis=1), 1e-15)
    D = distribution(NoH, alpha)
    visibility = 1 / np.maximum((1 + charlie_lambda(nov, alpha) + charlie_lambda(NoL, alpha)) * 4 * max(nov, 1e-4) * np.maximum(NoL, 1e-4), 1e-5)
    pdf = .5 / (2 * np.pi) + .5 * D * NoH / (4 * VoH)
    contribution = D * visibility * np.maximum(NoL, 0) / pdf
    if normalization is not None:
        cv = lookup_row(normalization, nov)
        cl = lookup_row(normalization, np.maximum(NoL, 0))
        contribution *= np.minimum(cv, cl)
    return float(np.mean(contribution))


def lookup_row(row, nov):
    x = np.cbrt(np.clip((nov - 1e-4) / .9999, 0, 1)) * (SIZE - 1)
    return np.interp(x, np.arange(SIZE), row)


def lookup(table, nov, roughness):
    y = np.clip((roughness - .045) / .955, 0, 1) * (SIZE - 1)
    i, j = int(y), min(int(y) + 1, SIZE - 1)
    return lookup_row(table[i], nov) * (1 - (y - i)) + lookup_row(table[j], nov) * (y - i)


def add_diffuse_moments(table):
    """Integrate the actual quantized energy used by the reciprocal direct BSDF."""
    cosine = (np.arange(4096) + .5) / 4096
    fresnel = .04 + .96 * (1 - cosine) ** 5
    for row in table:
        energy = row[:, 2].astype(float) / 255
        maximum = np.maximum(energy[:, None], lookup_row(energy, cosine)[None, :])
        g = np.mean(2 * cosine * maximum, axis=1)
        a = np.mean(2 * cosine * fresnel * maximum, axis=1) / FRESNEL_MEAN
        row[:, 1] = np.ceil(np.clip(g, 0, 1) * 255).astype(np.uint8)
        row[:, 3] = np.floor(np.clip(a, 0, 1) * 255).astype(np.uint8)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--report-dir', type=Path, required=True)
    parser.add_argument('--samples', type=int, default=8192)
    parser.add_argument('--verify-only', action='store_true')
    args = parser.parse_args()
    args.report_dir.mkdir(parents=True, exist_ok=True)
    path = ROOT / 'EngineAssets/Textures/ClothBRDFLUT.png'
    if not args.verify_only:
        table = np.zeros((SIZE, SIZE, 4), dtype=np.uint8)
        for iy, roughness in enumerate(ROUGH):
            raw = np.array([integral(nov, roughness, args.samples) for nov in NOV])
            # Floor R, then integrate the quantized/interpolated runtime scale.
            row = np.floor(np.minimum(1, 1 / np.maximum(raw * 1.005, 1e-12)) * 255) / 255
            energy = np.array([integral(nov, roughness, args.samples, row) for nov in NOV])
            if np.max(energy) > 1.005:
                raise RuntimeError(f'Charlie normalization failed at roughness {roughness}: {max(energy)}')
            table[iy, :, 0] = np.rint(row * 255).astype(np.uint8)
            table[iy, :, 2] = np.ceil(np.clip(energy, 0, 1) * 255).astype(np.uint8)
            if iy % 16 == 0:
                print(f'Charlie LUT row {iy}/{SIZE}', flush=True)
        add_diffuse_moments(table)
        Image.fromarray(table).save(path)
    table = np.asarray(Image.open(path), dtype=float) / 255
    if table.shape != (SIZE, SIZE, 4):
        raise RuntimeError('Unexpected LUT extent')
    rng = np.random.default_rng(20261008)
    points = [(n, r) for n in [.0001, .001, .01, .05, .2, .5, 1] for r in [.045, .1, .3, .5, .8, 1]]
    points += list(zip(rng.uniform(.0001, 1, 64), rng.uniform(.045, 1, 64)))
    rows = []
    diffuse_errors = []
    cosine = (np.arange(16384) + .5) / 16384
    for nov, roughness in points:
        y = np.clip((roughness - .045) / .955, 0, 1) * (SIZE - 1)
        i, j = int(y), min(int(y) + 1, SIZE - 1)
        normalization = table[i, :, 0] * (1 - (y - i)) + table[j, :, 0] * (y - i)
        exact = integral(nov, roughness, max(65536, args.samples * 4), normalization)
        energy = lookup(table[:, :, 2], nov, roughness)
        rows.append(dict(nov=float(nov), roughness=float(roughness), reference=exact, lut=float(energy), error=float(energy - exact)))
        maximum = np.maximum(energy, lookup(table[:, :, 2], cosine, roughness))
        g = lookup(table[:, :, 1], nov, roughness)
        a = lookup(table[:, :, 3], nov, roughness) * FRESNEL_MEAN
        for specular in (0, .25, 1):
            fv = specular * (.04 + .96 * (1 - nov) ** 5)
            fl = specular * (.04 + .96 * (1 - cosine) ** 5)
            for sheen in (0, .2, 1):
                reference = (1 - fv) * np.mean(2 * cosine * (1 - fl) * (1 - sheen * maximum))
                estimate = (1 - fv) * (1 - specular * FRESNEL_MEAN - sheen * g + specular * sheen * a)
                diffuse_errors.append(float(estimate - reference))
    stats = dict(size=SIZE, samples=args.samples, validation_points=len(rows),
                 png_sha256=hashlib.sha256(path.read_bytes()).hexdigest(),
                 max_absolute_error=max(abs(r['error']) for r in rows),
                 max_reference_energy=max(r['reference'] for r in rows),
                 max_underestimate=max(-r['error'] for r in rows), points=rows)
    stats['diffuse_moment_cases'] = len(diffuse_errors)
    stats['diffuse_max_absolute_error'] = max(abs(e) for e in diffuse_errors)
    stats['diffuse_max_overestimate'] = max(diffuse_errors)
    (args.report_dir / 'cloth-lut-validation.json').write_text(json.dumps(stats, indent=2) + '\n', encoding='utf-8')
    print(json.dumps({k: v for k, v in stats.items() if k != 'points'}, indent=2), flush=True)
    assert stats['max_absolute_error'] <= .01
    assert stats['max_reference_energy'] <= 1.005
    assert stats['max_underestimate'] <= .005
    assert stats['diffuse_max_absolute_error'] <= .01


if __name__ == '__main__':
    main()
