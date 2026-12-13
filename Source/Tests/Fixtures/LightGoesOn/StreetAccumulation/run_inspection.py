"""Bounded original-player flashlight supplement; restores the full-tour layout in finally."""
from pathlib import Path
import runpy
F=Path(__file__).parent
layout=F/'native_layout.lua';original=layout.read_bytes();s=original.decode('utf-8')
start=s.index('L.accumulationRoute=');end=s.index('local added=',start)
r=(F/'inspection_route.lua').read_text('utf-8').strip();assert r.startswith('return {')
temporary=(s[:start]+'L.accumulationRoute='+r[7:]+'\n'+s[end:]).encode('utf-8')
try:
 layout.write_bytes(temporary)
 runpy.run_path(str(F/'run_native.py'),run_name='__main__')
finally:
 assert layout.read_bytes()==temporary,'Preserve concurrent fixture changes'
 layout.write_bytes(original)
