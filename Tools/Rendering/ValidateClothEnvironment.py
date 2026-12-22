"""Validate an environment candidate against converged full-closure HDR MIS."""
import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image

from ClothLightingReference import ROOT, MATERIALS, fresnel
from GenerateClothEnergyLUT import lookup
from ClothEnvironmentReference import integrate, environments, prefiltered, audit_kernel_positivity


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--report-dir',type=Path,required=True)
    parser.add_argument('--samples',type=int,default=16384)
    args=parser.parse_args()
    fitted=json.loads((args.report_dir/'cloth-environment-feasibility.json').read_text())
    full=fitted['closure']=='full'
    positivity=audit_kernel_positivity(fitted['nodes'])
    (args.report_dir/'cloth-environment-positivity.json').write_text(json.dumps(positivity,indent=2)+'\n',encoding='utf-8')
    table=np.asarray(Image.open(ROOT/'EngineAssets/Textures/ClothBRDFLUT.png').convert('RGBA'),dtype=float)/255
    nodes={(n['material'],n['nov'],n['phi'],n['lobe']):n for n in fitted['nodes']}
    cases=[]
    for name,material in MATERIALS.items():
        for nv in (.05,.5,1.):
            for phi in (0,np.pi/2):
                V=np.array([np.sqrt(1-nv*nv)*np.cos(phi),np.sqrt(1-nv*nv)*np.sin(phi),nv])
                g=nodes[name,nv,phi,'ggx'];s=nodes[name,nv,phi,'charlie']
                sw,spec,tau=material['sheen_weight'],material['specular_weight'],material['tau'];sr=material['sheen_roughness']
                ev=lookup(table[:,:,2],nv,sr);mean=.04+.96/21
                diffuse_scale=(1-spec*fresnel(nv))*(1-spec*mean-sw*lookup(table[:,:,1],nv,sr)+spec*sw*lookup(table[:,:,3],nv,sr)*mean)
                for env in environments():
                    low=integrate(V,material,table,env,args.samples)
                    truth=integrate(V,material,table,env,args.samples*4)
                    estimates=[]
                    back=prefiltered(env,[0,0,-1],1,args.samples*4)
                    if full:
                        d=nodes[name,nv,phi,'diffuse']
                        reflected=sum(w*prefiltered(env,direction,r,args.samples*4)
                            for direction,r,w in zip(d['directions'],d['roughnesses'],d['weights']))*d['amplitude']
                        estimates.append(reflected*(1-tau)+tau*back)
                    else:
                        front=prefiltered(env,[0,0,1],1,args.samples*4)
                        estimates.append(diffuse_scale*(1-tau)*front+tau*back)
                    if full:
                        ggx=sum(w*prefiltered(env,d,r,args.samples*4)
                            for d,r,w in zip(g['directions'],g['roughnesses'],g['weights']))
                    else:
                        ggx=sum(w*prefiltered(env,d,r,args.samples*4)*max(1-sw*max(ev,lookup(table[:,:,2],max(d[2],0),sr)),0)
                            for d,r,w in zip(g['directions'],g['roughnesses'],g['weights']))
                    estimates.append(ggx*g['amplitude']*(1 if full else spec)*(1-tau))
                    sheen=sum(w*prefiltered(env,d,r,args.samples*4) for d,r,w in zip(s['directions'],s['roughnesses'],s['weights']))
                    estimates.append(sheen*(s['amplitude'] if full else min(s['amplitude'],ev)*sw)*(1-tau))
                    estimate=np.asarray(estimates);total=float(np.sum(truth))
                    if not all(np.all(np.isfinite(value)) for value in (low,truth,estimate)):
                        raise ValueError(f'Nonfinite environment response: {name}, {nv}, {phi}, {env["name"]}')
                    cases.append(dict(material=name,nov=nv,phi=phi,environment=env['name'],reference=truth.tolist(),
                        estimate=estimate.tolist(),convergence_absolute_error=float(np.max(abs(low-truth))),
                        absolute_error=float(abs(np.sum(estimate)-total)),relative_error=float(abs(np.sum(estimate)-total)/max(total,1e-4))))
    visible=[c for c in cases if sum(c['reference'])>1e-4]
    report=dict(scope='complete candidate; independent HDR proposal reference; full diffuse fit' if full else
        'complete candidate with existing cosine diffuse resource; independent HDR proposal reference',
        components=fitted['components'],closure=fitted['closure'],kernel_weights=fitted['kernel_weights'],
        negative_kernel_nodes=positivity['negative_nodes'],
        cases=len(cases),reference_samples_per_proposal=args.samples*4,
        median_relative_error=float(np.median([c['relative_error'] for c in visible])),
        p95_relative_error=float(np.percentile([c['relative_error'] for c in visible],95)),
        maximum_relative_error=max(c['relative_error'] for c in visible),maximum_absolute_error=max(c['absolute_error'] for c in cases),
        maximum_reference_convergence_absolute_error=max(c['convergence_absolute_error'] for c in cases),results=cases)
    # These are the plan's sampled HDR gates, not proof of interpolation,
    # real cubemap mip behaviour, GPU implementation or production cost.
    limits=dict(median_relative_error=.05,p95_relative_error=.15,
                maximum_reference_convergence_absolute_error=.005,negative_kernel_nodes=0)
    checks={name:report[name]<=limit for name,limit in limits.items()}
    report['sampled_quality_gate']=dict(passed=all(checks.values()),limits=limits,checks=checks)
    report['production_validation_complete']=False
    (args.report_dir/'cloth-environment-validation.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    print(json.dumps({k:v for k,v in report.items() if k!='results'},indent=2),flush=True)
    if not report['sampled_quality_gate']['passed']:
        raise SystemExit(1)


if __name__=='__main__':main()
