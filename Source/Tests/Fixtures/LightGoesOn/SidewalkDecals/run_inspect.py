from pathlib import Path
import runpy
F=Path(__file__).parent;p=F/'native_layout.lua';original=p.read_bytes();s=original.decode('utf-8');a=s.index('L.accumulationRoute=');b=s.index('local added=',a);route=(F/'inspect_route.lua').read_text('utf-8').strip();temporary=(s[:a]+'L.accumulationRoute='+route[7:]+'\n'+s[b:]).encode('utf-8')
try:
 p.write_bytes(temporary);runpy.run_path(str(F/'run_native.py'),run_name='__main__')
finally:
 assert p.read_bytes()==temporary;p.write_bytes(original)
