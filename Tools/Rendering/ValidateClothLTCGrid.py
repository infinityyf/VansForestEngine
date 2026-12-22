"""Held-out rectangle validation for the continuous Cloth LTC grid candidate.

Reports every optical component, interpolation validity and full-closure error.
Diffuse Fresnel is integrated with spherical polygon moments; the residual
sheen budget uses two moment-matched cosine quadrature points. GGX uses the
closest emitter point to the reflected view for its sheen budget. These remain
explicit candidate approximations, not hidden selectable runtime modes.
"""
import argparse
import itertools
import json
from pathlib import Path

import numpy as np
from PIL import Image

from ClothLightingReference import ROOT, fresnel, unit, evaluate
from GenerateClothEnergyLUT import lookup
from ClothLTCMath import decode_frames, reflection_frame, integrate, cosine_moments


def interpolate_coefficients(grid, kind, roughness, nov, anisotropy=0, phi=0,dtype=np.float64):
    coordinate = [(roughness-.045)/.955]
    if kind == 'ggx': coordinate.append(anisotropy/.95)
    coordinate.append(((max(nov,.0001)-.0001)/.9999)**(1/3))
    if kind == 'ggx': coordinate.append(phi/(np.pi/2))
    dimensions = grid[kind+'_amplitudes'].shape
    position = np.clip(coordinate,0,1)*(np.asarray(dimensions)-1)
    low = np.floor(position).astype(int);high = np.minimum(low+1,np.asarray(dimensions)-1)
    blend = np.asarray(position-low,dtype=dtype)
    frames,w,amp = np.zeros((2,9),dtype=dtype),np.zeros(2,dtype=dtype),dtype(0)
    for corner in itertools.product((0,1),repeat=len(dimensions)):
        index = tuple(high[i] if c else low[i] for i,c in enumerate(corner))
        weight = np.prod([blend[i] if c else 1-blend[i] for i,c in enumerate(corner)])
        frames += grid[kind+'_frames'][index]*weight
        w += grid[kind+'_weights'][index]*weight
        amp += grid[kind+'_amplitudes'][index]*weight
    return frames,w,amp


def grid_sample(grid, kind, roughness, nov, anisotropy=0, phi=0):
    frames,w,amp=interpolate_coefficients(grid,kind,roughness,nov,anisotropy,phi)
    M = decode_frames(frames)
    if kind == 'ggx':
        M = reflection_frame(nov,phi)[None]@M
    if not np.all(np.isfinite(M)) or np.min(np.linalg.det(M)) <= 0:
        raise ValueError(f'Invalid interpolated matrix at {kind}: {roughness,nov,anisotropy,phi}')
    if not np.isfinite(amp) or not 0 <= amp <= 1.00001 or abs(np.sum(w)-1) > 1e-5 or min(w) < 0:
        raise ValueError('Unbounded interpolated amplitude/weights')
    if kind == 'charlie':
        c,s = np.cos(phi),np.sin(phi)
        M = np.array([[c,-s,0],[s,c,0],[0,0,1]])[None] @ M
    return M,w,amp


def ltc_integral(vertices, sampled):
    matrices,weights,amplitude = sampled
    return amplitude*sum(w*integrate(vertices,M) for w,M in zip(weights,matrices))


