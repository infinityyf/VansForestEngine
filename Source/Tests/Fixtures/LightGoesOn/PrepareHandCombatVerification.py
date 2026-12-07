"""Isolated native input driver. The author scene is the source, never overwritten."""
from pathlib import Path
import argparse,json,copy,uuid,shutil
p=argparse.ArgumentParser();p.add_argument('--project',type=Path,required=True);a=p.parse_args();r=a.project.resolve()
s=json.loads((r/'Scenes/LightGoesOn.json').read_text('utf-8-sig'));s['name']='Hand combat native acceptance'
g=lambda n:str(uuid.uuid5(uuid.NAMESPACE_URL,'LightGoesOn/HandCombat/verification/'+n))
s['entities'].append(dict(id=g('driver'),name='NativeVerificationDriver',parent=None,components=[dict(id=g('transform'),type='Transform',version=1,enabled=True,data=dict(position=[0,0,0],rotation=[0,0,0,1],scale=[1,1,1])),dict(id=g('script'),type='Script',version=1,enabled=True,data=dict(path='Scripts/_hand_combat_verify.lua',entry='Driver',language='lua',fields={}))]))
(r/'Scenes/Verification.json').write_text(json.dumps(s,ensure_ascii=False,indent=2)+'\n',encoding='utf-8');shutil.copy2(Path(__file__).with_name('HandCombatDriver.lua'),r/'Scripts/_hand_combat_verify.lua');print('HAND_COMBAT_VERIFICATION_READY')
