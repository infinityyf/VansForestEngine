"""Check every fitted distribution and held-out polygon in FP32 arithmetic.

The inverse uses logarithmic positive triangular factors, not a generic matrix
inverse. This is a CPU precision model; Vulkan readback remains a separate gate.
"""
import argparse
import json
from pathlib import Path

import numpy as np

from ClothLTCMath import decode_inverse_frame,reflection_frame,integrate_inverse
from ValidateClothLTCGrid import interpolate_coefficients


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--grid-dir',type=Path,required=True)
    parser.add_argument('--reference-dir',type=Path,required=True)
    args=parser.parse_args()
    grid=np.load(args.grid_dir/'cloth-ltc-grid-candidate.npz',allow_pickle=False)
    inverse_errors=[];mass_errors=[];minimum_mass=1.;maximum_inverse=0.
    for kind in ('ggx','charlie'):
        for index in np.ndindex(grid[kind+'_amplitudes'].shape):
            orientation=reflection_frame(grid['nov'][index[2]],grid['azimuth'][index[3]]) if kind=='ggx' else np.eye(3)
            for frame in grid[kind+'_frames'][index]:
                a,m=decode_inverse_frame(frame,orientation)
                b,n=decode_inverse_frame(frame,orientation,np.float32)
                inverse_errors.append(float(np.linalg.norm(a-b)/np.linalg.norm(a)))
                mass_errors.append(float(abs(m-n)));minimum_mass=min(minimum_mass,float(m))
                maximum_inverse=max(maximum_inverse,float(np.max(abs(b))))
                assert np.all(np.isfinite(b)) and np.isfinite(n) and n>1e-6
    records=[]
    for suffix in ('','-stress','-random'):
        for case in json.loads((args.reference_dir/f'cloth-rectangle{suffix}-reference.json').read_text())['results']:
            c=np.asarray(case['center']);x,y=case['half_size']
            rotation=np.eye(3) if case['rotation'] is None else np.asarray(case['rotation'])
            vertices=c+np.array([[-x,-y,0],[x,-y,0],[x,y,0],[-x,y,0]])@rotation.T
            p=case['parameters'];nv,phi=case['nov'],case['phi']
            values=[]
            for kind in ('ggx','charlie'):
                r=p['roughness'] if kind=='ggx' else p['sheen_roughness']
                aniso=p['anisotropy'] if kind=='ggx' else 0
                orientation=reflection_frame(nv,phi) if kind=='ggx' else np.array(
                    [[np.cos(phi),-np.sin(phi),0],[np.sin(phi),np.cos(phi),0],[0,0,1]])
                results=[]
                for dtype in (np.float64,np.float32):
                    frames,weights,amp=interpolate_coefficients(grid,kind,r,nv,aniso,phi,dtype)
                    integral=0.
                    for frame,w in zip(frames,weights):
                        inv,mass=decode_inverse_frame(frame,orientation,dtype)
                        value=integrate_inverse(vertices.astype(dtype),inv,mass)
                        assert np.isfinite(value) and value>=0
                        integral+=w*value
                    results.append(float(amp*integral))
                values.append(dict(lobe=kind,fp64=results[0],fp32=results[1],
                    absolute_error=abs(results[0]-results[1])))
            records.append(dict(suite=suffix or 'base',material=case['material'],nov=nv,phi=phi,results=values))
    report=dict(distributions=len(inverse_errors),maximum_inverse_relative_error=max(inverse_errors),
        p95_inverse_relative_error=float(np.percentile(inverse_errors,95)),maximum_mass_absolute_error=max(mass_errors),
        minimum_mass=minimum_mass,maximum_inverse_coefficient=maximum_inverse,polygons=len(records),
        maximum_integral_absolute_error=max(r['absolute_error'] for c in records for r in c['results']),results=records)
    (args.grid_dir/'cloth-ltc-fp32-frame-validation.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps({k:v for k,v in report.items() if k!='results'},indent=2))
    assert report['maximum_integral_absolute_error']<.005


if __name__=='__main__': main()
