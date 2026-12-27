"""CPU-only tests for the PT continuation light sampler. Uses CpuDispatch.py.
Inputs use opaque untextured emitters and constant sky, without ray tracing.
"""
import json
import struct
import subprocess
from pathlib import Path

import numpy as np

from CpuDispatch import dispatch, engine, here, sdk

shaders = engine / 'EngineAssets/Shaders/PathTracing'


def function(source, signature):
    start = source.index(signature)
    depth = 0
    for i in range(source.index('{', start), len(source)):
        depth += (source[i] == '{') - (source[i] == '}')
        if depth == 0:
            return source[start:i+1]
    raise ValueError(signature)


def compile_sampler(directory, output):
    scene = (directory / 'PathTracingScene.hlsli').read_text('utf8')
    ref = (directory / 'Reference.comp.hlsl').read_text('utf8')
    head = r'''
#define PT_WITH_REGIR
#define PT_VISIBLE_VOLUME
#define PT_FRONT_RR
#define PT_SHARED_CALL
#include "PathTracingData.h"
#include "PathTracingBSDF.hlsli"
struct Config {uint4 extent, path, sampling; float4 radiance;};
[[vk::push_constant]] ConstantBuffer<Config> frame;
[[vk::binding(0,0)]] StructuredBuffer<PTLightGPU> lights;
[[vk::binding(1,0)]] StructuredBuffer<float> lightCdf;
[[vk::binding(2,0)]] StructuredBuffer<float4> lightVolumes;
[[vk::binding(3,0)]] StructuredBuffer<float4> points;
[[vk::binding(4,0)]] RWStructuredBuffer<float4> output;
[[vk::binding(5,0)]] StructuredBuffer<uint> emitters;
[[vk::binding(6,0)]] StructuredBuffer<PTInstanceGPU> instances;
float3 PTSky(float3 d){return frame.radiance.x;}
float3 PTEmission(uint i,float2 uv){return frame.radiance.y;}
bool PTAlpha(uint i,uint k,float2 bary,inout uint rng){return true;}
float3 SampleLightCookie(int id,float3 position,float mip){return 1;}
float3 SampleIESProfile(int id,float3 direction,float3 axis){return 1;}
float3 PTRectEmission(PTLightGPU light,float2 uv,float mip){return 1;}
// The emitter table always includes the cached geometry.
uint3 PTWorldTriangle(uint a,uint b,out float3 x,out float3 y,out float3 z){x=y=z=0;return 0;}
float4 PTAttribute(uint m,uint i,uint a){return 0;}
struct PTFiber { float energy; };
float3 PTEvaluateFiber(PTFiber f,float3 d,out float pdf){pdf=0;return 0;}
'''
    blocks = [
        head, function(scene, 'float3 PTSkyDirection('), function(scene, 'float3 PTOffset('),
        ref[ref.index('static const float PTUniformMix'):ref.index('float PTEmitterPdf(')],
        ref[ref.index('struct PTLightSample'):ref.index('PTLightSample PTSampleLight(')],
        # The compact branch must not call the generic fallback.
        'PTLightSample PTSampleLight(float3 x,inout uint rng){return (PTLightSample)0;}',
        ref[ref.index('bool PTCompactLightSet()'):ref.index('#ifdef PT_WITH_REPLAY',ref.index('bool PTCompactLightSet()'))],
    ]
    blocks.append(r'''
[numthreads(64,1,1)]
void main(uint3 tid:SV_DispatchThreadID) {
    uint k=tid.x, mode=frame.sampling.x;
    if(k>=frame.extent.x)return;
    uint p=k/frame.extent.y;
    float3 position=points[p].xyz;
    uint rng=k*747796405u+frame.sampling.y*2891336453u+0x9e3779b9u;
    PTRandomBits(rng);
    if(mode<=1){
        PTLightSample l=PTResolveLight(0,position,rng,~0u,mode==1);
        float density=l.pdf/PTLightMass(0);
        output[k]=float4(l.direction,density>0?rcp(density):0);
        return;
    }
    PTMaterial material=(PTMaterial)0;
    material.baseColor=1;
    material.roughness=.8;
    material.specular=0;
    float3 face=float3(0,0,1);
    bool diffuse=mode!=3;
    PTLightSample l=PTSampleSurfaceLight(position,face,face,float3(1,0,0),float3(0,1,0),
        material,face,diffuse,false,(PTFiber)0,rng);
    float3 result=0;
    if(l.pdf>0 && l.direction.z>0){
        float bsdfPdf=l.direction.z/PT_PI;
        float3 response;
        if(diffuse)response=PTDiffuse(material,face,l.direction);
        else response=PTEvaluateBSDF(material,face,l.direction,bsdfPdf);
        float mis=l.competesWithBSDF?PTMIS(l.pdf,bsdfPdf):1;
        float mask=mode==4 && l.direction.x>0?0:1;
        result=mask*l.value*response*(mis/l.pdf);
    }
    output[k]=float4(result,l.pdf>0?1:0);
}
''')
    code = output.with_suffix('.comp.hlsl')
    code.write_text('\n'.join(blocks),encoding='utf8')
    subprocess.run([sdk/'dxc.exe','-spirv','-fspv-target-env=vulkan1.2','-fvk-use-dx-layout',
                    '-enable-16bit-types','-HV','2021','-O3','-T','cs_6_6','-E','main','-I',directory,
                    code,'-Fo',output],check=True)
    subprocess.run([sdk/'spirv-val.exe','--target-env','vulkan1.2',output],check=True)
    reflect = json.loads(subprocess.check_output([sdk/'spirv-cross.exe',output,'--reflect']))
    assert all(b['set']==0 and 0<=b['binding']<7 for b in reflect['ssbos'])
    return output


