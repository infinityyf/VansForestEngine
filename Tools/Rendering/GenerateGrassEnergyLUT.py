"""草薄叶 BSDF 的半球积分表。只在离线生成；运行时上传 128 KiB RGBA16F。

R: GGX/相关 Smith/Schlick(F0=.04) 的方向反照率。
G: 正面 (1-F) Lambert 积分。B/A: wrap×GGX 透射瓣的正/反入射半球积分。
X=cbrt((N.V-.0001)/.9999), Y=(roughness-.045)/.955；端点落在 texel 中心。
"""
from pathlib import Path
import argparse
import json
import numpy as np

SIZE = 128
ROOT = Path(__file__).resolve().parents[2]
HEADER = ROOT / "Source/EngineCore/RenderCore/VegetationCore/GrassEnergyLUT.h"


def samples(count):
    bits = np.arange(count, dtype=np.uint32)
    inverse = np.zeros(count)
    for i in range(32):
        inverse += ((bits >> i) & 1) * 2.**(-i-1)
    return (np.arange(count)+.5)/count, inverse


def specular_energy(nov, roughness, count=8192):
    # Heitz 可见 GGX 法线采样，估计量 F*G2/G1(V)；避免光滑表面的尖峰漏采样。
    u,v = samples(count)
    vx = np.sqrt(1-nov*nov)
    alpha = roughness*roughness
    vh = np.array([alpha*vx,0,nov]); vh /= np.linalg.norm(vh)
    t1 = np.array([0.,1.,0.]); t2 = np.cross(vh,t1)
    p1=np.sqrt(u)*np.cos(2*np.pi*v); p2=np.sqrt(u)*np.sin(2*np.pi*v)
    s=.5*(1+vh[2]); p2=(1-s)*np.sqrt(1-p1*p1)+s*p2
    nh=p1[:,None]*t1+p2[:,None]*t2+np.sqrt(np.maximum(0,1-p1*p1-p2*p2))[:,None]*vh
    h=nh*np.array([alpha,alpha,1]); h/=np.linalg.norm(h,axis=1)[:,None]
    voh=np.maximum(h[:,0]*vx+h[:,2]*nov,0)
    nol=np.maximum(2*voh*h[:,2]-nov,0)
    sv=np.sqrt(nov*nov*(1-alpha*alpha)+alpha*alpha)
    sl=np.sqrt(nol*nol*(1-alpha*alpha)+alpha*alpha)
    ratio=nol*(nov+sv)/np.maximum(nol*sv+nov*sl,1e-15)
    return np.mean((.04+.96*(1-voh)**5)*ratio)


def diffuse_energy(nov,count=262144):
    u,v=samples(count); z=1-2*u
    x=np.sqrt(1-z*z)*np.cos(2*np.pi*v)
    vol=x*np.sqrt(1-nov*nov)+z*nov
    voh=np.sqrt(np.maximum((1+vol)*.5,0))
    reflection=4*np.mean(.96*(1-(1-voh)**5)*np.maximum(z,0))
    a=np.maximum(-vol,0)
    transmission=.96*np.clip((-z+.5)/2.25,0,1)*.36/(((a*.36-a)*a+1)**2)
    return np.array([reflection,4*np.mean(transmission*(z>=0)),4*np.mean(transmission*(z<0))])


def lookup(table,nov,roughness):
    x=np.cbrt(np.clip((nov-1e-4)/.9999,0,1))*(SIZE-1)
    y=np.clip((roughness-.045)/.955,0,1)*(SIZE-1)
    ix,iy=int(x),int(y); jx,jy=min(ix+1,SIZE-1),min(iy+1,SIZE-1)
    fx,fy=x-ix,y-iy
    return (table[iy,ix]*(1-fx)+table[iy,jx]*fx)*(1-fy)+(table[jy,ix]*(1-fx)+table[jy,jx]*fx)*fy


def main():
    parser=argparse.ArgumentParser(); parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args(); args.output.mkdir(parents=True,exist_ok=True)
    table=np.empty((SIZE,SIZE,4))
    for ix in range(SIZE):
        nov=1e-4+.9999*(ix/(SIZE-1))**3
        diffuse=diffuse_energy(nov)
        for iy in range(SIZE):
            table[iy,ix,0]=specular_energy(nov,.045+.955*iy/(SIZE-1))
            table[iy,ix,1:]=diffuse
        if ix%32==0: print(f'Grass BSDF integral columns: {ix}/{SIZE}',flush=True)
    table=table.astype(np.float16)
    HEADER.parent.mkdir(parents=True,exist_ok=True)
    bits=table.view(np.uint16).ravel()
    text=['// 由 Tools/Rendering/GenerateGrassEnergyLUT.py 生成；不要手工修改积分数据。',
          '#pragma once','#include <cstdint>','namespace VansGraphics::GrassEnergyLUT {',
          f'inline constexpr unsigned Size = {SIZE};',
          f'inline constexpr std::uint16_t Pixels[{len(bits)}] = {{']
    text += ['    '+','.join(str(int(v)) for v in bits[i:i+16])+',' for i in range(0,len(bits),16)]
    text += ['};','}']
    HEADER.write_text('\n'.join(text)+'\n',encoding='utf-8')
    np.save(args.output/'grass-energy-lut.npy',table)
    rng=np.random.default_rng(1709); errors=[]; furnace=[]
    for nov,rough in [(n,r) for n in [.0001,.001,.01,.05,.2,.5,1] for r in [.045,.1,.3,.5,.8,1]]+list(zip(rng.uniform(.0001,1,32),rng.uniform(.045,1,32))):
        exact=np.r_[specular_energy(nov,rough,65536),diffuse_energy(nov,524288)]
        energy=lookup(table.astype(float),nov,rough)
        errors.append(np.abs(energy-exact).tolist())
        for t in [0,81/255,.5,1]:
            total=(1-t)*energy[1]+t*(energy[2]+energy[3])
            scale=min(1,(1-energy[0])/max(total,1e-6))
            direct=exact[0]+scale*((1-t)*exact[1]+t*(exact[2]+exact[3]))
            ambient=energy[0]+scale*total
            furnace.append([direct,ambient])
    stats={'size':SIZE,'gpu_bytes':table.nbytes,'max_channel_absolute_error':np.max(errors,axis=0).tolist(),
           'max_direct_white_furnace':float(np.max(np.array(furnace)[:,0])),
           'max_ambient_white_furnace':float(np.max(np.array(furnace)[:,1])),
           'max_direct_ambient_absolute_difference':float(np.max(np.abs(np.array(furnace)[:,0]-np.array(furnace)[:,1])))}
    (args.output/'energy-validation.json').write_text(json.dumps(stats,indent=2),encoding='utf-8')
    print(json.dumps(stats,indent=2),flush=True)
    assert max(stats['max_channel_absolute_error'])<.003
    assert stats['max_direct_white_furnace']<1.003
    assert stats['max_ambient_white_furnace']<=1.000001


if __name__=='__main__': main()
