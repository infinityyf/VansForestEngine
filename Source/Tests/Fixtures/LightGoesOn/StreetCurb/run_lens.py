"""Bounded native mesh inspection with an explicitly temporary lens; not gameplay FOV acceptance."""
from pathlib import Path
import sys,json
sys.dont_write_bytecode=True
import run_native as entry
base=entry.base
base.F=Path(__file__).parent/'Lens'
original_save=base.save
def save(path,data):
 if path.name=='run.json':data.update(explicitNativeLensInspection=True,inspectionFovDegrees=12,normalGameplayFovAcceptance=False,actorOrFollowCameraTransformPlacement=False)
 return original_save(path,data)
base.save=save
if __name__=='__main__':
 assert json.loads((base.E.parent/'LightGoesOnSidewalkDecals_20261207/coordination.json').read_text('utf-8-sig'))['nativeLease']['released']
 assert base.sha(base.P/'Scenes/LightGoesOn.json')==json.loads((base.E/'integration.json').read_text('utf-8-sig'))['sceneSha256']
 base.main()
