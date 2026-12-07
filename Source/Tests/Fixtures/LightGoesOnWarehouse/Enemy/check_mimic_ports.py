"""Offline contract only. Feed decoded candidate poses into Lua, with one sample of latency.
Does not launch the game or provide native evidence. No evidence files are inputs.
"""
import sys,subprocess,json
from pathlib import Path
sys.dont_write_bytecode=True
project=Path(__file__).resolve().parents[7]/'LightGoesOnSliceDemoProject'
sys.path.insert(0,str(project/'SourceAssets/WarehouseEnemy_20261205/Mimic'))
from ports import *
def series(name,keys):
 h,tr=readclip(OUT/(name+'.vclip'));out=[]
 for t in np.arange(0,h['duration']+.001,1/60):
  p,_=fk(h,sample(h,tr,t));out.append('{'+','.join(k+'={x=%.8f,y=%.8f,z=%.8f}'%tuple(p[next(i for i,b in enumerate(h['bones'])if b['name']==k)])for k in keys)+'}')
 return '{'+','.join(out)+'}'
def main():
 tracks={'enemy':series('HC_MimicStrain',['head','hand_l','hand_r']),
 'low':series('HC_MimicStrainLow',['head','hand_l','hand_r']),
 'MimicCoat':series('MimicCoatRelease',['Pleat_150','Sleeve_l_031']),
 'MimicThreads':series('MimicThreadsRelease',['Draw0_008','Draw1_008','Draw4_008','Draw6_008','Load3_000','Cuff_l0_004','Shin_r1_005']),
 'MimicOutlet':series('MimicOutletRelease',['Lead_003'])}
 src='local tracks={'+','.join(k+'='+v for k,v in tracks.items())+'}\n'
 for name,fn in [('palm_performance',encounter),('palm_filament',filament),('palm_locomotion',locomotion)]:
  src+='assert(load([==['+fn((project/'Scripts'/(name+'.lua')).read_text('utf8'))+']==]))\n'
 src+='local S={};package.loaded.slice_state=S\nlocal M=(function()\n'+(BASE/'Scripts/palm_disassembly.lua').read_text('utf8')+'\nend)()\n'
 src+=Path(__file__).with_suffix('.lua').read_text('utf8')
 subprocess.run([sys.argv[1],'-'],input=src.encode(),check=True)
if __name__=='__main__':main()
