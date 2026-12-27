"""Compare the same stance intervals. Use foot_metrics.py to create soles.csv on both sides."""
import numpy as np
import pandas as pd
from pathlib import Path
import sys


def measure(old,new):
    a=pd.read_csv(Path(old)/'soles.csv',index_col=0)
    b=pd.read_csv(Path(new)/'soles.csv',index_col=0)
    a=a[a.stage!='finished']
    b=b.loc[a.index]
    for k in ('stage','base','ground'):
        assert a[k].equals(b[k]),k
    for k in ('v','yaw','phase','bottom','hip_y','hip_z','hip_x','cam_x','cam_y','cam_z'):
        assert np.max(abs(a[k]-b[k]))<.0001,k
    result=[]
    for side,ankle in [('L','left'),('R','right')]:
        # Select a low, slow ankle using only the unmodified take. Never infer
        # support from the corrected result. Exclude turns, resets and duplicates.
        speed=np.hypot(a[ankle+'_x'].diff(),a[ankle+'_z'].diff())/a.dt
        valid=(a[ankle+'_y']-a.floor<.07)&(speed<.57*a.v+.22)&(a.v>.4)&a.stage.isin(['jog','alt','shift'])
        for _,group in a[valid].groupby((~valid).cumsum()):
            if group.dt.sum()<.099:continue
            yaw=np.radians(group.yaw.iloc[0])
            row=dict(stage=group.stage.iloc[0],side=side,start=group.index[0],end=group.index[-1])
            for label,df in [('old',group),('new',b.loc[group.index])]:
                for key,prefix in [('ankle',ankle+'_'),('ball',side+'ball'),('heel',side+'heel')]:
                    x=df[prefix+'x'].values*100
                    z=df[prefix+'z'].values*100
                    row[label+'_'+key+'_side']=np.ptp(x*np.cos(yaw)-z*np.sin(yaw))
                    row[label+'_'+key+'_forward']=np.ptp(x*np.sin(yaw)+z*np.cos(yaw))
                row[label+'_min']=df[side+'min'].min()*100
            result.append(row)
    table=pd.DataFrame(result)
    table.to_csv(Path(new)/'drift.csv',float_format='%.4f',index=False)
    return table


def check_shoes(path):
    shoes=pd.read_csv(Path(path)/'shoes.csv',index_col=0)
    # Ground comparisons use the street plane, or the individual test-box
    # surfaces in shoe_metrics.py. Never use the centre ray as a slope plane.
    keep=shoes.ground.eq(1)&~shoes.stage.str.match('re[0-9]|reset|boot|settle|finished')
    low=shoes.loc[keep,['Lshoe','Rshoe']]
    assert len(low)>0 and np.isfinite(low).all().all()
    depth=low.min(axis=1)
    print(path,len(low),'grounded frames, minimum shoe clearance (mm)',round(depth.min()*1000,2))
    assert depth.min()>=-.001,depth.nsmallest(5)


if __name__=='__main__':
    t=measure(sys.argv[1],sys.argv[2])
    print(t[['stage','side','start','end','old_ball_side','new_ball_side','old_ball_forward','new_ball_forward','old_min','new_min']].round(2).to_string(index=False))
    print(t.iloc[:,4:].median().round(3))
    assert len(t)>=15 and {'jog','alt','shift'}==set(t.stage)
    for point in ('ankle','ball','heel'):
        for axis in ('side','forward'):
            key=point+'_'+axis
            assert t['new_'+key].mean()<.5*t['old_'+key].mean(),key
    for path in sys.argv[2:]:
        if (Path(path)/'shoes.csv').is_file():check_shoes(path)
