"""Independent double-precision white-furnace checks of the Cloth closure.

Diffuse uses hemisphere quadrature; GGX uses visible-normal importance sampling
so a narrow satin highlight cannot disappear between quadrature directions.
Charlie uses the generator's balanced MIS reference, not its stored B integral.
"""
import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image
from GenerateClothEnergyLUT import ROOT, SIZE, sequence, lookup, integral


def fresnel(cosine):
    return .04 + .96 * (1 - np.clip(cosine, 0, 1)) ** 5


def ggx_samples(nov, roughness, anisotropy, phi, count):
    u, v = sequence(count)
    alpha = max(roughness * roughness, .002)
    aspect = np.sqrt(max(1 - .9 * abs(anisotropy), .1))
    ax, ay = max(alpha / aspect, .002), max(alpha * aspect, .002)
    V = np.array([np.sqrt(1 - nov * nov) * np.cos(phi), np.sqrt(1 - nov * nov) * np.sin(phi), nov])
    vh = V * [ax, ay, 1]
    vh /= np.linalg.norm(vh)
    t1 = np.array([-vh[1], vh[0], 0])
    t1 = t1 / np.linalg.norm(t1) if np.linalg.norm(t1) > 1e-12 else np.array([1, 0, 0])
    t2 = np.cross(vh, t1)
    p1, p2 = np.sqrt(u) * np.cos(2 * np.pi * v), np.sqrt(u) * np.sin(2 * np.pi * v)
    s = .5 * (1 + vh[2])
    p2 = (1 - s) * np.sqrt(np.maximum(1 - p1 * p1, 0)) + s * p2
    nh = p1[:, None] * t1 + p2[:, None] * t2 + np.sqrt(np.maximum(1 - p1 * p1 - p2 * p2, 0))[:, None] * vh
    H = nh * [ax, ay, 1]
    H /= np.linalg.norm(H, axis=1)[:, None]
    VoH = np.maximum(np.sum(H * V, axis=1), 0)
    L = 2 * VoH[:, None] * H - V
    NoL = np.maximum(L[:, 2], 0)
    sv = np.linalg.norm(V * [ax, ay, 1])
    sl = np.linalg.norm(L * [ax, ay, 1], axis=1)
    ratio = NoL * (nov + sv) / np.maximum(NoL * sv + nov * sl, 1e-20)
    return NoL, fresnel(VoH) * ratio


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--report-dir', type=Path, required=True)
    parser.add_argument('--samples', type=int, default=65536)
    args = parser.parse_args()
    args.report_dir.mkdir(parents=True, exist_ok=True)
    table = np.asarray(Image.open(ROOT / 'EngineAssets/Textures/ClothBRDFLUT.png').convert('RGB'), dtype=float) / 255
    u, _ = sequence(args.samples)
    worst = dict(energy=0)
    count = 0
    for nov in [.0001, .001, .01, .05, .2, .5, .9, 1]:
        for sr in [.045, .3, .6, 1]:
            y = (sr - .045) / .955 * (SIZE - 1)
            i, j = int(y), min(int(y) + 1, SIZE - 1)
            row = table[i, :, 0] * (1 - (y - i)) + table[j, :, 0] * (y - i)
            sheen_energy = integral(nov, sr, args.samples, row)
            ev = lookup(table[:, :, 2], nov, sr)
            el_diffuse = lookup(table[:, :, 2], u, sr)
            for roughness in [.045, .15, .45, 1]:
                for anisotropy in [0, .5, .95]:
                    for phi in [0, np.pi / 2]:
                        nol, unit_specular = ggx_samples(nov, roughness, anisotropy, phi, args.samples)
                        el_specular = lookup(table[:, :, 2], nol, sr)
                        for sheen_weight in [0, .2, 1]:
                            diffuse_scale = np.clip(1 - sheen_weight * np.maximum(ev, el_diffuse), 0, 1)
                            specular_scale = np.clip(1 - sheen_weight * np.maximum(ev, el_specular), 0, 1)
                            for specular_weight in [0, .25, 1]:
                                diffuse = 2 * np.mean((1 - fresnel(nov) * specular_weight) * (1 - fresnel(u) * specular_weight) * diffuse_scale * u)
                                specular = np.mean(unit_specular * specular_scale) * specular_weight
                                reflected = diffuse + specular + sheen_energy * sheen_weight
                                # Full-sphere furnace: forward reflection budget plus
                                # back Lambert BTDF; tau=1 must be exactly one.
                                for tau in [0, .5, 1]:
                                    energy = reflected * (1 - tau) + tau
                                    count += 1
                                    if energy > worst['energy']:
                                        worst = dict(energy=float(energy), nov=nov, roughness=roughness,
                                                     sheen_roughness=sr, anisotropy=anisotropy,
                                                     phi=float(phi), sheen_weight=sheen_weight,
                                                     specular_weight=specular_weight, tau=tau)
        print(f'Cloth white furnace NoV={nov}: max {worst["energy"]:.8f}', flush=True)
    report = dict(samples=args.samples, configurations=count, worst=worst,
                  tolerance=.005, method='uniform diffuse + GGX VNDF + Charlie balanced MIS',
                  scope='CPU reference, not a GPU image or timing acceptance result')
    (args.report_dir / 'cloth-white-furnace.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(report, indent=2), flush=True)
    assert worst['energy'] <= 1.005


if __name__ == '__main__':
    main()
