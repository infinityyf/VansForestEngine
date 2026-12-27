"""CPU reconstruction of Survival's Shoes mesh from the in-game bone trace.
Usage: python shoe_metrics.py <Blender io_scene_fbx directory> <test copy> <run> ...
Reads the original bind offsets. Does not require Blender or a model export.
"""
import io
import re
import sys
import types
from pathlib import Path

import numpy as np
import pandas as pd

NAMES = ('foot','ball','ankle_fwd','ankle_bck','calf_twist_01','calf_twist_02')


def skin(io_dir, root):
    module=types.ModuleType('fbxread')
    module.__path__=[str(io_dir)]
    sys.modules[module.__name__]=module
    from fbxread import parse_fbx
    tree,_=parse_fbx.parse(str(root/'Assets/Characters/Survival/Models/survival_character.fbx'))

    def one(e,kind):
        return next(c for c in e.elems if c.id==kind)
    def name(e):
        return e.props[1].split(b'\0')[0].decode()
    def sub(e,kind):
        return [obj[c.props[1]] for c in links if c.props[2]==e.props[0] and obj[c.props[1]].id==kind]

    obj={e.props[0]:e for e in one(tree,b'Objects').elems}
    links=one(tree,b'Connections').elems
    shoes=next(e for e in obj.values() if e.id==b'Model' and name(e)=='Shoes')
    g,=sub(shoes,b'Geometry')
    deform,=sub(g,b'Deformer')
    v=np.array(one(g,b'Vertices').props[0]).reshape(-1,3)
    bones=[base+'_'+side for side in ('l','r') for base in NAMES]
    w=np.zeros((len(v),len(bones)))
    local=np.zeros((len(v),len(bones),4))
    for c in sub(deform,b'Deformer'):
        if not any(x.id==b'Indexes' for x in c.elems): continue
        j=bones.index(name(c))
        w[one(c,b'Indexes').props[0],j]=one(c,b'Weights').props[0]
        offset=np.array(one(c,b'Transform').props[0]).reshape(4,4)
        local[:,j]=np.c_[v,np.ones(len(v))]@offset
    # Match VertexBoneData's four strongest influences and renormalization.
    np.put_along_axis(w,np.argsort(-w,axis=1,kind='stable')[:,4:],0,axis=1)
    assert (w.sum(1)>0).all()
    w/=w.sum(1,keepdims=True)
    assert not ((w[:,:6].sum(1)>0)&(w[:,6:].sum(1)>0)).any()
    return local*w[:,:,None]


def measure(path,bind):
    text=(path/'run.log').read_text(encoding='utf8',errors='replace')
    def trace(key):
        lines=re.findall(key+r',([^\n]+?),END',text)
        df=pd.read_csv(io.StringIO('\n'.join(lines)),header=None,index_col=0)
        assert df.index.equals(data.index)
        return df.values
    data=pd.read_csv(path/'soles.csv',index_col=0)[['stage','ground','floor','Lmin','Rmin']].copy()
    data.index.name='frame'
    basis=trace('SOLE')
    up=basis[:,:3]
    pose=trace('SHOE').reshape(len(data),12,7)
    q=pose[:,:,3:]
    q/=np.linalg.norm(q,axis=2,keepdims=True)
    # Rotate world up into each bone's local space and dot in homogeneous coordinates.
    u=up[:,None,:]/np.sum(up**2,axis=1)[:,None,None]
    t=2*np.cross(-q[:,:,:3],u)
    y=u+q[:,:,3:]*t+np.cross(-q[:,:,:3],t)
    m=np.concatenate([y,pose[:,:,1:2]],axis=2)
    ramp=data.stage.str.startswith('ramp').values
    if ramp.any():
        east=basis[:,3:6]
        u=east[:,None,:]/np.sum(east**2,axis=1)[:,None,None]
        t=2*np.cross(-q[:,:,:3],u)
        x=u+q[:,:,3:]*t+np.cross(-q[:,:,:3],t)
        mx=np.concatenate([x,pose[:,:,:1]],axis=2)
    for i,side in enumerate('LR'):
        part=slice(i*6,i*6+6)
        vertices=bind[:,part]
        vertices=vertices[vertices[:,:,3].sum(1)>0].reshape(-1,24)
        world=m[:,part].reshape(len(data),24)@vertices.T
        data[side+'shoe']=world.min(1)-data.floor
        data[side+'vertex']=world.argmin(1)
        if ramp.any():
            # Analytic upper surface of the four static boxes in run.py.
            wx=mx[ramp,part].reshape(-1,24)@vertices.T
            threshold=11.85+np.clip(wx-34,-3,0)*np.tan(np.radians(8))
            threshold[wx>=36]=12
            data.loc[ramp,side+'shoe']=(world[ramp]-threshold).min(axis=1)
    keep=['stage','ground','floor','Lmin','Rmin','Lshoe','Rshoe','Lvertex','Rvertex']
    data[keep].to_csv(path/'shoes.csv',float_format='%.7f')
    print(path,len(data),len(bind))


if __name__=='__main__':
    root=Path(sys.argv[2])
    bind=skin(sys.argv[1],root)
    for run in sys.argv[3:]:
        measure(root/run,bind)
