"""Validate native fixture plans in memory; never materialize or start anything."""
from pathlib import Path
import argparse, ast, ctypes, json, os, sys
sys.dont_write_bytecode=True
from prepare_native import HERE, check_lease, json_bytes, load, make, sha
from run_native import ERROR


def walk(value):
    yield value
    if isinstance(value,dict):
        for item in value.values():yield from walk(item)
    elif isinstance(value,list):
        for item in value:yield from walk(item)


def main():
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('--project',type=Path,required=True);parser.add_argument('--output',type=Path,required=True);a=parser.parse_args()
    project=a.project.resolve();main=project/'Scenes/LightGoesOn.json';original_hash=sha(main.read_bytes())
    cases=load(HERE/'native_cases.json')['cases'];rows=[]
    for path in HERE.glob('*.py'):ast.parse(path.read_text(encoding='utf-8'))
    lib=ctypes.CDLL('C:/Program Files/obs-studio/bin/64bit/lua51.dll')
    lib.luaL_newstate.restype=ctypes.c_void_p;lib.luaL_loadbuffer.argtypes=[ctypes.c_void_p,ctypes.c_char_p,ctypes.c_size_t,ctypes.c_char_p]
    lib.lua_tolstring.argtypes=[ctypes.c_void_p,ctypes.c_int,ctypes.c_void_p];lib.lua_tolstring.restype=ctypes.c_char_p
    lib.lua_settop.argtypes=[ctypes.c_void_p,ctypes.c_int];lib.lua_close.argtypes=[ctypes.c_void_p]
    state=lib.luaL_newstate()
    try:
        for case in cases:
            outputs,plan=make(project,case)
            assert plan['testEntityCount']<plan['mainEntityCount']
            assert len(outputs)==6 and len(outputs['Scenes/WarehouseInteraction_Stage3_Test.json'])<800000
            scene=json.loads(outputs['Scenes/WarehouseInteraction_Stage3_Test.json'])
            ids={e['id']for e in scene['entities']};assert len(ids)==len(scene['entities'])
            for e in scene['entities']:
                if e.get('parent'):assert e['parent']['entityGuid']in ids,e['name']
                for value in walk(e['components']):
                    if isinstance(value,dict)and value.get('domain')=='SceneEntity':assert(value.get('entityGuid')or value.get('guid'))in ids,value
            actor=next(e for e in scene['entities']if e['name']=='SurvivalCharacter')
            assert next(c['data']['position']for c in actor['components']if c['type']=='Transform')==case['spawn']
            assert all(not(c['type']=='Script'and'palm_'in c['data']['path'])for e in scene['entities']for c in e['components'])
            driver=outputs['Scripts/_WarehouseInteractionStage3.lua']
            text=driver.decode('utf-8')
            assert ':set_position('not in text and ':set_motion_intent('not in text
            assert 'context.begin_warehouse_switch('not in text and 'commit_native_interaction('not in text
            assert 'original.DemoHallInteractionController.activate_interaction(self)'in text
            assert "self.down={S=true,LEFT_ALT=true}"in text
            code=lib.luaL_loadbuffer(state,driver,len(driver),('native fixture '+case['id']).encode())
            if code:raise AssertionError(lib.lua_tolstring(state,-1,None).decode('utf-8',errors='replace'))
            lib.lua_settop(state,0)
            rows.append({'case':case['id'],'entities':plan['testEntityCount'],'sceneBytes':len(outputs['Scenes/WarehouseInteraction_Stage3_Test.json']),
                         'sceneSHA256':sha(outputs['Scenes/WarehouseInteraction_Stage3_Test.json']),'driverSHA256':sha(driver),
                         'generatedFileCountIfLeased':len(outputs),'materialized':False,'nativeExecuted':False})
    finally:lib.lua_close(state)
    assert ERROR.search('[12:00:00] [ERROR] genuine engine failure')
    assert ERROR.search('[WarehouseInteraction] {"kind":"FAIL","reason":"contact"}')
    assert not ERROR.search('[WarehouseInteraction] {"kind":"lever_receipt","error":0.0001}')
    assert not ERROR.search('[WarehouseInteraction] {"readTiming":"Lua pre-evaluation","holsterError":0.0001}')
    lease_rejected=False
    try:check_lease(project)
    except AssertionError:lease_rejected=True
    assert sha(main.read_bytes())==original_hash
    assert not(project/'Scenes/WarehouseInteraction_Stage3_Test.json').exists(),'Offline preparation unexpectedly materialized a native scene'
    result={'date':'2026-12-05','type':'Native fixture source/plan checks','status':'OFFLINE_ONLY_NATIVE_OPEN',
            'cases':rows,'pythonSyntax':True,'generatedLuaSubsetSyntax':True,'typedSceneReferencesClosed':True,
            'noRuntimeActorMoveInDriver':True,'errorDetectorHandlesReceiptErrorFields':True,'leaseRejectedForCurrentThread':lease_rejected,
            'productionSceneUnchanged':True,'nativeSceneMaterialized':False,'nativeProcessesLaunched':False,
            'inputScope':'Allowed native F test request; legacy HUD shell absent/bypassed, production HUD/F route remains flow-owner work',
            'sourceTemporalValidation':'Actual CCT, key input, WGC frames and gesture naturalness are not executed or accepted by this check.'}
    a.output.parent.mkdir(parents=True,exist_ok=True);a.output.write_bytes(json_bytes(result))
    print(json.dumps({'cases':len(rows),'maxSceneBytes':max(r['sceneBytes']for r in rows),'materialized':False,'nativeExecuted':False,'leaseRejected':lease_rejected}))


if __name__=='__main__':main()
