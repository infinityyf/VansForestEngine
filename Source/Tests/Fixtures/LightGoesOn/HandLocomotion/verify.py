"""Usage: python -B verify.py <before folder> <after folder>. Requires numpy and pandas."""
from pathlib import Path
import sys
import numpy as np
from metrics import read


def validate(old, new):
    a, x, p = read(old)
    b, y, q = read(new)
    for folder, t in ((old,a), (new,b)):
        log = (folder/'run.log').read_text(encoding='utf8', errors='replace')
        assert 'completed=true' in next(s for s in log.splitlines() if '[WarehouseReload] ended' in s)
        assert 'LIGHT_GOES_ON_LOCOMOTION_CAPTURED' in log and 'validationErrors=0' in log
        assert t.index.is_unique and t.index.to_series().diff().dropna().eq(1).all()
        assert t.stage.iloc[-1]=='rest' and t.phase.iloc[-1]=='Holstered'
        assert t.ground.eq(1).all() and t.bottom.max()-t.bottom.min()<.001
        assert t.epoch.diff().eq(1).sum()==2 and t.epoch.max()==2
        assert t.phase.eq('Reloading').sum()>60
        assert np.isfinite(t.select_dtypes('number')).all().all()
    assert a.index.equals(b.index)
    for key in ('stage','n','phase','action','epoch','variant','base','ground','busy','aim'):
        assert a[key].equals(b[key]),key
    for key in ('bottom','vx','vy','vz','rx','ry','rz'):
        assert (a[key]-b[key]).abs().max()<.001,key
    for bone in ('hand_r','hand_l','weapon_r','pelvis','ball_l','ball_r'):
        assert np.max(np.linalg.norm(x[bone]-y[bone],axis=1))<.00002,bone
    empty = b.stage.isin(['idle','jog','stop','rest'])
    reload = b.phase.eq('Reloading')
    assert (b.loc[empty|reload,['left','right']]==0).all().all()
    for finger in ('index_l','index_r','middle_l','middle_r'):
        assert (a.loc[empty,finger]-b.loc[empty,finger]).abs().max()<.15
    # Compare identical local phases of the unarmed jog and support-arm swing.
    free = b[b.stage.eq('jog') & b.n.ge(11)]
    gun = b[b.stage.eq('run') & b.n.ge(11) & b.n.le(free.n.max())]
    assert gun.left.eq(0).all() and gun.right.eq(1).all()
    assert gun.index_l.max()-gun.index_l.min()>12
    assert gun.index_r.max()-gun.index_r.min()<.15
    assert np.max(np.abs(gun.index_l.values-free.index_l.values))<.2
    assert b[b.stage.eq('brake')].iloc[-1].left==1
    assert (b.loc[b.phase.eq('Aiming'),['left','right']]==1).all().all()
    assert b.loc[reload,'index_l'].max()-b.loc[reload,'index_l'].min()>30
    for stage in ('fire','second'):
        f=b[b.stage.eq(stage)].index[0]
        assert b.loc[f,'phase']=='Firing' and b.loc[f,'index_r']>b.loc[f-1,'index_r']+4
        assert abs(b.loc[f+10,'index_r']-b.loc[f-1,'index_r'])<1
    # Trigger joint pivot from pistol FBX, in centimetres. A landmark, not a collision test.
    pivot=np.array([-5.588829,0,3.487112])
    armed=b.phase.isin(['Aiming','Firing','Reloading'])
    dist=lambda m:np.linalg.norm(m['index_03_r'][armed]-pivot,axis=1)
    assert np.median(dist(q))<np.median(dist(p))*.55
    assert np.median(q['thumb_03_r'][armed,1])<-1.
    print('PASS',len(b),'frames. Median right distal index to trigger pivot (cm)',
          round(float(np.median(dist(p))),3),round(float(np.median(dist(q))),3))


if __name__=='__main__':
    validate(Path(sys.argv[1]),Path(sys.argv[2]))
