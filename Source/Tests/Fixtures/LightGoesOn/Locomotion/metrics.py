import pandas as pd,numpy as np,sys,re
from pathlib import Path
def v(word):return ' '.join(word+'_'+i for i in 'xyz')
fields=' '.join(['frame t dt stage st opening base a b blend sample phase fade weight fade_s oldlive inertial yaw intent moving air land rm gpre ground steps',v('before'),v('center'),'half bottom']+[v(j) for j in 'owner velocity motion root hip left right ballL ballR head cam forward'.split()]+['fov camid floor object graph']).split()
def read(case):
 path=Path(case)
 txt=(path/'run.log').read_text(encoding='utf8',errors='replace')
 rows=[s.split(',') for s in re.findall('LGOLOG,([^\n]+?),FIN',txt)]
 print(case,len(rows),len(fields),set(map(len,rows)))
 d=pd.DataFrame(rows,columns=fields)
 for j in d:
  if j not in 'stage opening base a b object graph'.split():d[j]=pd.to_numeric(d[j].replace('nan',np.nan))
 d['v']=np.hypot(d.velocity_x,d.velocity_z)
 d['gap']=d.bottom-d.floor
 d['vcalc']=np.hypot(d.center_x-d.before_x,d.center_z-d.before_z)/d.dt
 d['relhip']=d.hip_y-d.bottom
 d['relhead']=d.head_y-d.bottom
 d['dist']=np.hypot(d.center_x-d.cam_x,d.center_z-d.cam_z)
 d['ankle']=d[['left_y','right_y']].min(axis=1)
 d['toe']=d[['ballL_y','ballR_y']].min(axis=1)
 d['captureIndex']=d.frame
 d.to_csv(path/'data.csv',index=False,float_format='%.7f')
 return d
if __name__=='__main__':
 d=read(sys.argv[1])
 print(d.groupby(['stage','base'],sort=False).agg({'dt':['size','mean'],'v':['min','max'],'rm':'mean','ground':'mean','bottom':['min','max'],'hip_y':['min','max'],'cam_y':['min','max'],'toe':['min','max'],'center_x':'last','center_z':'last','object':'last'}).round(4).to_string())
 print(d[['frame','dt','st','base','weight','rm','ground','intent','v','gap','bottom','root_y','hip_y','ankle','toe','head_y','cam_y','dist']].iloc[::max(1,len(d)//26)].round(3).to_string(index=False))