def rectangle(x_size, y_size):
    light = np.zeros((6,4),np.float32)
    light[0,3] = 3
    light[1] = [1,1,1,1000]
    light[2] = [0,0,-1,0]
    light[3] = [1,0,0,x_size]
    light[4] = [0,1,0,y_size]
    return light


def evaluate(module, points, repeats, lights, powers, sky, emitter, mode, seed=0, mask=None):
    analytic = len(lights)
    assert 1 <= analytic <= 32
    power = np.asarray(powers,dtype=np.float32)
    cdf = np.cumsum(power,dtype=np.float32)
    sky_first = len(cdf)-2048
    emit_count = sky_first-analytic
    assert emit_count >= 0 and np.all(power >= 0)
    ids = np.zeros(max(1,emit_count),np.uint32)
    instance = np.zeros((1,36),np.uint32)
    instance[0,19] = 1
    vol = np.zeros((sky_first+4*emit_count+(256 if mask is not None else 0),4),np.float32)
    if emit_count:
        # Partition one right triangle facing -Z into a fan of equal areas.
        # The emitting surface stays fixed when testing different CDF sizes.
        edges = np.linspace(-.5,.5,emit_count+1,dtype=np.float32)
        fan = vol[sky_first:sky_first+4*emit_count].reshape(emit_count,4,4)
        fan[:,0,:3] = [-.5,-.5,0]
        fan[:,1,0],fan[:,1,1] = edges[:-1],-edges[:-1]
        fan[:,2,0],fan[:,2,1] = edges[1:],-edges[1:]
    if mask is not None:
        vol[-256:].view(np.uint32)[:] = mask
    xyz = np.zeros((len(points),4),np.float32)
    xyz[:,:3] = points
    n = repeats*len(points)
    assert (n+63)//64<=65535
    pc = struct.pack('<12I4f',n,repeats,1,analytic,2,1,len(cdf),sky_first,mode,seed,0,0,sky,emitter,0,0)
    dest = np.full((n+13,4),-11.0,np.float32)
    arrays = [np.asarray(lights,np.float32),cdf,vol,xyz,dest,ids,instance]
    out = dispatch(module,((n+63)//64,1,1),pc,[(0,i,False,a) for i,a in enumerate(arrays)])
    for i in [0,1,2,3,5,6]:
        assert arrays[i].tobytes()==out[i].tobytes()
    assert np.all(out[4][n:]==-11) and np.isfinite(out[4]).all()
    return out[4][:n].reshape(len(points),repeats,4)


def directional(value):
    light = np.zeros((6,4),np.float32)
    light[1] = [value,value,value,1000]
    light[2,2] = 1
    return light


def diffuse_reference(lights, powers, sky, emitter, mask=None, shadow=False):
    """Independent integral of the light-side MIS term at (0,0,-1).
    Assumes axial directional lights, uniform sky power, 0 or 1 triangle,
    a unit diffuse reflector and optionally a black occluder for x>0.
    """
    count = len(lights)
    first = len(powers)-2048
    assert first in (count,count+1) and all(l[0,3]==0 for l in lights)
    assert np.all(powers[first:]==powers[first])
    total = sum(powers)
    def mass(power, is_sky):
        uniform = 1/(first+1)/(2048 if is_sky else 1)
        return .5*((31*power/total+uniform)/32 if total else uniform)
    def integrand(cosine, pdf):
        diffuse = cosine/np.pi
        return diffuse*(1-(1-cosine)**5)*pdf**2/(pdf**2+diffuse**2)
    a,w = np.polynomial.legendre.leggauss(96)
    a,w = (a+1)*.5,w*.5
    value = sum(float(l[1,0]) for i,l in enumerate(lights) if mask is None or (mask>>i)&1)/np.pi
    density = mass(powers[first],True)*2048/(4*np.pi)
    value += sky*(np.pi if shadow else 2*np.pi)*np.dot(w,integrand(a,density))
    if first>count:
        width = .5 if shadow else 1.
        x = a[:,None]*width-.5
        y = a[None,:]*(.5-x)-.5
        cosine = 1/np.sqrt(1+x*x+y*y)
        sphere = cosine**3
        pdf = 2*mass(powers[count],False)/sphere
        value += emitter*np.sum(np.outer(w,w)*width*(.5-x)*sphere*integrand(cosine,pdf))
    return float(value)


def cases():
    # name, analytic count, brightness per directional, CDF powers
    # (per analytic, triangle or None, total sky), sky and emitter radiance, active mask, shadow
    for name,n,L,p,sky,emitter,mask,shadow in [
        ('sky',1,0,(0,None,1),1,0,None,False),
        ('triangle',1,0,(0,1,0),0,1,None,False),
        ('both',1,0,(0,1,1),3,1,0,False),
        ('mixed',4,.1,(1,8,4),3,1,5,False),
        ('occluded',4,.1,(1,8,4),3,1,5,True),
        ('zeroPower',1,0,(0,0,0),2,1,None,False),
        ('sparse',22,.01,(1,1,2),1,1,0x200045,False),
        ('lastBit',32,.3,(0,1,1),2,1,0x80000000,True),
    ]:
        lights = [directional(L) for _ in range(n)]
        power = np.array([p[0]]*n+([] if p[1] is None else [p[1]])+[p[2]/2048]*2048,dtype=float)
        yield name,lights,power,sky,emitter,mask,shadow


def measure(module, case, n, seed):
    name,lights,power,sky,emitter,mask,shadow = case
    target = diffuse_reference(lights,power,sky,emitter,mask,shadow)
    vals = evaluate(module,[[0,0,-1]],n,lights,power,sky,emitter,4 if shadow else 2,seed,mask)[0]
    assert np.all(vals[:,:3]>=0) and np.array_equal(vals[:,0],vals[:,2])
    samples = vals[:,0].astype(float)
    mu,sigma = samples.mean(),samples.std()
    stderr = sigma/np.sqrt(n)
    assert abs(mu-target) < 6*stderr+1e-6,(name,mu,target,stderr)
    return dict(name=name,count=n,mean=mu,reference=target,std=sigma,stderr=stderr,
                missing=float(np.mean(vals[:,3]==0)),p999=np.quantile(samples,.999),max=samples.max())


def test_strips(module):
    # Closed-form solid angle. Swap axes and mirror the receiver.
    points = np.array([[.1,0,-.05],[.8,.1,-.2],[1.1,.2,-.25],[.84,0,-.02],
                       [0,0,-1],[.3,-.1,-4]],dtype=np.float32)
    x,y,z = -points.astype(float).T
    def corner(u,v):
        return np.arctan2(u*v,z*np.sqrt(z*z+u*u+v*v))
    omega = corner(x+.8,y+.075)-corner(x+.8,y-.075)-corner(x-.8,y+.075)+corner(x-.8,y-.075)
    for turn in (False,True):
        pts = points[:,[1,0,2]] if turn else points
        sizes = [.075,.8] if turn else [.8,.075]
        a = evaluate(module,pts,8192,[rectangle(*sizes)],np.ones(2049),0,0,1,31)
        endpoints = pts[:,None,:2]-pts[:,None,2:3]*a[:,:,:2]/a[:,:,2:3]
        assert np.all(np.abs(endpoints)<=np.array(sizes)+2e-5)
        w = a[:,:,3]/omega[:,None]
        assert np.all(w>0) and np.max(np.abs(w.mean(1)-1))<.012
        assert w[0].std()<.01 and w.max()<2
        flat = evaluate(module,pts[-1:],8192,[rectangle(*sizes)],np.ones(2049),0,0,0,31)
        volume = evaluate(module,pts[-1:],8192,[rectangle(*sizes)],np.ones(2049),0,0,1,31)
        assert np.array_equal(flat,volume)


if __name__ == '__main__':
    from tempfile import TemporaryDirectory
    with TemporaryDirectory(dir=here,prefix='surface_sampler_') as tmp:
        module = compile_sampler(shaders,Path(tmp)/'sampler.spv')
        test_strips(module)
        for case in cases():
            row = measure(module,case,131072,217)
            print(row['name'],row['mean'],row['reference'],row['std'])
            if row['name']=='triangle':
                assert row['missing']<.002 and row['std']<.04
        print('PASS CPU surface sampler')
