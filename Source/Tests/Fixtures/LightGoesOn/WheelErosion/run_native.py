"""Native walking review of the complete continuous-steering tyre routes."""
from pathlib import Path
import importlib.util,json,sys,hashlib
sys.dont_write_bytecode=True
F=Path(__file__).parent;sp=importlib.util.spec_from_file_location('continuous_wheel_native_base',F.parent/'StreetDetail/run_native.py');b=importlib.util.module_from_spec(sp);sp.loader.exec_module(b);b.F=F;b.E=b.W/'EngineDoc/07_Evidence/Projects/LightGoesOnWheelErosion_20261208';original_save=b.save
LAUNCHER_BYTES=Path(__file__).read_bytes();ROUTE_BYTES=(F/'route.lua').read_bytes()
def save(p,j):
 if p.name=='run.json':
  j['date']='2026-12-08';j['launcherSha256']=hashlib.sha256(LAUNCHER_BYTES).hexdigest();j['routeFileSha256']=hashlib.sha256(ROUTE_BYTES).hexdigest();j['configuration']='Oblique approach, irregular eroded edges and fading terminals; original scene lighting and original H/L flashlight controls'
  (p.parent/'launcher_executed.py.txt').write_bytes(LAUNCHER_BYTES);(p.parent/'route_executed.lua.txt').write_bytes(ROUTE_BYTES)
 original_save(p,j)
 if p==b.E/'coordination.json':
  for n in ['LightGoesOnContinuousWheelCurves_20261208','LightGoesOnVehiclePassages_20261207','LightGoesOnSidewalkDecals_20261207','LightGoesOnFootprintWheelVisibility_20261207','LightGoesOnWheelNaturalness_20261207']:original_save(b.E.parent/n/'coordination.json',dict(j,currentEvidence=str(b.E),gpuLease={'released':j['nativeLease']['released']}))
b.save=save;b.own_runtime_files=lambda:{p.relative_to(b.P).as_posix():b.sha(p)for root in['Assets','Scripts','ProjectSettings']for p in(b.P/root).rglob('*')if p.is_file()and not p.name.startswith('_StreetDetailNative')}
if __name__=='__main__':
 for rel in ['Animation/LightGoesOnUserModelIntegration_20261208','Projects/LightGoesOnStreetCurb_20261207','Animation/LightGoesOnUserModelReplacement_20261207']:assert json.loads((b.W/'EngineDoc/07_Evidence'/rel/'coordination.json').read_text('utf-8-sig'))['nativeLease']['released']
 pub=json.loads((b.E/'publication.json').read_text('utf-8-sig'));assert b.sha(b.P/'Scenes/LightGoesOn.json')==pub['sceneSha256'];assert all(b.sha(b.P/k)==v for k,v in pub['runtimeFiles'].items());b.main()
