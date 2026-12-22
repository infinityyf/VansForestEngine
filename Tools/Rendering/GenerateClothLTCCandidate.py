"""Generate an offline, continuous-parameter Cloth area-light LUT candidate.

GGX includes the engine's fixed F0=0.04 and correlated visibility. Its grid is
(perceptual roughness, anisotropy, cuberoot NoV, view azimuth). Charlie uses
(sheen roughness, cuberoot NoV) and the same reciprocal normalization LUT as
the shader. No material/preset identity is stored. This tool does not publish
engine resources: interpolation and complete-closure validation must pass first.
"""
import argparse
import itertools
import json
import time
from pathlib import Path

import numpy as np
from PIL import Image

from ClothLightingReference import ROOT, axes, evaluate, sample_ggx, unit, lobe_pdf
from GenerateClothEnergyLUT import distribution, sequence
from ClothLTCFitting import fit_ltc
from ClothLTCMath import encode_frames, decode_frames, reflection_frame, interpolate_author_table


def samples_and_pdf(kind, V, roughness, anisotropy, count):
    u, v = sequence(count)
    phi = 2*np.pi*v
    uniform = np.stack([np.sqrt(1-u*u)*np.cos(phi), np.sqrt(1-u*u)*np.sin(phi), u], axis=1)
    if kind == 'ggx':
        ax, ay = axes(roughness, anisotropy)
        importance = sample_ggx(V, ax, ay, u, v)
    else:
        alpha = max(roughness*roughness, 1e-4)
        sh = u**(1/(2+1/alpha))
        H = np.stack([sh*np.cos(phi), sh*np.sin(phi), np.sqrt(np.maximum(1-sh*sh, 0))], axis=1)
        importance = 2*np.sum(H*V, axis=1)[:, None]*H-V
    L = np.concatenate([importance, uniform])
    p=lobe_pdf(kind,V,roughness,anisotropy,L)
    return L, .5*(p+np.where(L[:, 2] > 0, 1/(2*np.pi), 0))


def canonicalize(matrices, weights, kind):
    """Charlie 的镜像双峰按轴向排序，GGX 按展宽排序。

    排序只交换混合分量身份，保持每个节点的分布完全等价。
    """
    result = np.asarray(matrices)
    spread = np.sum(result[:, :, :2]**2, axis=(1,2))/np.maximum(np.sum(result[:, :, 2]**2, axis=1), 1e-20)
    key = result[:,1,2]/np.linalg.norm(result[:,:,2],axis=1) if kind=='charlie' else spread
    order = np.argsort(key, kind='stable')
    result,weights=result[order],weights[order]
    if kind=='charlie':
        # Charlie 与纤维轴无关，在视向平面两侧必须严格对称。
        mirror=np.diag([1.,-1.,1.])
        pair=np.stack([result[0],mirror@result[1]@mirror])
        shared=decode_frames(np.mean(encode_frames(pair),axis=0))
        return np.stack([shared,mirror@shared@mirror]),np.array([.5,.5])
    return result,weights


