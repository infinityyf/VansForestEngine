"""Measure the actual rig's four sole samples in world space (metres)."""
import io
import json
import re
from pathlib import Path

import numpy as np
import pandas as pd


def unit(v):
    return v / np.linalg.norm(v,axis=1,keepdims=True)


def project(folder):
    path=Path(folder)
    rig=json.loads((path.parent/'Assets/AnimationSources/Leon/Survival_Leon_Target.vanimrig').read_bytes())
    text=(path/'run.log').read_text(encoding='utf8',errors='replace')
    data=pd.read_csv(path/'data.csv').set_index('frame')
    lines=re.findall(r'SOLE,([^\n]+?),END',text)
    raw=pd.read_csv(io.StringIO('\n'.join(lines)),header=None,index_col=0)
    assert raw.index.equals(data.index[data.stage!='boot'])
    rows=data.loc[raw.index].copy()
    up=unit(raw.iloc[:,:3].values)
    east=unit(raw.iloc[:,3:6].values)
    transform=np.stack([east,up,np.cross(east,up)],axis=1)
    scale=1/np.linalg.norm(raw.iloc[:,:3].values,axis=1,keepdims=True)
    for name,key,start in [('left','L',6),('right','R',19)]:
        contact=next(c for c in rig['contacts'] if c['footBone']=='foot_'+key.lower())
        foot=rows[[name+'_'+j for j in 'xyz']].values
        q=unit(raw.iloc[:,start:start+4].values)
        p=raw.iloc[:,start+4:start+7].values
        root=rows[['owner_'+j for j in 'xyz']].values
        assert np.max(np.abs(root+scale*np.einsum('nij,nj->ni',transform,p)-foot))<.00005
        def point(local):
            step=2*np.cross(q[:,:3],local)
            v=local+q[:,3:]*step+np.cross(q[:,:3],step)
            return foot+scale*np.einsum('nij,nj->ni',transform,v)
        samples=np.stack([point(np.array(s['position'])) for s in contact['soleSamplesLocal']])
        rows[key+'min']=samples[:,:,1].min(axis=0)-rows.floor
        rows[key+'max']=samples[:,:,1].max(axis=0)-rows.floor
        for pivot in ('ball','heel'):
            pivotpoint=point(np.array(contact['pivotsLocal'][pivot]))
            for i,ax in enumerate('xyz'):rows[key+pivot+ax]=pivotpoint[:,i]
        for j,bone in enumerate(('calf','thigh')):
            for i,ax in enumerate('xyz'):rows[key+bone+ax]=raw.iloc[:,start+7+j*3+i].values
    rows.index.name='frame'
    rows.to_csv(path/'soles.csv',float_format='%.7f')
    return rows


if __name__=='__main__':
    import sys
    for case in sys.argv[1:]:
        print(case, len(project(case)))
