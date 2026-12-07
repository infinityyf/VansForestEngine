"""Separate unrecorded native profiler observations, same camera and current build."""
import subprocess as sp,sys
from audit import F
runner=F/'Source/Tests/Fixtures/AnamorphicLampFlare/preview.py'
for name,mode in [('Perf_Standard18',0),('Perf_Anamorphic19',1),('Perf_Zero20',1)]:
 print(name,flush=True)
 sp.run([sys.executable,str(runner),'--name',name,'--pose','16.8 1.65 10 34 270 0','--shape',str(mode),'--length','64','--amount','0' if 'Zero' in name else '1.1','--attenuation','.60','--profile','--timeout','240'],cwd=F,check=True)
