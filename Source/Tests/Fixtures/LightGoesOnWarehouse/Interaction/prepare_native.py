"""Plan by default. Materialize only this package's small test scene under lease.

No production scene/scripts are overwritten, no Assets/Library/project/runtime
copies, and no application is launched. Candidate publication is a separate gate.
"""
from pathlib import Path
import argparse, copy, hashlib, json, math, os, re, uuid

HERE=Path(__file__).resolve().parent
NS=uuid.UUID('895a9a62-f598-449f-ad96-16f0b909eeba')
guid=lambda text:str(uuid.uuid5(NS,text))
load=lambda path:json.loads(path.read_text(encoding='utf-8-sig'))
sha=lambda data:hashlib.sha256(data).hexdigest()
json_bytes=lambda obj:(json.dumps(obj,indent=2,ensure_ascii=False,allow_nan=False)+'\n').encode('utf-8')


def check_lease(project):
    workspace=project.parent
    coordination=load(workspace/'EngineDoc/07_Evidence/Gameplay/LightGoesOnWarehouseImplementation_20261205/coordination.json')
    lease=coordination['editorLease']
    assert lease['ownerThreadId']==os.environ.get('CODEX_THREAD_ID'),'No native lease for this actual thread'
    assert re.search(r'stage\s*3|right-hand native final pose|left-hand warehouse interaction',lease['scope'],re.I),'Lease does not authorize stage3'
    return lease


def lua(value):
    if isinstance(value,dict):return '{'+','.join('['+json.dumps(k)+']='+lua(v)for k,v in value.items())+'}'
    if isinstance(value,list):return '{'+','.join(lua(v)for v in value)+'}'
    if isinstance(value,bool):return 'true'if value else'false'
    return json.dumps(value,ensure_ascii=True,allow_nan=False)


def transform(name,position,scale=None):
    return {'id':guid(name+'/Transform'),'type':'Transform','version':1,'enabled':True,
            'data':{'position':position,'rotation':[0,0,0,1],'scale':scale or[1,1,1]}}


def entity(name,components):return {'id':guid(name),'name':name,'parent':None,'components':components}


def ref(entity_guid):return {'domain':'SceneEntity','guid':entity_guid,'entityGuid':entity_guid}


