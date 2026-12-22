"""Independent environment reference and the engine's existing GGX filter kernel.

The four-tap candidate is a nonnegative mixture of prefiltered cubemap reads,
not a new convolution pass. Both the sky and probe filters have this normalized
N=V kernel (including their Lambert limit at roughness one).
"""
import numpy as np

from ClothLightingReference import unit, axes, evaluate, sample_ggx, lobe_pdf
from GenerateClothEnergyLUT import sequence


def kernel_normalization(roughness):
    s = np.asarray(roughness)**4
    delta = 1-s
    # The expression loses precision at the Lambert limit. This series is the
    # analytic integral, not a hand-tuned shading correction.
    return np.where(delta < .01,
        .25 + delta/6 + 11*delta**2/96 + 13*delta**3/160,
        (1-s+2*s*np.log(2*s/(1+s)))/np.maximum(delta*delta,1e-30))


def kernel_density(L, direction, roughness):
    t = np.maximum(np.asarray(L)@np.asarray(direction),0)
    s = roughness**4
    return t*s/(np.pi*np.maximum(((1-t)+s*(1+t))**2,1e-30)*kernel_normalization(roughness))


def kernel_directions(direction, roughness, samples):
    u,v = sequence(samples)
    s=roughness**4
    h=np.sqrt((1-u)/np.maximum(1+(s-1)*u,1e-30))
    z=2*h*h-1
    radius=np.sqrt(np.maximum(1-z*z,0))
    axis=unit(np.asarray(direction))
    helper=np.array([0.,0.,1.]) if abs(axis[2])<.999 else np.array([1.,0.,0.])
    T=unit(np.cross(helper,axis));B=np.cross(axis,T)
    L=radius[:,None]*(np.cos(2*np.pi*v)[:,None]*T+np.sin(2*np.pi*v)[:,None]*B)+z[:,None]*axis
    weight=np.maximum(z,0)
    return L,weight/np.sum(weight)


def environments():
    """Smooth lighting and small, bright sources; no fitted rectangle cases."""
    result=[dict(name='white',axis=[0,0,1],width=180,baseline=1,peak=0)]
    for degrees in (1,3,10,30,75):
        for axis in ([0,0,1],[1,0,.08],[-1,.3,.2],[.3,-1,.5],[0,0,-1]):
            result.append(dict(name=f'gaussian_{degrees}_{len(result)}',axis=unit(np.asarray(axis)).tolist(),
                width=degrees,baseline=.005,peak=20.))
    return result


def radiance(L, environment):
    dot=np.clip(np.asarray(L)@np.asarray(environment['axis']),-1,1)
    concentration=1/max(np.deg2rad(environment['width'])**2,1e-12)
    return environment['baseline']+environment['peak']*np.exp(concentration*(dot-1))


def prefiltered(environment, direction, roughness, samples=16384):
    L,w=kernel_directions(direction,roughness,samples)
    return float(np.sum(w*radiance(L,environment)))


def audit_kernel_positivity(nodes):
    """Probe fitted peaks and tails; signed cancellation must remain visible."""
    u,v=sequence(8192);z=2*u-1
    sphere=np.stack([np.sqrt(1-z*z)*np.cos(2*np.pi*v),np.sqrt(1-z*z)*np.sin(2*np.pi*v),z],axis=1)
    results=[]
    for node in nodes:
        L=np.concatenate([sphere]+[kernel_directions(d,r,2048)[0]
            for d,r in zip(node['directions'],node['roughnesses'])])
        density=sum(w*kernel_density(L,d,r)
            for d,r,w in zip(node['directions'],node['roughnesses'],node['weights']))
        results.append(dict(material=node['material'],nov=node['nov'],phi=node['phi'],lobe=node['lobe'],
            amplitude=node['amplitude'],minimum_density=float(np.min(density)),maximum_density=float(np.max(density)),
            l1_weights=float(sum(abs(w) for w in node['weights']))))
    return dict(scope='kernel positivity audit; no radiance clamp',cases=len(results),
        negative_nodes=sum(n['minimum_density'] < -1e-7 and n['amplitude']>1e-7 for n in results),
        minimum_density=min(n['minimum_density'] for n in results),
        maximum_l1_weights=max(n['l1_weights'] for n in results),results=results)


def integrate(V, material, table, environment, samples):
    """Four-proposal sphere MIS, including the independent HDR light proposal."""
    u,v=sequence(samples);azimuth=2*np.pi*v
    z=2*u-1;radius=np.sqrt(1-z*z)
    sphere=np.stack([radius*np.cos(azimuth),radius*np.sin(azimuth),z],axis=1)
    ax,ay=axes(material['roughness'],material['anisotropy'])
    ggx=sample_ggx(V,ax,ay,u,v)
    alpha=max(material['sheen_roughness']**2,1e-4)
    sh=u**(1/(2+1/alpha))
    H=np.stack([sh*np.cos(azimuth),sh*np.sin(azimuth),np.sqrt(1-sh*sh)],axis=1)
    charlie=2*np.sum(H*V,axis=1)[:,None]*H-V
    axis=np.asarray(environment['axis']);k=1/max(np.deg2rad(environment['width'])**2,1e-12)
    z=1+np.log1p(-u*(-np.expm1(-2*k)))/k
    radius=np.sqrt(np.maximum(1-z*z,0));helper=np.array([0.,0.,1.]) if abs(axis[2])<.999 else np.array([1.,0.,0.])
    T=unit(np.cross(helper,axis));B=np.cross(axis,T)
    light=radius[:,None]*(np.cos(azimuth)[:,None]*T+np.sin(azimuth)[:,None]*B)+z[:,None]*axis
    L=np.concatenate([sphere,ggx,charlie,light])
    pg=lobe_pdf('ggx',V,material['roughness'],material['anisotropy'],L)
    pc=lobe_pdf('charlie',V,material['sheen_roughness'],0,L)
    pl=k/(2*np.pi*(-np.expm1(-2*k)))*np.exp(k*(L@axis-1))
    pdf=(1/(4*np.pi)+pg+pc+pl)/4
    return np.mean(evaluate(V,L,table=table,**material)*radiance(L,environment)[:,None]/pdf[:,None],axis=0)
