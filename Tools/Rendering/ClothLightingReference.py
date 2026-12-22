"""Offline rectangle reference for the current Cloth closure.

Balance MIS combines uniform area, GGX visible normals, Charlie normals and
uniform sphere directions. This resolves narrow satin highlights as well as
backlit diffuse transmission; it is not a selectable runtime rendering mode.
Requires numpy and Pillow. Run with PYTHONDONTWRITEBYTECODE=1.
"""
import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image

from GenerateClothEnergyLUT import ROOT, sequence, lookup, distribution, charlie_lambda


def unit(v):
    return v / np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1e-20)


def axes(roughness, anisotropy):
    alpha = max(roughness * roughness, .002)
    aspect = np.sqrt(max(1 - .9 * anisotropy, .1))
    return max(alpha / aspect, .002), max(alpha * aspect, .002)


def fresnel(cosine):
    return .04 + .96 * (1 - np.clip(cosine, 0, 1)) ** 5


def ggx_d(H, ax, ay):
    denominator = (H[:, 0] / ax) ** 2 + (H[:, 1] / ay) ** 2 + H[:, 2] ** 2
    return 1 / np.maximum(np.pi * ax * ay * denominator ** 2, 1e-6)


def sample_ggx(V, ax, ay, u, v):
    vh = unit(V * [ax, ay, 1])
    t1 = np.array([-vh[1], vh[0], 0])
    t1 = unit(t1) if np.dot(t1, t1) > 1e-12 else np.array([1, 0, 0])
    t2 = np.cross(vh, t1)
    p1 = np.sqrt(u) * np.cos(2 * np.pi * v)
    p2 = np.sqrt(u) * np.sin(2 * np.pi * v)
    blend = .5 * (1 + vh[2])
    p2 = (1 - blend) * np.sqrt(np.maximum(1 - p1 * p1, 0)) + blend * p2
    H = unit((p1[:, None] * t1 + p2[:, None] * t2 +
              np.sqrt(np.maximum(1 - p1 * p1 - p2 * p2, 0))[:, None] * vh) * [ax, ay, 1])
    return 2 * np.sum(H * V, axis=1)[:, None] * H - V


def lobe_pdf(kind, V, roughness, anisotropy, L):
    """The same GGX-VNDF/Charlie-NDF proposal in all offline integrators."""
    H=unit(L+V)
    if kind=='ggx':
        ax,ay=axes(roughness,anisotropy)
        return np.where(H[:,2]>0,ggx_d(H,ax,ay)/(2*(V[2]+np.linalg.norm(V*[ax,ay,1]))),0)
    if kind!='charlie':raise ValueError('Unknown optical lobe')
    alpha=max(roughness*roughness,1e-4)
    return distribution(np.abs(H[:,2]),alpha)*np.abs(H[:,2])/np.maximum(4*np.abs(H@V),1e-30)


def evaluate(V, L, roughness, anisotropy, sheen_roughness, sheen_weight,
             specular_weight, tau, table):
    """Returns diffuse, GGX and Charlie contributions, including abs(N dot L).

    Unit white albedo/sheencolor separate optical errors from color encoding.
    N=(0,0,1), T=(1,0,0); rotate V and rectangle to exercise fiber orientation.
    """
    nv = max(V[2], 1e-4)
    nl = np.maximum(L[:, 2], 0)
    H = unit(L + V)
    nh = np.clip(H[:, 2], 0, 1)
    vh = np.clip(np.sum(H * V, axis=1), 0, 1)
    ax, ay = axes(roughness, anisotropy)
    d = ggx_d(H, ax, ay)
    sv = np.linalg.norm(V * [ax, ay, 1])
    sl = np.linalg.norm(L * [ax, ay, 1], axis=1)
    vis = .5 / np.maximum(nl * sv + nv * sl, 1e-5)
    ev = lookup(table[:, :, 2], nv, sheen_roughness)
    el = lookup(table[:, :, 2], nl, sheen_roughness)
    scale = np.clip(1 - sheen_weight * np.maximum(ev, el), 0, 1)
    diffuse = (1 - fresnel(nv) * specular_weight) * (1 - fresnel(nl) * specular_weight) * scale * nl / np.pi
    ggx = d * vis * fresnel(vh) * specular_weight * scale * nl
    alpha = max(sheen_roughness ** 2, 1e-4)
    norm = np.minimum(lookup(table[:, :, 0], nv, sheen_roughness),
                      lookup(table[:, :, 0], nl, sheen_roughness))
    charlie_vis = 1 / np.maximum((1 + charlie_lambda(nv, alpha) + charlie_lambda(nl, alpha)) *
                                4 * nv * np.maximum(nl, 1e-4), 1e-5)
    sheen = sheen_weight * distribution(nh, alpha) * charlie_vis * norm * nl
    return np.stack([diffuse * (1 - tau) + tau * np.maximum(-L[:, 2], 0) / np.pi,
                     ggx * (1 - tau), sheen * (1 - tau)], axis=1)