def make(project,case):
    raw=(project/'Scenes/LightGoesOn.json').read_bytes();original=load(project/'Scenes/LightGoesOn.json')
    package=project/'SourceAssets/WarehouseInteraction_20261205'
    patch=load(package/'scene_patch.json')
    by_id={e['id']:e for e in original['entities']}
    for pre in patch['preconditions']:
        e=by_id[pre['entityGuid']];c=next(c for c in e['components']if c['id']==pre['componentGuid'])
        assert c['data']==pre['expectedData'],'Actual switch geometry/hinge changed; re-author this package first'
    player=next(e for e in original['entities']if e['name']=='SurvivalCharacter')
    camera=next(e for e in original['entities']if e['name']=='MainCamera')
    original_hud=next(c for e in original['entities']if e['name']=='SliceEncounter'for c in e['components']if c['type']=='Script')['data']['fields']['hudAsset']
    # Keep baked-world root meshes (root0), actual warehouse roots, original
    # player hierarchy and lights. Exclude enemy rehearsal actors/AI/fibres and
    # remote background blocks, without copying any asset or derived cache.
    parents={e['id']:e.get('parent',{}).get('entityGuid')if e.get('parent')else None for e in original['entities']}
    def root_of(i):
        visited=set()
        while parents.get(i):
            assert i not in visited;visited.add(i);i=parents[i]
        return i
    keep_roots=set()
    excluded=[]
    for e in original['entities']:
        if parents[e['id']]:continue
        n=e['name'];cs=e['components'];tr=next((c['data']for c in cs if c['type']=='Transform'),None)
        if n in ('SliceEncounter','WarehouseEnemy_Walkable')or n.startswith(('U01_FiberHost_','MainFiber','RootPiece','DistalPiece','SupportLeft','SupportRight'))or(n.startswith('HC_')and n!='HC_PlayerHurt'):
            excluded.append(e['id']);continue
        p=tr['position']if tr else[0,0,0]
        near=24<=p[0]<=43 and -20<=p[2]<=-5
        world_mesh=all(abs(v)<.001 for v in p)
        light=any(c['type']in ['DirectionalLight','SpotLight','PointLight']for c in cs)
        if near or world_mesh or light or e['id']in [player['id'],camera['id']]:keep_roots.add(e['id'])
    kept={e['id']for e in original['entities']if root_of(e['id'])in keep_roots}
    # Explicit typed entity references, rather than guessing UUID-shaped strings.
    def refs(value):
        if isinstance(value,dict):
            if value.get('domain')=='SceneEntity':yield value.get('entityGuid')or value.get('guid')
            for v in value.values():yield from refs(v)
        elif isinstance(value,list):
            for v in value:yield from refs(v)
    changed=True
    while changed:
        changed=False
        for i in list(kept):
            for dep in refs(by_id[i]['components']):
                if dep in by_id and dep not in kept and root_of(dep)not in excluded:
                    r=root_of(dep);kept.update(e['id']for e in original['entities']if root_of(e['id'])==r);changed=True
    scene=copy.deepcopy(original)
    scene.update(sceneGuid=guid('scene'),name='WarehouseInteraction_Stage3_Test')
    scene['entities']=[copy.deepcopy(e)for e in original['entities']if e['id']in kept]
    dropped_scripts=[]
    for e in scene['entities']:
        # Remove unrelated environment/enemy test scripts, retain original
        # character input, action host, feedback and camera components intact.
        retained=[]
        for c in e['components']:
            if c['type']=='Script'and c['data']['path']not in ['Scripts/forest_lua_behaviors.lua','Scripts/leon_survival_controller.lua','Scripts/leon_interactions.lua','Scripts/hit_feedback.lua']:
                dropped_scripts.append({'entity':e['id'],'component':c['id'],'path':c['data']['path']})
            else:retained.append(c)
        e['components']=retained
        if e['id']==player['id']:
            tr=next(c['data']for c in e['components']if c['type']=='Transform');tr['position']=case['spawn']
            # Ry(yaw)*Rx(-90), same original Survival model axes and scale.
            a=math.radians(case['yaw'])/2;b=-math.pi/4
            tr['rotation']=[math.sin(b)*math.cos(a),math.cos(b)*math.sin(a),-math.sin(b)*math.sin(a),math.cos(b)*math.cos(a)]
            e['components'].append({'id':guid('observer'),'type':'Script','version':1,'enabled':True,'data':{
                'path':'Scripts/_WarehouseInteractionStage3.lua','entry':'Observer','language':'lua','fields':{}}})
        if e['id']==camera['id']:
            c=next(c for c in e['components']if c['type']=='Script'and c['data'].get('entry')=='CameraFollow')
            # CameraFollow's back-vector yaw0 looks world -Z (actor yaw180).
            c['data']['fields'].update(yaw=0,pitch=4,captureMouse=False)
    guard=next(e for e in scene['entities']if e['id']==patch['operations'][0]['entityGuid'])
    component=copy.deepcopy(patch['operations'][0]['value']);component['data']['fields']['traceContact']=False
    guard['components']=[c for c in guard['components']if c['id']!=component['id']]+[component]
    outputs={}
    template_path=project/'Assets/Cinematics/WarehouseSequence/WarehouseSequence_Photo_E1.vtimeline'
    template=load(template_path)
    shots={'Wide':{'position':[33.34,1.38,-11.12],'target':[31.15,1.00,-12.76],'fov':44},
           'Close':{'position':[31.77,1.82,-13.034],'target':[30.99,1.687,-12.988],'fov':49}}
    timeline_ids={}
    for name,shot in shots.items():
        n='WarehouseInteractionStage3_'+name
        scene['entities'].append(entity(n,[transform(n,shot['position'])]))
        timeline=copy.deepcopy(template)
        binding='binding-wh3-'+name
        timeline['bindings']=[copy.deepcopy(template['bindings'][0]),dict(id=binding,displayName=n,kind='SceneEntity',targetGuid=guid(n),componentGuid=guid(n+'/Transform'),componentType='transform',assetGuid='',assetPath='',scenePathHint=n,required=True)]
        for tr in timeline['tracks']:
            tr['id']='wh3-'+name+'-'+tr['id'];tr['name']=name+' '+tr['name']
            if tr.get('bindingId')and tr['bindingId']!=template['bindings'][0]['id']:tr['bindingId']=binding
            if tr.get('extensionData',{}).get('cameraBindingId'):tr['extensionData']['cameraBindingId']=binding
            for sec in tr.get('sections',[]):
                sec['id']='wh3-'+name+'-'+sec['id']
                if sec.get('extensionData',{}).get('cameraBindingId'):sec['extensionData']['cameraBindingId']=binding
                for ch in sec.get('channels',[]):
                    ch['id']='wh3-'+name+'-'+ch['id']
                    for key in ch.get('keys',[]):
                        key['id']='wh3-'+name+'-'+key['id']
                        if ch['name']=='fieldOfView':key['value']=shot['fov']
        timeline['metadata'].update(displayName='WH3 '+name+' test observation only')
        path=f'Assets/Cinematics/WarehouseInteractionStage3/{name}.vtimeline'
        outputs[path]=json_bytes(timeline);outputs[path+'.meta']=json_bytes(dict(guid=guid('asset/'+name),importer='TimelineImporter',version=1,settings={},subAssets={}))
        host=n+'_Timeline';tid=guid(host+'/Timeline');timeline_ids[name]=tid
        scene['entities'].append(entity(host,[transform(host,[0,0,0]),{'id':tid,'type':'Timeline','version':1,'enabled':True,'data':{
            'timeline':{'guid':guid('asset/'+name)},'playOn':'Manual','bindingRootMode':'World','loopMode':'None','loopCount':1,'playbackSpeed':1,'restoreStateOnStop':True,'bindingOverrides':[],'parameters':{}}}]))
    if 'blocker'in case:
        n='WarehouseInteractionStage3_Blocker';b=case['blocker']
        cube_material='43c6fc54-20ed-5e21-b9e7-287fee902034'
        # Original cube.obj vertices span -1..1; halfExtents is its scale.
        scene['entities'].append(entity(n,[transform(n,b['position']),
            {'id':guid(n+'/Physics'),'type':'Physics','version':1,'enabled':True,'data':{'name':n,'bodyType':'static','colliderType':'box','boxExtents':b['halfExtents'],'shapeOffset':[0,0,0],'layer':'Environment','isTrigger':False,'material':{'staticFriction':.8,'dynamicFriction':.65,'restitution':0}}}]))
        visual=n+'_Visual';v=entity(visual,[transform(visual,[0,0,0],b['halfExtents']),{'id':guid(visual+'/Renderer'),'type':'ModelRenderer','version':1,'enabled':True,'data':{
            'model':{'guid':'62b9d34c-b7a5-41cb-9c52-937a6ca0c486'},'castShadows':True,'receiveShadows':True,'rayTracingMode':'auto','visibilityMask':4294967295,'shadowCasterMask':4294967295,
            'materialOverrides':{'default':{'guid':cube_material}},'submeshMaterialOverrides':{'0':{'guid':cube_material}},'orphanOverrides':{},'renderType':'opaque'}}]);v['parent']={'kind':'entity','entityGuid':guid(n)};scene['entities'].append(v)
    driver_name='WarehouseInteractionStage3_Driver'
    driver=entity(driver_name,[transform(driver_name,[0,0,0]),{'id':guid('driver/Script'),'type':'Script','version':1,'enabled':True,'data':{
        'path':'Scripts/_WarehouseInteractionStage3.lua','entry':'Driver','language':'lua','fields':{'hudAsset':original_hud}}},
        {'id':guid('input/Script'),'type':'Script','version':1,'enabled':True,'data':{'path':'Scripts/_WarehouseInteractionStage3.lua','entry':'ManagerFRequestProbe','language':'lua','fields':{'player':ref(player['id']),'camera':ref(camera['id'])}}}])
    scene['entities'].insert(0,driver)
    outputs['Scenes/WarehouseInteraction_Stage3_Test.json']=json_bytes(scene)
    text=(HERE/'native_driver.lua').read_text(encoding='utf-8').replace('@CASE@',lua(case)).replace('@TIMELINES@',lua(timeline_ids)).replace('@SHOTS@',lua(shots))
    outputs['Scripts/_WarehouseInteractionStage3.lua']=text.encode('utf-8')
    plan={'date':'2026-12-05','type':'Stage3 native fixture generation plan','status':'NOT_EXECUTED','case':case,'mainSceneSHA256':sha(raw),'testEntityCount':len(scene['entities']),
          'mainEntityCount':len(original['entities']),'droppedScripts':dropped_scripts,'initialConditions':'Authoring spawn before Play only; no runtime actor position writes.',
          'outputs':[{'path':name,'bytes':len(data),'sha256':sha(data)}for name,data in outputs.items()],
          'mediaDependencies':'Existing .scratch/WarehouseSequenceMedia only; no tool installation/copy','nativeAcceptance':'OPEN',
          'inputScope':'In-engine F test request keeps original on_update/activate_interaction and manager selection/visibility; UI shell alone is bypassed in fixture because old DemoHall GameplayHUD GUID is absent. Production SliceHUD/F router remains flow-owner work.',
          'cameraScope':'F approach/turn/stop always original TPS Follow. E1 only after ContactStarted; return original TPS on PoseReady. Single optional whole-body contact diagnostic case is not battle acceptance.'}
    return outputs,plan


