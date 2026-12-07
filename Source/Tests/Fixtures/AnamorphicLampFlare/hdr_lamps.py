"""Native Scene HDR calibration using reversible LinearClip/-5 stop encoding.

Off/NativeAA at 1920x1080 retains the production DLSS Performance input extent.
The existing native display readback encodes sRGB8; decode intervals explicitly.
"""
from pathlib import Path
import json,math,subprocess as sp,sys
import numpy as np
from PIL import Image
from audit import F,E,save
runner=F/'Source/Tests/Fixtures/AnamorphicLampFlare/preview.py'
cases=[
 ('HDR_Center22',[16.8,1.65,10,34,270,0],[('Street342_Center_Light',[16.8,5.44,4.32])],False),
 ('HDR_West23',[-3.2,1.65,10,34,270,0],[('Street342_West_Light',[-3.2,5.44,4.32])],False),
 ('HDR_East24',[36.8,1.65,10,34,270,0],[('Street342_East_Light',[36.8,5.44,4.32])],False),
 ('HDR_G225',[38.15,1.65,-7.8,30.7,270,0],[('U01_G2_WorkLight',[38.15,3.432,-10.8])],False),
 ('HDR_Lantern26',[36.6,1.65,7.8,18,90,0],[('K01_LanternWest',[35.15,3.4,12.95]),('K01_LanternEast',[38.05,3.4,12.95])],False),
 ('HDR_Entry27',[25.35,1.65,-7.0,18.4,270,0],[('Dusk_U01_SensorLight_Entry',[25.68,2.8,-10.45]),('Dusk_Walkway_SensorLight',[25.05,2.8,-10.45])],False),
 ('HDR_NW28',[32.41,1.65,-10.8,30.7,270,0],[('Dusk_U01_SensorLight_NW',[32.41,2.965,-13.02])],False),
 ('HDR_Storage29',[3.5,1.65,-.2,23,270,0],[('StorageSouth_CeilingLight',[3.5,2.92,-3.2])],False),
 ('HDR_Desk30',[10.72,1.1,-2.6,10.3,270,0],[('Dusk_B1_ResidualDeskLamp',[10.72,1.36,-4.03])],False),
 ('HDR_Red31',[30.914,1.61,-12.1,0,270,0],[('WarehouseSequence_SwitchIndicator',[30.914,1.61,-13.117])],True),
]
rows=[]
def linear(v):return np.where(v<=.04045,v/12.92,((v+.055)/1.055)**2.4)*32
for name,pose,lamps,indicator in cases:
 print(name,flush=True)
 sp.run([sys.executable,str(runner),'--name',name,'--pose='+ ' '.join(map(str,pose)),'--hdr','--frames','240',*(['--indicator-on'] if indicator else [])],cwd=F,check=True)
 out=E/name;im=np.asarray(Image.open(next((out/'data').rglob('display.png'))).convert('RGB'))
 pitch,yaw=map(math.radians,pose[3:5]);forward=np.array([math.cos(yaw)*math.cos(pitch),math.sin(pitch),math.sin(yaw)*math.cos(pitch)]);right=np.array([-math.sin(yaw),0,math.cos(yaw)]);up=np.cross(right,forward)
 for lamp,point in lamps:
  delta=np.array(point)-np.array(pose[:3]);z=delta@forward;tan=math.tan(math.radians(42.49410736)/2)
  x=round((.5+(delta@right)/(z*2*tan*(1920/1080)))*1920);y=round((.5-(delta@up)/(z*2*tan))*1080)
  x0,x1=max(0,x-90),min(1920,x+91);y0,y1=max(0,y-90),min(1080,y+91);roi=im[y0:y1,x0:x1].astype(float)
  assert roi.size and z>0,(lamp,pose,point)
  peak=roi.max((0,1));rows.append(dict(lamp=lamp,run=name,position=point,roi=[x0,y0,x1,y1],peakEncodedRGB=peak.tolist(),decodedHDRPeakRGB=linear(peak/255).tolist(),quantizedHDRLowerRGB=linear(np.maximum(peak-.5,0)/255).tolist(),quantizedHDRUpperRGB=linear(np.minimum(peak+.5,255)/255).tolist(),saturated=bool((peak==255).any()),state='Explicit lit indicator diagnostic preset' if indicator else 'Authored Preview state; no gameplay scripts',scope='ROI includes visible surface/shading/fog; peak channels may be at different pixels; no claim of isolated emission radiometry'))
 save(E/'lamp_hdr_calibration.json',dict(date='2026-12-06',method='Native LinearClip with color grading/lens effects/Bloom off, exposure -5 stops, NativeAA/Off at 1920x1080; existing final display sRGB8 readback decoded to HDR with quantization bounds',rows=rows))
print('calibrated',len(rows),'lamp views',flush=True)
