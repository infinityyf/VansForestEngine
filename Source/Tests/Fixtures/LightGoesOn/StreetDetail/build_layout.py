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
for x,z,y,n in [(41.35,12.9,0,'station_end_pass'),(41.35,13.65,.04,'station_rear_east'),(39.271,13.65,.04,'station_rear_center'),(36.535,13.65,.04,'door_forecourt'),(36.535,14.95,.076847,'original_recessed_entry_ramp')]:paving.append(dict(n=n,x=x,z=z,y=y))
facilityCases=[dict(n='public_bin_toward_intact_phone_roof',x=32.05,y=2.04,z=12.35,yaw=93.7,maxCenterY=3.25,sprint=True),dict(n='bench_playable_approach_toward_building',x=39.271,y=.94,z=11.3,yaw=0,maxCenterY=3.2,sprint=True),dict(n='original_stop_post_and_plate',x=41.45,y=.94,z=11.7,yaw=-90,maxCenterY=2.25,sprint=True),dict(n='new_building_west_locked_seam',x=29.6,y=.98,z=13.5,yaw=8.88,maxCenterY=3.3,sprint=True),dict(n='new_building_east_privacy_seam',x=42.8,y=.98,z=13.7,yaw=11.31,maxCenterY=3.3,sprint=True),dict(n='recessed_door_canopy',x=36.535,y=.98,z=13.65,yaw=0,maxCenterY=3.3,sprint=True),dict(n='east_window_and_ledge',x=40.3,y=.98,z=13.5,yaw=0,maxCenterY=3.3,sprint=True)]
facilityRays=[dict(n='intact_phone_roof',origin=[34.7,3.1,12.18],direction=[0,-1,0],distance=2,expectedY=2.43888,ownerContains='K05/Roof'),dict(n='intact_phone_closed_door',origin=[34.7,1.2,10.9],direction=[0,0,1],distance=1.2,ownerContains='K05/ClosedDoor'),dict(n='bench_actual_source_seat',origin=[39.621,2,12.22],direction=[0,-1,0],distance=2,expectedY=.470689,ownerContains='CafeBench'),dict(n='original_stop_plate_top',origin=[40.9067,3.2,12],direction=[0,-1,0],distance=1.2,expectedY=2.91,ownerContains='WestboundStop'),dict(n='public_walk_front_of_seating',origin=[39.271,.75,10.65],direction=[0,0,1],distance=.7,clear=True),dict(n='building_original_recessed_closed_door',origin=[36.535,1.2,14.2],direction=[0,0,1],distance=1.4,expectedZ=15.342,ownerContains='StreetDetail/Building/'),dict(n='warehouse_outer_face',origin=[32,1.4,1.2],direction=[0,0,-1],distance=2,expectedZ=-.5)]
layout={'paving':paving,'boundaries':boundaries,'facilityCases':facilityCases,'facilityRays':facilityRays,'scope':'Peripheral street, sidewalks, original finished bus stop/phone, replacement shop forecourt and closures. Never enter or trigger warehouse gameplay.'}
facilityCases[0].update(minSupportCenterY=1.94,maxSupportCenterY=2.12)
facilityCases[1].update(minSupportCenterY=.75,maxSupportCenterY=2.06) # source bench max1.052 + capsule half-height.9 + contact.08 + .028 tolerance
layout['facilityViews']=[dict(n='station_east_side_photo_approach',x=41.8,z=13.5),dict(n='original_station_east_face',look=[40.9067,2.55,12]),dict(n='waiting_end_ground_detail',look=[40.64,.01,12.54]),dict(n='station_east_public_return',x=41.8,z=10.6),dict(n='station_west_side_photo_approach',x=37.8,z=10.6),dict(n='original_station_west_face',look=[40.9067,2.55,12]),dict(n='phone_side_approach_public',x=36.535,z=10.6),dict(n='phone_side_approach_rear',x=36.535,z=13.65),dict(n='original_phone_east_label',look=[34.7,2.12,12.18]),dict(n='phone_back_approach',x=34.7,z=13.85),dict(n='original_phone_back_label',look=[34.7,2.12,12.18]),dict(n='phone_west_approach',x=33.25,z=13.65),dict(n='original_phone_west_label',look=[34.7,2.12,12.18])]
def lua(x):
 if isinstance(x,str):return json.dumps(x,ensure_ascii=False)
 if isinstance(x,bool):return 'true'if x else'false'
 if isinstance(x,(int,float)):return repr(x)
 if isinstance(x,list):return'{'+','.join(lua(v)for v in x)+'}'
 if isinstance(x,dict):return'{'+','.join('['+lua(k)+']='+lua(v)for k,v in x.items())+'}'
 raise TypeError(x)
(F/'native_layout.lua').write_text('return '+lua(layout)+'\n','utf-8')
(F/'native_layout.json').write_text(json.dumps(layout,ensure_ascii=False,indent=2)+'\n','utf-8')
print(len(paving),'paving probes;',len(boundaries),'real jump boundary attempts')
