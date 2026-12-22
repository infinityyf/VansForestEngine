"""Independent area/hemisphere MIS check of Cloth spherical polygon moments.

This validates geometry integration, not the fitted BRDF or GPU arithmetic.
Includes near-plane, horizon-crossing, reversed-winding and narrow emitters.
"""
import argparse
import json
from pathlib import Path

import numpy as np

from ClothLightingReference import unit
from ClothLTCMath import cosine_moments, integrate
from GenerateClothEnergyLUT import sequence


def reference(center, half_size, rotation, samples):
    u,v=sequence(samples)
    x,y=half_size
    center=np.asarray(center,float)
    points=center+np.stack([(2*u-1)*x,(2*v-1)*y,np.zeros(samples)],axis=1)@rotation.T
    radial=np.sqrt(1-u*u)
    hemisphere=np.stack([radial*np.cos(2*np.pi*v),radial*np.sin(2*np.pi*v),u],axis=1)
    L=np.concatenate([unit(points),hemisphere])
    cosine=L@rotation[:,2]
    t=np.dot(center,rotation[:,2])/np.where(abs(cosine)>1e-20,cosine,1e-20)
    local=(L*t[:,None]-center)@rotation
    hit=(t>0)&(abs(local[:,0])<=x)&(abs(local[:,1])<=y)&(L[:,2]>0)
    area_pdf=np.where((t>0)&(abs(local[:,0])<=x)&(abs(local[:,1])<=y),
                      t*t/np.maximum(abs(cosine)*4*x*y,1e-30),0)
    pdf=.5*(area_pdf+np.where(L[:,2]>0,1/(2*np.pi),0))
    return np.mean(hit[:,None]*np.maximum(L[:,2,None],0)**np.arange(7)/np.maximum(pdf[:,None],1e-30),axis=0)


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--report-dir',type=Path,required=True)
    args=parser.parse_args()
    records=[]
    for angle in (0,np.pi/3,1.8):
        c,s=np.cos(angle),np.sin(angle)
        rotation=np.array([[1,0,0],[0,c,-s],[0,s,c]])
        for center,half_size in [([0,0,.1],[4,4]),([2,0,.05],[2,.1]),
                                 ([0,0,2],[2,4]),([1,-1,2],[.02,3]),
                                 ([0,0,1],[.01,.01]),([0,0,-1],[2,4])]:
            x,y=half_size
            vertices=np.asarray(center)+np.array([[-x,-y,0],[x,-y,0],[x,y,0],[-x,y,0]])@rotation.T
            analytic=cosine_moments(vertices)
            fp32=cosine_moments(vertices.astype(np.float32))
            low=reference(center,half_size,rotation,65536)
            high=reference(center,half_size,rotation,262144)
            assert np.max(abs(analytic-cosine_moments(vertices[::-1])))<1e-10
            assert abs(analytic[1]/np.pi-integrate(vertices,np.eye(3)))<1e-10
            assert np.all(analytic>=-1e-10) and np.all(np.diff(analytic)<=1e-10)
            records.append(dict(angle=angle,center=center,half_size=half_size,analytic=analytic.tolist(),
                reference=high.tolist(),maximum_absolute_error=float(np.max(abs(high-analytic))),
                fp32_maximum_absolute_error=float(np.max(abs(fp32-analytic))),
                convergence_absolute=float(np.max(abs(high-low)))))
    max_error=max(r['maximum_absolute_error'] for r in records)
    max_convergence=max(r['convergence_absolute'] for r in records)
    report=dict(cases=len(records),maximum_absolute_error=max_error,
                fp32_maximum_absolute_error=max(r['fp32_maximum_absolute_error'] for r in records),
                maximum_convergence_absolute=max_convergence,results=records)
    (args.report_dir/'cloth-polygon-moments.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    print(json.dumps({k:v for k,v in report.items() if k!='results'},indent=2))
    assert max_error<.001 and max_convergence<.002


if __name__=='__main__': main()
