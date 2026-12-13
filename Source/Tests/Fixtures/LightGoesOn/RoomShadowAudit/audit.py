"""Read-only current production renderer/light inventory; never edits the project."""
from pathlib import Path
import json, hashlib, collections, subprocess, sys
sys.dont_write_bytecode = True
W = Path('D:/WorkSpace/ForestEngine')
P = W/'LightGoesOnSliceDemoProject'
R = W/'ForestEngine/ForestEngine'
E = W/'EngineDoc/07_Evidence/Projects/LightGoesOnRoomShadowAudit_20261208'

def sha(p): return hashlib.sha256(p.read_bytes()).hexdigest()
def read(p): return json.loads(p.read_text('utf-8-sig'))
def save(p, d):
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text(json.dumps(d, ensure_ascii=False, indent=2)+'\n', 'utf-8')

def main():
    s = read(P/'Scenes/LightGoesOn.json'); by = {e['id']:e for e in s['entities']}
    assets = {}
    for m in (P/'Assets').rglob('*.meta'):
        try:
            d = read(m); path = Path(str(m)[:-5])
            if d.get('guid') and path.is_file(): assets[d['guid']] = path
        except (ValueError, UnicodeError): pass
    def ancestry(e):
        out=[]; seen=set()
        while e and e['id'] not in seen:
            seen.add(e['id']); out.append(e)
            parent=e.get('parent'); parent=parent.get('entityGuid',parent.get('guid',parent.get('id')))if isinstance(parent,dict)else parent
            e=by.get(parent)
        return out
    def group(chain):
        names=[e['name'] for e in chain]
        for prefix,label in [('PhoneGround/','PhoneGround'),('K19_B1','B1_Reception'),('K19B2','B2_Repair'),('WH_','Warehouse'),('WarehouseSequence_','Warehouse'),('U01_','Warehouse'),('G2_','Warehouse')]:
            if any(n.startswith(prefix)for n in names):return label
        if any(n.startswith(('Street','RearProperty','WestClosure','EastClosure','NearEast','NearWest','AcrossMiddle','CrashDressing','Sidewalk','WestServiceVan','EastClosedVan','Arrival_','K01_'))for n in names):return 'Street'
        return 'Other_Envelope_Or_Gameplay'
    materials={}
    def mat(g):
        if g not in materials:
            path=assets.get(g); d=read(path)if path and path.suffix=='.mat'else{}
            materials[g]={'guid':g,'path':str(path.relative_to(P))if path else None,'materialType':d.get('materialType'),'parameters':d.get('parameters',{})}
        return materials[g]
    rows=[];lights=[];decals=[]
    for e in s['entities']:
        chain=ancestry(e); ancestor_on=all(a.get('enabled',True)for a in chain)
        for c in e['components']:
            d=c.get('data',{}); active=ancestor_on and c.get('enabled',True)
            if c['type']=='ModelRenderer':
                gs=set()
                for key in ('materialOverrides','submeshMaterialOverrides','orphanOverrides'):
                    gs.update(v['guid']for v in d.get(key,{}).values()if isinstance(v,dict)and v.get('guid'))
                mats=[mat(g)for g in sorted(gs)]; model=d.get('model',{}).get('guid'); path=assets.get(model)
                rows.append(dict(id=e['id'],componentId=c['id'],name=e['name'],parentNames=[a['name']for a in chain[1:]],group=group(chain),active=active,castShadows=d.get('castShadows',True),receiveShadowsSerialized=d.get('receiveShadows',True),visibilityMask=d.get('visibilityMask',4294967295),shadowCasterMask=d.get('shadowCasterMask',4294967295),renderType=d.get('renderType','opaque'),rayTracingMode=d.get('rayTracingMode','auto'),modelGuid=model,modelPath=str(path.relative_to(P))if path else None,materials=mats))
            elif c['type']in ('SpotLight','PointLight','DirectionalLight','RectLight'):
                lights.append(dict(name=e['name'],type=c['type'],active=active,data=d,group=group(chain)))
            elif c['type']=='Decal': decals.append(dict(name=e['name'],active=active,data=d))
    groups={}
    for g in sorted({r['group']for r in rows}):
        active=[r for r in rows if r['active']and r['group']==g]
        groups[g]=dict(activeRenderers=len(active),castEnabled=sum(r['castShadows']for r in active),castDisabled=sum(not r['castShadows']for r in active),receiveSerializedEnabled=sum(r['receiveShadowsSerialized']for r in active),zeroCasterMasks=[r['name']for r in active if not r['shadowCasterMask']],zeroVisibilityMasks=[r['name']for r in active if not r['visibilityMask']],noncasters=[r['name']for r in active if not r['castShadows']])
    protected=['Scenes/LightGoesOn.json','ForestProject.json','Scripts/leon_survival_controller.lua','Scripts/WarehouseSequence_Runtime.lua','Scripts/camera_follow.lua','Scripts/street_opening.lua','Assets/HandCombat/Enemy/PalmWhip.vclip','Assets/HandCombat/Enemy/PalmCatch.vclip']
    head=subprocess.run(['git','-c','safe.directory='+str(R),'-C',str(R),'rev-parse','HEAD'],capture_output=True,text=True,check=True).stdout.strip()
    out=dict(date='2026-12-08',kind='read_only_current_scene_shadow_audit',status='CONFIGURATION_AUDITED',sceneSha256=sha(P/'Scenes/LightGoesOn.json'),entityCount=len(s['entities']),sourceHead=head,editorSha256=sha(W/'ForestEngine/.build/cmake-win/ForestEngine/Release/ForestEditor.exe'),groups=groups,renderers=rows,lights=lights,decals=decals,protectedFiles={x:sha(P/x)for x in protected},settings=s['settings'],limitations=['receiveShadows is serialized authoring metadata; current runtime projection only consumes castShadows and caster mask. PBR receivers use the shader lighting path.','rayTracingMode disabled/off does not disable raster shadow casting.','Material overrides are resolved; imported default model materials require separate material/mesh inspection.','Configuration does not prove shadow-map allocation, visibility or correct rendered contact.'])
    save(E/'configuration_audit.json',out)
    save(E/'scene_audit_baseline.json',s)
    save(E/'asset_guid_index.json',{g:str(p.relative_to(P))for g,p in assets.items()})
    print(json.dumps(dict(sceneSha256=out['sceneSha256'],entityCount=out['entityCount'],groups={k:{a:b for a,b in v.items()if a!='noncasters'}for k,v in groups.items()},lights=len(lights),decals=len(decals)),ensure_ascii=False))

if __name__=='__main__':main()
