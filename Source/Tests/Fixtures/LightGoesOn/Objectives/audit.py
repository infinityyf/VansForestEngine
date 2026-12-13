"""Read-only publication audit against the captured production inputs."""
from pathlib import Path
import hashlib,json,zipfile

W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject'
E=W/'EngineDoc/07_Evidence/Gameplay/LightGoesOnObjectiveImplementation_20261208'
def digest(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def save(name,value):(E/name).write_text(json.dumps(value,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
base=json.loads((E/'baseline.json').read_text('utf-8'))
changed=[];missing=[];unchanged=0
for entry in base['files']:
 p=W/entry['path']
 if not p.is_file():missing.append(entry['path'])
 elif digest(p)!=entry['sha256']:changed.append(entry['path'])
 else:unchanged+=1
with zipfile.ZipFile(E/'inputs.zip')as archive:
 before=json.loads(archive.read('LightGoesOnSliceDemoProject/Scenes/LightGoesOn.json'))
after=json.loads((P/'Scenes/LightGoesOn.json').read_text('utf-8-sig'))
byid={e['id']:e for e in before['entities']};current={e['id']:e for e in after['entities']}
assert all(k in current for k in byid),'Original scene entity was removed'
changed_entities=[]
for key,old in byid.items():
 if old!=current[key]:changed_entities.append(key)
assert changed_entities==['55bbf16b-9b8b-50cf-b412-6d90ee4887fe'],changed_entities
sequence=current[changed_entities[0]]
assert not any(c['type']=='Script'and c['data'].get('path')=='Scripts/_ObjectiveNative.lua'for c in sequence['components']),'Temporary driver remains'
fields=next(c['data']['fields']for c in sequence['components']if c['id']=='86d8610c-f74e-5e82-a053-f9863ef76437')
for key in ['receipt','workshopDoor','investigationActions','switchActions']:assert fields.pop(key,None) is not None
assert sequence==byid[sequence['id']],'Sequence changed beyond the four typed references'
assert {k:v for k,v in before.items()if k!='entities'}=={k:v for k,v in after.items()if k!='entities'},'Scene root settings changed'
added=[e for e in after['entities']if e['id']not in byid]
assert sorted(e['name']for e in added)==['TEMP_Layout_Office_B1','TEMP_Layout_Workshop_B2']
assert not missing,missing
allowed={f'LightGoesOnSliceDemoProject/{name}'for name in[
 'Assets/UI/SliceHUD.vui.json','Assets/UI/SliceHUD.xaml','Scripts/WarehouseSequence_Runtime.lua',
 'Scripts/warehouse_flow.lua','Scripts/warehouse_input.lua','Scripts/warehouse_runtime.lua',
 'Scenes/LightGoesOn.json','Docs/README.md','Docs/HandCombat.md']}
project_changes=[p for p in changed if p.startswith('LightGoesOnSliceDemoProject/')]
assert set(project_changes)<=allowed,project_changes
assert not (P/'Scripts/_ObjectiveNative.lua').exists(),'Temporary driver remains'
report={'date':'2026-12-08','status':'PASS','capturedFiles':len(base['files']),'unchangedFiles':unchanged,
 'changedFiles':changed,'missingFiles':missing,'sceneOriginalEntitiesPreserved':len(byid),
 'concurrentEntitiesPreserved':[e['name']for e in added],'sceneRootSettingsPreserved':True,
 'ownSceneChange':'Only four typed references in the existing Sequence Script component',
 'sceneSha256':digest(P/'Scenes/LightGoesOn.json'),'temporaryDriverRemoved':True}
save('publication_audit.json',report)
manifest=[]
for root in [P/'Scripts',P/'Assets/UI',P/'Assets/HandCombat/GAF/Objectives']:
 for p in sorted(root.rglob('*')):
  if p.is_file():manifest.append({'path':p.relative_to(W).as_posix(),'sha256':digest(p)})
for path in [
 'CameraCore/VansCameraCore.cpp','CameraCore/VansCameraCore.h','GameplayActionCore/VansActionHost.cpp',
 'RenderCore/VansCamera.cpp','RenderCore/VansCamera.h','RenderCore/VansScene.cpp',
 'RuntimeUI/Public/VansUIEvents.h','RuntimeUI/VansUISystem.cpp',
 'RuntimeUI/Public/VansUIScreen.h','RuntimeUI/VansUIScreen.cpp',
 'ScriptCore/VansLuaGameplayActionBridge.cpp','ScriptCore/VansLuaUIBridge.cpp','ScriptCore/VansScriptContextRuntime.cpp']:
 p=W/'ForestEngine/ForestEngine/Source/EngineCore'/path
 manifest.append({'path':p.relative_to(W).as_posix(),'sha256':digest(p)})
for name in ['ForestContractTests.cpp','GAFContractTests.cpp']:
 p=W/'ForestEngine/ForestEngine/Source/Tests'/name
 manifest.append({'path':p.relative_to(W).as_posix(),'sha256':digest(p)})
for config in ['Release','Debug']:
 for name in ['ForestEditor.exe','ForestContractTests.exe']:
  p=W/'ForestEngine/.build/cmake-win/ForestEngine'/config/name
  manifest.append({'path':p.relative_to(W).as_posix(),'sha256':digest(p)})
save('final_baseline.json',manifest)
print(json.dumps({k:v for k,v in report.items()if k!='changedFiles'},ensure_ascii=False))