def rectangle(V, center, half_size, material, table, samples, rotation=None):
    """Unit-radiance, two-sided rectangle, with optional orthonormal orientation.

    No distance fudge or engine light-intensity conversion is hidden here.
    Reference solid angle is cos(emitter) dA / distance**2.
    """
    u, v = sequence(samples)
    center = np.asarray(center, dtype=float)
    orientation = np.eye(3) if rotation is None else np.asarray(rotation,dtype=float)
    if not np.allclose(orientation.T@orientation,np.eye(3),atol=1e-8):
        raise ValueError('Rectangle orientation must be orthonormal')
    emitter_normal = orientation[:,2]
    hw, hh = half_size
    area = 4 * hw * hh
    area_points = center + np.stack([(2 * u - 1) * hw, (2 * v - 1) * hh, np.zeros(samples)], axis=1) @ orientation.T
    ax, ay = axes(material['roughness'], material['anisotropy'])
    alpha = max(material['sheen_roughness'] ** 2, 1e-4)
    sh = u ** (1 / (2 + 1 / alpha))
    Hc = np.stack([sh * np.cos(2 * np.pi * v), sh * np.sin(2 * np.pi * v), np.sqrt(1 - sh * sh)], axis=1)
    Lc = 2 * np.sum(Hc * V, axis=1)[:, None] * Hc - V
    z = 2 * u - 1
    radial = np.sqrt(1 - z * z)
    sphere = np.stack([radial * np.cos(2 * np.pi * v), radial * np.sin(2 * np.pi * v), z], axis=1)
    L = np.concatenate([unit(area_points), sample_ggx(V, ax, ay, u, v), Lc, sphere])
    emitter_cosine = L @ emitter_normal
    denominator = np.where(np.abs(emitter_cosine) > 1e-12, emitter_cosine, 1e-12)
    distance = np.dot(center,emitter_normal) / denominator
    hit = (L * distance[:, None]-center) @ orientation
    inside = (distance > 0) & (np.abs(hit[:, 0]) <= hw) & (np.abs(hit[:, 1]) <= hh)
    pdf_area = np.where(inside, distance ** 2 / np.maximum(np.abs(emitter_cosine) * area, 1e-30), 0)
    pdf_ggx = lobe_pdf('ggx',V,material['roughness'],material['anisotropy'],L)
    pdf_charlie = lobe_pdf('charlie',V,material['sheen_roughness'],0,L)
    pdf = .25 * (pdf_area + pdf_ggx + pdf_charlie + 1 / (4 * np.pi))
    value = evaluate(V, L, table=table, **material) * inside[:, None] / pdf[:, None]
    return np.mean(value, axis=0)


