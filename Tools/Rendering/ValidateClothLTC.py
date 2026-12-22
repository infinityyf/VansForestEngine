"""Check the author's anisotropic LTC table against the engine Cloth GGX lobe.

Offline selection evidence only. The current Cloth roughness mapping can exceed
the table's alpha<=1 domain; those cases are reported instead of silently clamped.
The MIT table, pinned commit and hashes are in ReferenceData/AnisotropicLTC.
"""
import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image

from ClothLightingReference import ROOT, MATERIALS, axes, unit, sample_ggx, ggx_d, evaluate
from GenerateClothEnergyLUT import sequence
from ClothLTCMath import integrate, interpolate_author_table



def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--report-dir', type=Path, required=True)
    parser.add_argument('--inverse-interpolation', action='store_true',
                        help='Offline alternative to the author M interpolation; does not change runtime')
    args = parser.parse_args()
    folder = Path(__file__).parent / 'ReferenceData/AnisotropicLTC'
    lut = np.load(folder / 'alpha_lambda_theta_phi.npy', allow_pickle=False)
    table = np.asarray(Image.open(ROOT / 'EngineAssets/Textures/ClothBRDFLUT.png').convert('RGB'), dtype=float) / 255
    reference = json.loads((args.report_dir / 'cloth-rectangle-reference.json').read_text(encoding='utf-8'))
    materials = {name: tuple(m[k] for k in ('roughness','anisotropy','sheen_roughness',
                 'sheen_weight','specular_weight','tau')) for name, m in MATERIALS.items()}
    u, v = sequence(131072)
    amplitudes = {}
    records = []
    for case in reference['results']:
        roughness, anisotropy, sr, sw, spec, tau = materials[case['material']]
        nv, phi = case['nov'], case['phi']
        V = np.array([np.sqrt(1 - nv * nv) * np.cos(phi), np.sqrt(1 - nv * nv) * np.sin(phi), nv])
        ax, ay = axes(roughness, anisotropy)
        matrix = interpolate_author_table(lut, V, ax, ay, args.inverse_interpolation)
        if matrix is None:
            records.append(dict(case=case, status='outside table alpha domain', alpha=[ax, ay]))
            continue
        key = (case['material'], nv, phi)
        if key not in amplitudes:
            L = sample_ggx(V, ax, ay, u, v)
            pdf = ggx_d(unit(L + V), ax, ay) / (2 * (nv + np.linalg.norm(V * [ax, ay, 1])))
            amplitudes[key] = float(np.mean(evaluate(V, L, roughness, anisotropy, sr, sw, spec, tau, table)[:, 1] / pdf))
        c = np.array(case['center'])
        x, y = case['half_size']
        vertices = c + np.array([[-x, -y, 0], [x, -y, 0], [x, y, 0], [-x, y, 0]])
        estimate = amplitudes[key] * integrate(vertices, matrix)
        truth = case['reference'][1]
        records.append(dict(material=case['material'], nov=nv, phi=phi, center=case['center'],
                            half_size=case['half_size'], reference=truth, ltc=estimate,
                            absolute_error=abs(estimate - truth), relative_error=abs(estimate - truth) / max(truth, 1e-4),
                            reference_total=sum(case['reference']),
                            total_error_if_other_lobes_exact=abs(estimate - truth) / max(sum(case['reference']), 1e-4),
                            status='evaluated'))
    evaluated = [r for r in records if r['status'] == 'evaluated']
    visible = [r for r in evaluated if r['reference'] > 1e-4]
    total_visible = [r for r in evaluated if r['reference_total'] > 1e-4]
    stats = dict(cases=len(records), outside_domain=len(records)-len(evaluated),
                 visible_cases=len(visible), median_relative_error=float(np.median([r['relative_error'] for r in visible])),
                 p95_relative_error=float(np.percentile([r['relative_error'] for r in visible], 95)),
                 max_absolute_error=max(r['absolute_error'] for r in evaluated),
                 best_case_total_median=float(np.median([r['total_error_if_other_lobes_exact'] for r in total_visible])),
                 best_case_total_p95=float(np.percentile([r['total_error_if_other_lobes_exact'] for r in total_visible], 95)),
                 best_case_total_max=max(r['total_error_if_other_lobes_exact'] for r in total_visible),
                 method=('inverse M interpolation experiment' if args.inverse_interpolation else 'author M interpolation') +
                     '; clipped physical hemisphere; exact per-case GGX amplitude',
                 scope='shape-fit selection test; numeric amplitudes are offline, not a runtime implementation', results=records)
    filename = 'cloth-anisotropic-ltc-inverse-evaluation.json' if args.inverse_interpolation else 'cloth-anisotropic-ltc-evaluation.json'
    (args.report_dir / filename).write_text(json.dumps(stats, indent=2)+'\n', encoding='utf-8')
    print(json.dumps({k: v for k, v in stats.items() if k != 'results'}, indent=2))


if __name__ == '__main__':
    main()
