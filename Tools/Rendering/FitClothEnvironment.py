"""Evaluate a bounded mixture of existing GGX-prefiltered environment reads.

This is an offline candidate. It cannot publish runtime resources. Full sphere
L1 includes leakage behind the physical surface; amplitudes remain those of the
same Cloth BSDF. Signed-kernel experiments retain a negativity penalty and an
independent positivity audit. No material type or alternate schema is introduced.
"""
import argparse
import json
import time
from pathlib import Path

import numpy as np
from PIL import Image
import torch

from ClothLightingReference import ROOT, MATERIALS, evaluate, unit, lobe_pdf
from GenerateClothLTCCandidate import samples_and_pdf
from GenerateClothEnergyLUT import sequence
from ClothEnvironmentReference import environments, radiance, prefiltered


def fit(directions,targets,pdfs,iterations,device,objective,components,kernel_weights):
    tensor=lambda x:torch.tensor(np.asarray(x),dtype=torch.float32,device=device)
    L,target,q=map(tensor,(directions,targets,pdfs))
    starts=[];widths=[]
    for samples,density,pdf in zip(directions,targets,pdfs):
        mass=np.maximum(density/np.maximum(pdf,1e-30),0);mass/=max(sum(mass),1e-30)
        # Deterministic weighted spherical clustering seeds broad/anisotropic
        # lobes without guessing a material-specific bent normal.
        mean=unit(np.sum(samples*mass[:,None],axis=0));centres=[mean]
        for _ in range(components-1):
            separation=1-np.max(samples@np.asarray(centres).T,axis=1)
            centres.append(samples[np.argmax(mass*separation)])
        centres=np.asarray(centres)
        for _ in range(20):
            label=np.argmax(samples@centres.T,axis=1)
            for k in range(components):
                selected=label==k
                if np.sum(mass[selected])>1e-8:
                    centres[k]=unit(np.sum(samples[selected]*mass[selected,None],axis=0))
        width=[]
        for k in range(components):
            selected=label==k
            cosine=np.clip(samples[selected]@centres[k],-1,1)
            variance=np.sum((1-cosine)*mass[selected])/max(np.sum(mass[selected]),1e-30)
            width.append(np.clip((variance*.5)**.25,.005,.98))
        starts.append(centres);widths.append(width)
    axis=tensor(starts).requires_grad_()
    rough=torch.logit(tensor(widths).clamp(.001,.999)).requires_grad_()
    logits=torch.full((len(directions),components),1/components if kernel_weights=='signed' else 0.0,
        dtype=torch.float32,device=device,requires_grad=True)
    optimizer=torch.optim.Adam([axis,rough,logits],lr=.007)
    parameters=[axis,rough,logits]
    best_loss=torch.full((len(directions),),float('inf'),device=device)
    best_parameters=[p.detach().clone() for p in parameters]
    for step in range(iterations):
        D=torch.nn.functional.normalize(axis,dim=-1)
        r=.001+.999*rough.sigmoid();s=r**4;delta=1-s
        normalization=torch.where(delta<.01,.25+delta/6+11*delta**2/96+13*delta**3/160,
            (1-s+2*s*torch.log(2*s/(1+s)))/delta.square().clamp_min(1e-20))
        # Squared unit-vector distance preserves tiny angles in FP32. Taking
        # 1-dot(L,D) loses the narrowest supported satin kernel to cancellation.
        separation=.5*(L[:,:,None]-D[:,None]).square().sum(-1)
        t=(1-separation).clamp(0,1)
        denominator=separation+s[:,None]*(2-separation)
        density=t*s[:,None]/(np.pi*denominator.square().clamp_min(1e-20)*normalization[:,None])
        weights=logits-logits.mean(-1,keepdim=True)+1/components if kernel_weights=='signed' else logits.softmax(-1)
        density=(density*weights[:,None]).sum(-1)
        if objective=='l1':
            error=(density-target).abs()
        elif objective=='relative_l1':
            # An environment-independent density objective emphasizes tails
            # and the physical horizon. The fixed density floor keeps zero
            # target support meaningful without dividing by zero.
            error=(density-target).abs()/(target+.01)
        else:
            error=(torch.sqrt(density+1e-12)-torch.sqrt(target+1e-12)).square()
        if kernel_weights=='signed':
            # Signed kernels are only a feasibility experiment. Penalize
            # negative density explicitly and report it; never hide it by
            # clamping the convolution result or publish this candidate.
            error=error+8*(-density).clamp_min(0)
        per_case=(error/q.clamp_min(1e-20)).mean(-1)
        loss=per_case.mean()
        if not torch.isfinite(loss):raise ValueError('Nonfinite environment fit')
        with torch.no_grad():
            improved=per_case<best_loss
            best_loss[improved]=per_case[improved]
            for stored,current in zip(best_parameters,parameters):
                stored[improved]=current[improved]
        optimizer.zero_grad();loss.backward()
        torch.nn.utils.clip_grad_norm_(parameters,1)
        optimizer.step()
    axis,rough,logits=best_parameters
    weights=logits-logits.mean(-1,keepdim=True)+1/components if kernel_weights=='signed' else logits.softmax(-1)
    return torch.nn.functional.normalize(axis,dim=-1).cpu().numpy(),(.001+.999*rough.sigmoid()).cpu().numpy(),weights.cpu().numpy(),best_loss.cpu().numpy()


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--report-dir',type=Path,required=True)
    parser.add_argument('--samples',type=int,default=4096)
    parser.add_argument('--iterations',type=int,default=700)
    parser.add_argument('--device',default='cuda')
    parser.add_argument('--objective',choices=('l1','hellinger','relative_l1'),default='l1')
    parser.add_argument('--components',type=int,choices=(4,8,16),default=4)
    parser.add_argument('--kernel-weights',choices=('nonnegative','signed'),default='nonnegative')
    parser.add_argument('--closure',choices=('isolated','full'),default='isolated')
    args=parser.parse_args();args.report_dir.mkdir(parents=True,exist_ok=True)
    if args.samples<1 or args.iterations<1:
        parser.error('Samples and iterations must be positive')
    if args.kernel_weights=='signed' and args.objective!='l1':
        parser.error('Signed-kernel feasibility requires L1 and an explicit negativity penalty')
    table=np.asarray(Image.open(ROOT/'EngineAssets/Textures/ClothBRDFLUT.png').convert('RGB'),dtype=float)/255
    nodes=[];L_all=[];q_all=[];targets=[];amplitudes=[]
    u,v=sequence(args.samples);z=2*u-1
    sphere=np.stack([np.sqrt(1-z*z)*np.cos(2*np.pi*v),np.sqrt(1-z*z)*np.sin(2*np.pi*v),z],axis=1)
    started=time.monotonic()
    for name,material in MATERIALS.items():
        for nv in (.05,.5,1.):
            for phi in (0,np.pi/2):
                V=np.array([np.sqrt(1-nv*nv)*np.cos(phi),np.sqrt(1-nv*nv)*np.sin(phi),nv])
                lobes=[('diffuse',0),('ggx',1),('charlie',2)] if args.closure=='full' else [('ggx',1),('charlie',2)]
                for kind,column in lobes:
                    r=material['roughness'] if kind=='ggx' else material['sheen_roughness'];a=material['anisotropy'] if kind=='ggx' else 0
                    if kind=='diffuse':
                        azimuth=2*np.pi*v
                        cosine=np.stack([np.sqrt(u)*np.cos(azimuth),np.sqrt(u)*np.sin(azimuth),np.sqrt(1-u)],axis=1)
                        hemisphere=np.stack([np.sqrt(1-u*u)*np.cos(azimuth),np.sqrt(1-u*u)*np.sin(azimuth),u],axis=1)
                        L=np.concatenate([cosine,hemisphere,sphere])
                        q=(np.maximum(L[:,2],0)/np.pi+np.where(L[:,2]>0,1/(2*np.pi),0)+1/(4*np.pi))/3
                    else:
                        L,_=samples_and_pdf(kind,V,r,a,args.samples)
                        L=np.concatenate([L,sphere])
                        p=lobe_pdf(kind,V,r,a,L)
                        q=(p+np.where(L[:,2]>0,1/(2*np.pi),0)+1/(4*np.pi))/3
                    if args.closure=='full':
                        parameters=dict(material,tau=0)
                    elif kind=='ggx':
                        parameters=dict(roughness=r,anisotropy=a,sheen_roughness=.6,sheen_weight=0,specular_weight=1,tau=0)
                    else:
                        parameters=dict(roughness=.5,anisotropy=0,sheen_roughness=r,sheen_weight=1,specular_weight=0,tau=0)
                    raw=evaluate(V,L,table=table,**parameters)[:,column];amp=float(np.mean(raw/q))
                    density=raw/max(amp,1e-30) if amp>1e-7 else np.maximum(L[:,2],0)/np.pi
                    nodes.append(dict(material=name,parameters=material,nov=nv,phi=phi,lobe=kind,amplitude=amp))
                    L_all.append(L);q_all.append(q);targets.append(density);amplitudes.append(amp)
    D,R,W,loss=fit(L_all,targets,q_all,args.iterations,args.device,args.objective,args.components,args.kernel_weights)
    cases=[];lights=environments()
    for i,node in enumerate(nodes):
        for env in lights:
            truth=float(np.mean(targets[i]*radiance(L_all[i],env)/q_all[i]))*amplitudes[i]
            estimate=float(sum(w*prefiltered(env,d,r) for d,r,w in zip(D[i],R[i],W[i])))*amplitudes[i]
            cases.append(dict(**node,environment=env['name'],reference=truth,estimate=estimate,
                relative_error=abs(estimate-truth)/max(truth,1e-4),absolute_error=abs(estimate-truth)))
    visible=[c for c in cases if c['reference']>1e-4]
    report=dict(scope='prefiltered kernel feasibility; no runtime publication',components=args.components,
        cases=len(cases),median_relative_error=float(np.median([c['relative_error'] for c in visible])),
        p95_relative_error=float(np.percentile([c['relative_error'] for c in visible],95)),
        maximum_relative_error=max(c['relative_error'] for c in visible),maximum_absolute_error=max(c['absolute_error'] for c in cases),
        objective=args.objective,kernel_weights=args.kernel_weights,closure=args.closure,
        samples=args.samples,iterations=args.iterations,
        optimizer='Adam fixed step; batch-global gradient clip; best per-node density checkpoint',
        mean_density_loss=float(np.mean(loss)),elapsed_seconds=time.monotonic()-started,
        nodes=[dict(**n,directions=d.tolist(),roughnesses=r.tolist(),weights=w.tolist(),density_loss=float(l)) for n,d,r,w,l in zip(nodes,D,R,W,loss)],results=cases)
    (args.report_dir/'cloth-environment-feasibility.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    print(json.dumps({k:v for k,v in report.items() if k not in ('nodes','results')},indent=2),flush=True)


if __name__=='__main__':main()