MATERIALS = {
    'cotton': dict(roughness=.85, anisotropy=.1, sheen_roughness=.7, sheen_weight=.2, specular_weight=.2, tau=0),
    'velvet': dict(roughness=.8, anisotropy=.2, sheen_roughness=.45, sheen_weight=.8, specular_weight=.15, tau=0),
    'satin': dict(roughness=.25, anisotropy=.85, sheen_roughness=.5, sheen_weight=.15, specular_weight=1, tau=0),
    'narrow_satin': dict(roughness=.045, anisotropy=.95, sheen_roughness=.045, sheen_weight=.2, specular_weight=1, tau=0),
    'linen': dict(roughness=.9, anisotropy=.2, sheen_roughness=.7, sheen_weight=.2, specular_weight=.15, tau=.2),
}

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--report-dir', type=Path, required=True)
    parser.add_argument('--samples', type=int, default=32768)
    parser.add_argument('--stress', action='store_true',help='Independent near/large/tilted and off-axis rectangle cases')
    parser.add_argument('--random-cases',type=int,default=0,help='Independent continuous material/light parameter cases')
    args = parser.parse_args()
    table = np.asarray(Image.open(ROOT / 'EngineAssets/Textures/ClothBRDFLUT.png').convert('RGB'), dtype=float) / 255
    lambert = dict(roughness=.7, anisotropy=0, sheen_roughness=.6,
                   sheen_weight=0, specular_weight=0, tau=0)
    analytic = 4 / (np.pi * np.sqrt(2)) * np.arctan(1 / np.sqrt(2))
    numeric = rectangle(np.array([0., 0., 1.]), [0, 0, 1], [1, 1], lambert, table, args.samples * 4)[0]
    assert abs(numeric - analytic) < .001, 'MIS disagrees with analytic Lambert rectangle'
    materials = MATERIALS
    cases = []
    angle=np.pi/3
    tilted=np.array([[1,0,0],[0,np.cos(angle),-np.sin(angle)],[0,np.sin(angle),np.cos(angle)]])
    lights = [([0,0,2],[.2,.2],None),([0,0,2],[2,1],None),([2,0,1],[2,.1],None),([0,0,-2],[2,1],None)]
    if args.stress:
        lights=[([0,0,.1],[4,4],None),([2,0,.05],[2,.1],None),([0,0,2],[2,4],tilted),([1,-1,2],[.02,3],tilted)]
    inputs=[]
    for name, material in materials.items():
        for nv in ([.015,.25,.85] if args.stress else [.05, .5, 1]):
            for phi in ([np.pi/4] if args.stress else [0, np.pi / 2]):
                V = np.array([np.sqrt(1 - nv * nv) * np.cos(phi), np.sqrt(1 - nv * nv) * np.sin(phi), nv])
                for center, size, rotation in lights:
                    inputs.append((name,material,nv,phi,center,size,rotation))
    if args.random_cases:
        inputs=[]
        rng=np.random.default_rng(19383)
        for i in range(args.random_cases):
            u=rng.random(8)
            material=dict(roughness=.045+.955*u[0]**2,anisotropy=.95*u[1],
                sheen_roughness=.045+.955*u[2],sheen_weight=u[3],
                specular_weight=1. if i%3==0 else u[4],tau=0. if i%3==0 else u[5])
            nv=.0001+.9999*u[6]**3;phi=u[7]*np.pi/2
            center=[float(rng.uniform(-3,3)),float(rng.uniform(-3,3)),float(10**rng.uniform(-1,1))]
            size=10**rng.uniform(-1.5,.7,2)
            angle=rng.uniform(-1.4,1.4);c,s=np.cos(angle),np.sin(angle)
            rotation=np.array([[1,0,0],[0,c,-s],[0,s,c]])
            inputs.append((f'random_{i}',material,nv,phi,center,size.tolist(),rotation))
    for name,material,nv,phi,center,size,rotation in inputs:
        V=np.array([np.sqrt(1-nv*nv)*np.cos(phi),np.sqrt(1-nv*nv)*np.sin(phi),nv])
        low=rectangle(V,center,size,material,table,args.samples,rotation)
        high=rectangle(V,center,size,material,table,args.samples*4,rotation)
        absolute=float(np.max(np.abs(high-low)))
        relative=float(np.sum(np.abs(high-low))/max(np.sum(high),1e-4))
        cases.append(dict(material=name,parameters=material,nov=float(nv),phi=float(phi),center=center,half_size=size,
            rotation=None if rotation is None else rotation.tolist(),reference=high.tolist(),
            convergence_absolute=absolute,convergence_relative=relative))
    stats = dict(method='balance MIS: area + GGX VNDF + Charlie NDF + sphere',
                 samples_per_proposal=args.samples * 4, cases=len(cases),
                 max_convergence_absolute=max(c['convergence_absolute'] for c in cases),
                 max_convergence_relative=max(c['convergence_relative'] for c in cases),
                 lambert_analytic=float(analytic), lambert_reference=float(numeric),
                 scope='offline unit-radiance reference; no claim of runtime LTC accuracy', results=cases)
    args.report_dir.mkdir(parents=True, exist_ok=True)
    suffix='-random' if args.random_cases else '-stress' if args.stress else ''
    filename=f'cloth-rectangle{suffix}-reference.json'
    (args.report_dir / filename).write_text(json.dumps(stats, indent=2) + '\n', encoding='utf-8')
    print(json.dumps({k: v for k, v in stats.items() if k != 'results'}, indent=2), flush=True)
    assert stats['max_convergence_absolute'] < .005, 'Reference has not converged; increase samples'


if __name__ == '__main__':
    main()
