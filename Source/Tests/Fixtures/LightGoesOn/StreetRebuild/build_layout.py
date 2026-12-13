"""Fixed, documented checks for the peripheral production layout."""
from pathlib import Path
import json
F=Path(__file__).parent
def height(side,x,z):
 flare=max(0,min(1,(x-17.6)/.4,(20.6-x)/.4))
 if flare and side=='near'and z>1.5:return -.14*flare*(z-1.5)/.9
 if flare and side=='far'and z<10.5:return -.14*flare*(10.5-z)/.9
 return 0
paving=[]
for side,z in [('near',1.7),('far',10.85)]:
 for x in range(-2,43,4):paving.append(dict(n=f'{side}_{x}',x=x,z=z,y=height(side,x,z)))
for side,z in [('near',2.3),('far',9.7)]:paving.append(dict(n=side+'_curb_ramp',x=19.1,z=z,y=height(side,19.1,z)))
for x,z,n in [(1.98,13.8,'yard_A_doorpath'),(17.04,13.8,'yard_B_doorpath'),(25.9,14.2,'tool_shop_forecourt'),(22.65,15.1,'residential_service_gap'),(29.15,15.1,'commercial_service_gap')]:paving.append(dict(n=n,x=x,z=z,y=0))
for x,z,n,ignore in [(8.7,15.3,'yard_A_side_bearing','YardA/Right/privacy'),(9.1,15.3,'yard_B_left_bearing','YardB/Left/privacy'),(22.1,16.2,'yard_B_right_bearing','YardB/Right/privacy'),(8.35,16.4,'yard_A_return_bearing','YardA/RightReturn/privacy'),(21.95,16.4,'yard_B_return_bearing','YardB/RightReturn/privacy')]:paving.append(dict(n=n,x=x,z=z,y=0,ignoreName='StreetRebuild/Boundary/'+ignore))
boundaries=[]
for side,x,yaw,limit,sign in [('west',-2.2,-90,-4,-1),('east',41.9,90,43.7,1)]:
 for z,y in [(1.2,.9),(4.1,.76),(7.9,.76),(11.4,.9)]:boundaries.append(dict(n=f'{side}_{z}',x=x,y=y,z=z,yaw=yaw,axis='x',limit=limit,sign=sign,tolerance=2.1))
for n,x,z,limit,tolerance in [('yard_A_back',3.5,12.1,14.7,2),('yard_B_back',17.04,12.1,14.7,2),('A_B_locked_gap',8.9,12.1,16.4,3.8),('B_tool_locked_gap',22.65,12.1,16,2),('tool_cafe_locked_gap',29.15,12.1,16.1,2)]:boundaries.append(dict(n=n,x=x,y=.9,z=z,yaw=0,axis='z',limit=limit,sign=1,tolerance=tolerance))
layout={'paving':paving,'boundaries':boundaries,'scope':'Peripheral street, sidewalks, exterior yards and closures. Never enter or trigger warehouse gameplay.'}
def lua(x):
 if isinstance(x,str):return json.dumps(x,ensure_ascii=False)
 if isinstance(x,(int,float)):return repr(x)
 if isinstance(x,list):return'{'+','.join(lua(v)for v in x)+'}'
 if isinstance(x,dict):return'{'+','.join('['+lua(k)+']='+lua(v)for k,v in x.items())+'}'
 raise TypeError(x)
(F/'native_layout.lua').write_text('return '+lua(layout)+'\n','utf-8')
(F/'native_layout.json').write_text(json.dumps(layout,ensure_ascii=False,indent=2)+'\n','utf-8')
print(len(paving),'paving probes;',len(boundaries),'real jump boundary attempts')