def main():
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('--project',type=Path,required=True);parser.add_argument('--case',required=True)
    parser.add_argument('--output',type=Path,required=True);parser.add_argument('--materialize',action='store_true');a=parser.parse_args()
    cases=load(HERE/'native_cases.json')['cases'];case=next(c for c in cases if c['id']==a.case)
    outputs,plan=make(a.project.resolve(),case)
    if a.materialize:
        plan['lease']=check_lease(a.project.resolve())
        inventory=a.project/'SourceAssets/WarehouseInteraction_20261205/native_generated_manifest.json'
        previous={r['path']:r['sha256']for r in load(inventory)['outputs']}if inventory.exists()else{}
        for name,data in outputs.items():
            destination=a.project/name
            if destination.exists():assert name in previous and sha(destination.read_bytes())==previous[name],f'Not an unchanged own generated file: {name}'
        for name,data in outputs.items():
            destination=a.project/name;destination.parent.mkdir(parents=True,exist_ok=True);destination.write_bytes(data)
        inventory.write_bytes(json_bytes(plan));plan['materialized']=True
    else:plan['materialized']=False
    a.output.parent.mkdir(parents=True,exist_ok=True);a.output.write_bytes(json_bytes(plan))
    print(json.dumps({'case':case['id'],'testEntities':plan['testEntityCount'],'sceneBytes':len(outputs['Scenes/WarehouseInteraction_Stage3_Test.json']),'materialized':plan['materialized']}))


if __name__=='__main__':main()