def rectangle_candidate(grid, table, material, nv, phi, center, half_size, rotation=None):
    c = np.asarray(center,dtype=float);x,y = half_size
    orientation = np.eye(3) if rotation is None else np.asarray(rotation)
    vertices = c+np.array([[-x,-y,0],[x,-y,0],[x,y,0],[-x,y,0]])@orientation.T
    roughness,aniso,sr,sw,spec,tau = (material[k] for k in
        ('roughness','anisotropy','sheen_roughness','sheen_weight','specular_weight','tau'))
    ev = lookup(table[:,:,2],nv,sr)
    moments = cosine_moments(vertices)
    reflected_diffuse = 0.
    if moments[1]>1e-12:
        normalized = moments[1:]/moments[1]
        mean = normalized[1];variance = max(normalized[2]-mean*mean,0)
        skew = (normalized[3]-3*mean*normalized[2]+2*mean**3)/max(variance,1e-14)
        spread = np.sqrt(skew*skew+4*variance)
        nl = np.array([mean+(skew-spread)/2,mean+(skew+spread)/2])
        if min(nl)<-1e-6 or max(nl)>1.000001:
            raise ValueError(f'Invalid cosine moment quadrature: {nl}')
        nl=np.clip(nl,0,1)
        weights=np.array([(nl[1]-mean)/spread,(mean-nl[0])/spread]) if spread>1e-10 else np.array([.5,.5])
        fresnel_integral = .04+.96*np.dot([1,-5,10,-10,5,-1],normalized)
        residual = np.maximum(lookup(table[:,:,2],nl,sr)-ev,0)
        attenuation = (1-spec*fresnel_integral)*(1-sw*ev)-sw*np.dot(weights,(1-spec*fresnel(nl))*residual)
        reflected_diffuse = (1-spec*fresnel(nv))*attenuation*moments[1]/np.pi
    diffuse = reflected_diffuse*(1-tau)+tau*integrate(-vertices,np.eye(3))
    ggx = grid_sample(grid,'ggx',roughness,nv,aniso,phi)
    fmean=.04+.96/21
    ggx=(ggx[0],ggx[1],min(ggx[2],1-(1-fresnel(nv))*(1-fmean)))
    reflected = reflection_frame(nv,phi)[:,2]
    plane_dot = np.dot(reflected,orientation[:,2])
    distance = np.dot(c,orientation[:,2])/plane_dot if abs(plane_dot)>1e-10 else -1
    local_hit = ((reflected*distance-c)@orientation) if distance>0 else np.zeros(3)
    closest = c+orientation@np.array([np.clip(local_hit[0],-x,x),np.clip(local_hit[1],-y,y),0])
    representative_nl = max(unit(closest)[2],0)
    base_scale = max(1-sw*max(ev,lookup(table[:,:,2],representative_nl,sr)),0)
    specular = ltc_integral(vertices,ggx)*spec*base_scale*(1-tau)
    charlie=grid_sample(grid,'charlie',sr,nv,phi=phi)
    charlie=(charlie[0],charlie[1],min(charlie[2],ev))
    sheen = ltc_integral(vertices,charlie)*sw*(1-tau)
    centre_direction=unit(c)
    angular_radius=np.arccos(np.clip(np.min(unit(vertices)@centre_direction),-1,1))
    if angular_radius<.75*sr and np.min(vertices[:,2])>0:
        nodes,weights=np.polynomial.legendre.leggauss(3)
        q=np.asarray([[a,b,0] for a in nodes for b in nodes]);w=np.outer(weights,weights).reshape(-1)
        points=c+(q*[x,y,0])@orientation.T
        L=unit(points);V=np.array([np.sqrt(1-nv*nv)*np.cos(phi),np.sqrt(1-nv*nv)*np.sin(phi),nv])
        response=evaluate(V,L,table=table,**material)[:,2]
        sheen=x*y*np.sum(w*response*np.abs(L@orientation[:,2])/np.sum(points*points,axis=1))
    return np.array([diffuse,specular,sheen])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--grid-dir',type=Path,required=True)
    parser.add_argument('--reference-dir',type=Path,required=True)
    parser.add_argument('--stress',action='store_true')
    parser.add_argument('--random',action='store_true')
    args = parser.parse_args()
    grid = np.load(args.grid_dir/'cloth-ltc-grid-candidate.npz',allow_pickle=False)
    table = np.asarray(Image.open(ROOT/'EngineAssets/Textures/ClothBRDFLUT.png').convert('RGB'),dtype=float)/255
    suffix = '-random' if args.random else '-stress' if args.stress else ''
    reference = json.loads((args.reference_dir/f'cloth-rectangle{suffix}-reference.json').read_text(encoding='utf-8'))
    rng = np.random.default_rng(430)
    conditions = []
    for kind in ('ggx','charlie'):
        matrices = decode_frames(grid[kind+'_frames']).reshape(-1,3,3)
        singular = np.linalg.svd(matrices,compute_uv=False)
        conditions.append(dict(lobe=kind,minimum_determinant=float(np.min(np.linalg.det(matrices))),
                               maximum_condition=float(np.max(singular[:,0]/singular[:,-1]))))
        for _ in range(4096):
            r,a,n,p = rng.random(4)
            grid_sample(grid,kind,.045+.955*r,.0001+.9999*n**3,.95*a,np.pi/2*p)
    records=[]
    for case in reference['results']:
        estimate = rectangle_candidate(grid,table,case['parameters'],case['nov'],case['phi'],case['center'],case['half_size'],case['rotation'])
        truth = np.asarray(case['reference']);difference = np.abs(estimate-truth)
        records.append(dict(material=case['material'],nov=case['nov'],phi=case['phi'],center=case['center'],half_size=case['half_size'],rotation=case.get('rotation'),
                            reference=truth.tolist(),estimate=estimate.tolist(),component_absolute_error=difference.tolist(),
                            total_reference=float(np.sum(truth)),total_absolute_error=float(abs(np.sum(estimate)-np.sum(truth))),
                            total_relative_error=float(abs(np.sum(estimate)-np.sum(truth))/max(np.sum(truth),1e-4))))
    visible=[r for r in records if r['total_reference']>1e-4]
    report=dict(scope='complete candidate approximation, held-out rectangles; not GPU/performance acceptance',
                interpolation_random_checks=8192,matrices=conditions,
                median_relative_error=float(np.median([r['total_relative_error'] for r in visible])),
                p95_relative_error=float(np.percentile([r['total_relative_error'] for r in visible],95)),
                maximum_relative_error=max(r['total_relative_error'] for r in visible),
                maximum_absolute_error=max(r['total_absolute_error'] for r in records),results=records)
    (args.grid_dir/f'cloth-ltc-grid{suffix}-validation.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    print(json.dumps({k:v for k,v in report.items() if k!='results'},indent=2),flush=True)


if __name__=='__main__':
    main()
