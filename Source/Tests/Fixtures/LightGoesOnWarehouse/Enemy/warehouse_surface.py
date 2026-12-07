"""One bounded warehouse surface. Only edits the existing focused test scene."""
import sys
sys.dont_write_bytecode=True
from native_prepare import W,P,E,A,component,guid,save
import json,os,subprocess,hashlib
name='WarehouseEnemy_Walkable'
asset=P/'Assets/HandCombat/Enemy/WarehouseFloor.vnavmesh'
scene=P/'Scenes/WarehouseEnemy_Stage2Native.json'
def entity(ref):
    return dict(id=guid(name),name=name,parent=None,components=[
        component(name,'Transform',dict(position=[0,0,0],rotation=[0,0,0,1],scale=[1,1,1])),
        component(name,'NavigationSurface',dict(mapId='World',profiles=['Humanoid'],
            bounds=dict(centerMeters=[34,1,-9],halfExtentsMeters=[9,2,5.5]),
            collection='All',sources=[],collisionLayers=[],geometryMode='Collision',navigationMesh=dict(guid=ref)))])
def bind(doc,ref):
    doc['entities']=[e for e in doc['entities'] if e['id']!=guid(name)]+[entity(ref)]
    save(scene,doc)
def main():
    lease=json.loads((E.parent/'coordination.json').read_bytes())['editorLease']
    assert lease['ownerThreadId']==os.environ['CODEX_THREAD_ID'] and 'Enemy AI' in lease['scope']
    check=subprocess.run(['powershell','-NoProfile','-Command','@(Get-Process ForestEditor,ForestRuntime,ForestAssetTool,blender -ErrorAction SilentlyContinue).Count'],capture_output=True,text=True,check=True)
    assert int(check.stdout.strip())==0
    doc=json.loads(scene.read_bytes());meta=asset.with_suffix('.vnavmesh.meta')
    assert json.loads((P/'ForestProject.json').read_bytes())['defaultScene']=='Scenes/LightGoesOn.json'
    if '--bake' in sys.argv:
        root=W/'ForestEngine/.build/cmake-win/ForestEngine'
        bind(doc,json.loads(meta.read_bytes())['guid'] if meta.exists() else '')
        args=[str(root/'Release/ForestAssetTool.exe'),'bake-navigation','--project',str(P),'--source',scene.relative_to(P).as_posix(),'--map','World','--output',asset.relative_to(P).as_posix(),'--engine-root',str(root),'--write']
        with (E/'warehouse-navigation-bake.log').open('ab') as log:
            subprocess.run(args,cwd=root,stdout=log,stderr=subprocess.STDOUT,check=True)
    ref=json.loads(meta.read_bytes())['guid'];bind(doc,ref)
    sha=lambda p:hashlib.sha256(p.read_bytes()).hexdigest()
    save(A/'navigation-scene-delta.json',dict(operation='appendEntityIfAbsent',entity=entity(ref),
        observedMain=sha(P/'Scenes/LightGoesOn.json'),asset=asset.relative_to(P).as_posix(),sha256=sha(asset),
        settings=sha(P/'ProjectSettings/NavigationSettings.json'),requiresMainRebake=True))
    print(ref,asset.stat().st_size)
if __name__=='__main__':main()