def ggx_start(seed, V, roughness, anisotropy, phi, L, target, q):
    """反射映射的一阶导数给窄峰提供准确定向的初值。

    与公开表初值按同一半球 L1 目标择优，选择不依赖任何矩形灯样例。
    """
    ax,ay = axes(roughness,anisotropy)
    c,s = np.cos(phi),np.sin(phi)
    jacobian = reflection_frame(V[2],phi)@np.array(
        [[2*ax*c,2*ay*s,0],[-2*V[2]*ax*s,2*V[2]*ay*c,0],[0,0,1]])
    candidates = [jacobian,interpolate_author_table(seed,V,min(ax,1),min(ay,1))]
    losses=[]
    for M in candidates:
        density=np.zeros(len(L))
        for scale in (np.exp(-.4),np.exp(.4)):
            matrix=M@np.diag([scale,scale,1])
            transformed=L@np.linalg.inv(matrix).T
            mass=.5*(1+matrix[2,2]/np.linalg.norm(matrix[2]))
            density+=.5*np.maximum(transformed[:,2],0)/(np.pi*abs(np.linalg.det(matrix))*
                np.maximum(np.sum(transformed*transformed,axis=1)**2,1e-30)*max(mass,1e-6))
        losses.append(np.mean(abs(np.where(L[:,2]>0,density,0)-target)/np.maximum(q,1e-20)))
    return candidates[int(np.argmin(losses))]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output-dir', type=Path, required=True)
    parser.add_argument('--roughness-nodes', type=int, default=12)
    parser.add_argument('--view-nodes', type=int, default=24)
    parser.add_argument('--anisotropy-nodes', type=int, default=6)
    parser.add_argument('--azimuth-nodes', type=int, default=6)
    parser.add_argument('--samples', type=int, default=1024)
    parser.add_argument('--amplitude-samples', type=int, default=4096)
    parser.add_argument('--iterations', type=int, default=400)
    parser.add_argument('--batch-size', type=int, default=128)
    parser.add_argument('--device', default='cuda')
    parser.add_argument('--lobe',choices=('all','ggx','charlie'),default='all',help='Regenerate one lobe while retaining matching axes')
    args = parser.parse_args()
    if min(args.roughness_nodes,args.view_nodes,args.anisotropy_nodes,args.azimuth_nodes) < 2:
        parser.error('Every interpolation dimension needs at least two nodes')
    args.output_dir.mkdir(parents=True, exist_ok=True)
    table = np.asarray(Image.open(ROOT/'EngineAssets/Textures/ClothBRDFLUT.png').convert('RGB'), dtype=float)/255
    seed = np.load(Path(__file__).parent/'ReferenceData/AnisotropicLTC/alpha_lambda_theta_phi.npy', allow_pickle=False)
    r_axis = np.linspace(.045,1,args.roughness_nodes)
    a_axis = np.linspace(0,.95,args.anisotropy_nodes)
    n_axis = .0001+.9999*np.linspace(0,1,args.view_nodes)**3
    p_axis = np.linspace(0,np.pi/2,args.azimuth_nodes)
    grids = {}
    generation={}
    if args.lobe!='all':
        generation=json.loads((args.output_dir/'cloth-ltc-grid-generation.json').read_text())['generation_by_lobe']
        with np.load(args.output_dir/'cloth-ltc-grid-candidate.npz',allow_pickle=False) as previous:
            for name,axis in [('roughness',r_axis),('anisotropy',a_axis),('nov',n_axis),('azimuth',p_axis)]:
                if not np.array_equal(previous[name],axis): raise ValueError('Partial generation requires identical axes')
            grids={k:previous[k] for k in previous.files if k not in ('roughness','anisotropy','nov','azimuth')}
    started = time.monotonic()
    for kind, shape in [('ggx',(len(r_axis),len(a_axis),len(n_axis),len(p_axis))),
                        ('charlie',(len(r_axis),len(n_axis)))]:
        if args.lobe!='all' and kind!=args.lobe: continue
        indices = list(itertools.product(*(range(n) for n in shape)))
        frame_grid = np.zeros(shape+(2,9), dtype=np.float32)
        weight_grid = np.zeros(shape+(2,), dtype=np.float32)
        amplitude_grid = np.zeros(shape, dtype=np.float32)
        for offset in range(0,len(indices),args.batch_size):
            batch = indices[offset:offset+args.batch_size]
            starts, directions, targets, pdfs, amplitudes = [], [], [], [], []
            for index in batch:
                if kind == 'ggx':
                    roughness, aniso, nv, phi = r_axis[index[0]],a_axis[index[1]],n_axis[index[2]],p_axis[index[3]]
                    parameters = (roughness,aniso,.6,0,1,0)
                    column = 1
                else:
                    roughness, nv = r_axis[index[0]],n_axis[index[1]]
                    aniso, phi = 0,0
                    parameters = (.5,0,roughness,1,0,0)
                    column = 2
                V = np.array([np.sqrt(1-nv*nv)*np.cos(phi),np.sqrt(1-nv*nv)*np.sin(phi),nv])
                L, q = samples_and_pdf(kind,V,roughness,aniso,args.samples)
                high_L, high_q = samples_and_pdf(kind,V,roughness,aniso,args.amplitude_samples)
                amplitude = float(np.mean(evaluate(V,high_L,*parameters,table)[:,column]/np.maximum(high_q,1e-30)))
                if amplitude > 1+1e-3 or not np.isfinite(amplitude):
                    raise ValueError(f'Unbounded/nonfinite directional albedo at {kind} {index}: {amplitude}')
                amplitude = np.clip(amplitude,0,1)
                target = evaluate(V,L,*parameters,table)[:,column]/max(amplitude,1e-30)
                if amplitude < 1e-7:
                    # The shape of a negligible lobe does not need an unstable
                    # division. Keep its measured amplitude, fit a neutral shape.
                    target = np.maximum(L[:,2],0)/np.pi
                    M = np.eye(3)
                elif kind == 'ggx':
                    M = ggx_start(seed,V,roughness,aniso,phi,L,target,q)
                else:
                    M = np.diag([2.,2.,1.]); M[0,2] = .75*np.sqrt(1-nv*nv)/max(nv,.25)
                starts.append(M/np.linalg.norm(M));directions.append(L);targets.append(target)
                pdfs.append(q);amplitudes.append(amplitude)
            matrices,weights,loss = fit_ltc(starts,directions,targets,pdfs,2,args.iterations,args.device,verbose=False)
            for index,M,w,amp in zip(batch,matrices,weights,amplitudes):
                M,w = canonicalize(M,w,kind)
                if kind == 'ggx':
                    M = reflection_frame(n_axis[index[2]],p_axis[index[3]]).T[None]@M
                frame_grid[index],weight_grid[index],amplitude_grid[index] = encode_frames(M),w,amp
            print(json.dumps(dict(lobe=kind,nodes=min(offset+len(batch),len(indices)),total=len(indices),
                                  mean_l1=loss,elapsed_seconds=round(time.monotonic()-started,2))),flush=True)
        grids[kind+'_frames']=frame_grid;grids[kind+'_weights']=weight_grid;grids[kind+'_amplitudes']=amplitude_grid
        generation[kind]=dict(samples=args.samples,amplitude_samples=args.amplitude_samples,iterations=args.iterations,
            batch_size=args.batch_size,device=args.device,objective='L1')
    np.savez(args.output_dir/'cloth-ltc-grid-candidate.npz',roughness=r_axis,anisotropy=a_axis,nov=n_axis,azimuth=p_axis,**grids)
    settings={k:v for k,v in vars(args).items() if k not in ('samples','amplitude_samples','iterations','batch_size','device','lobe')}
    settings['output_dir']=str(args.output_dir);settings['generation_by_lobe']=generation
    settings.update(status='offline candidate; not published to runtime',
                    component_order='GGX relative spread; Charlie exact mirrored equal-weight pair',
                    density_objective='hemisphere L1',
                    representation='log Cholesky covariance and unit support axis; GGX in reflection frame',
                    ggx='correlated anisotropic GGX, F0=.04, no sheen attenuation in shape',
                    charlie='engine reciprocal normalized Charlie',
                    source_seed='AakashKT/LTC-Anisotropic aa4db7c54516bfd7a62a7773cd0964764c1e93c7 (MIT)',
                    elapsed_seconds=time.monotonic()-started)
    (args.output_dir/'cloth-ltc-grid-generation.json').write_text(json.dumps(settings,indent=2)+'\n',encoding='utf-8')


if __name__ == '__main__':
    main()
