"""Small native real-lamp/resolution screening matrix, always sequential."""
from pathlib import Path
import subprocess as sp,sys
sys.dont_write_bytecode=True
from audit import F
runner=F/'Source/Tests/Fixtures/AnamorphicLampFlare/preview.py'
cases=[
 ('P1_Far_Street08','16.8 1.65 21 12.8 270 0',[]),
 ('P1_Warm_Lantern09','36.6 1.65 7.8 18 90 0',[]),
 ('P1_G2_Work10','38.15 1.65 -7.8 30.7 270 0',[]),
 ('P1_Sensor11','29.3 1.65 -10.8 15 270 0',[]),
 ('P1_1080Native12','16.8 1.65 10 34 270 0',['--resolution','1920','1080','--backend','Off','--quality','NativeAA']),
 ('P1_4KNative13','16.8 1.65 10 34 270 0',['--backend','Off','--quality','NativeAA']),
]
for name,pose,extra in cases:
 print('CASE',name,flush=True)
 sp.run([sys.executable,str(runner),'--name',name,'--pose',pose,'--shape','1','--length','48','--amount','1.5',*extra],cwd=F,check=True)
