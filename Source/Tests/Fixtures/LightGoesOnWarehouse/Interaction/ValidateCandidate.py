"""Small CPU-only byte/pose/Lua contract check; never launches an application.

LuaJIT 5.1 from the installed OBS distribution is used only for this subset's
syntax and mock tests. It is not the engine's Lua 5.4 or native acceptance.
"""
import argparse, ctypes, hashlib, json, pathlib, struct, sys
import numpy as np
sys.dont_write_bytecode=True


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--project',type=pathlib.Path,required=True)
    p.add_argument('--output',type=pathlib.Path,required=True)
    p.add_argument('--lua-dll',type=pathlib.Path,default=pathlib.Path('C:/Program Files/obs-studio/bin/64bit/lua51.dll'))
    a=p.parse_args();source=a.project/'SourceAssets/WarehouseInteraction_20261205';candidate=source/'Candidate'
    result={'date':'2026-12-05','scope':'CPU offline only','nativeAccepted':False,'checks':{}}
    manifest=json.loads((source/'candidate_manifest.json').read_text(encoding='utf-8'))
    for name,expected in manifest['protectedBaseline'].items():
        assert hashlib.sha256((a.project/name).read_bytes()).hexdigest()==expected,name
    result['checks']['productionOwnerFilesUnchanged']=True
    graph=json.loads((candidate/'Assets/AnimationSources/Leon/Survival_Leon_Target.vanimator').read_text(encoding='utf-8'))
    layer=next(row for row in graph['layers']if row['id']=='layer-warehouse-contact')
    assert layer['activation']['blendOutSeconds']==0
    result['checks']['noResidualLayerFadeAfterPoseReady']=True
    sys.path.insert(0,str(source));import author
    for clip in (candidate/'Assets/Animations/WarehouseInteraction').glob('*.vclip'):
        h,parents,bind,local=author.init(clip.read_bytes())
        header_size=struct.unpack_from('<I',clip.read_bytes(),10)[0]
        values=np.frombuffer(clip.read_bytes()[22+header_size:],'<f4').reshape(-1,11)
        assert np.isfinite(values).all();assert np.max(abs(np.linalg.norm(values[:,4:8],axis=1)-1))<1e-5
        assert h['rootMotion']['enabled'] is False
        feet=[];roots=[];leg_lengths=[]
        for time in [0,.58,1.20,1.50,1.85,2.62,2.84,3.12,h['duration']]:
            _,pa,_,lo=author.init(clip.read_bytes(),min(time,h['duration']));w=author.fk(lo,pa)
            feet.append([w['foot_l'][:3,3],w['foot_r'][:3,3]]);roots.append(w['root'][:3,3])
            leg_lengths.append([np.linalg.norm(w['calf_l'][:3,3]-w['thigh_l'][:3,3]),np.linalg.norm(w['foot_l'][:3,3]-w['calf_l'][:3,3])])
        foot_drift=float(np.max(np.linalg.norm(np.asarray(feet)-np.asarray(feet)[0],axis=2)))/100
        assert foot_drift<.0001,foot_drift
        assert np.max(abs(np.asarray(roots)-roots[0]))<1e-5
        assert np.max(abs(np.asarray(leg_lengths)-leg_lengths[0]))<.0001
        result['checks'][clip.stem]={'samplesPerBone':h['bones'][0]['keyframeCount'],'feetDriftInAuthoredSampleM':foot_drift,'rootTravelM':0,'bonesScaledToReach':False}
    # The Lua VM is loaded as a DLL in this CPU process, without launching OBS
    # or allocating a graphics context. Do not substitute a UI automation tool.
    lib=ctypes.CDLL(str(a.lua_dll));lib.luaL_newstate.restype=ctypes.c_void_p
    lib.luaL_openlibs.argtypes=[ctypes.c_void_p];lib.luaL_loadfile.argtypes=[ctypes.c_void_p,ctypes.c_char_p]
    lib.lua_pcall.argtypes=[ctypes.c_void_p,ctypes.c_int,ctypes.c_int,ctypes.c_int]
    lib.luaL_loadstring.argtypes=[ctypes.c_void_p,ctypes.c_char_p]
    lib.lua_tolstring.argtypes=[ctypes.c_void_p,ctypes.c_int,ctypes.c_void_p];lib.lua_tolstring.restype=ctypes.c_char_p
    lib.lua_settop.argtypes=[ctypes.c_void_p,ctypes.c_int];lib.lua_close.argtypes=[ctypes.c_void_p]
    state=lib.luaL_newstate();lib.luaL_openlibs(state)
    def checked(code):
        if code:
            message=lib.lua_tolstring(state,-1,None);raise AssertionError(message.decode('utf-8',errors='replace'))
    try:
        scripts=list((candidate/'Scripts').glob('*.lua'))
        for f in scripts:checked(lib.luaL_loadfile(state,str(f.resolve()).encode('utf-8')));lib.lua_settop(state,0)
        result['checks']['luaSubsetSyntaxFiles']=len(scripts)
        text='PACKAGE_CANDIDATE='+json.dumps(candidate.resolve().as_posix())+';PACKAGE_PROJECT='+json.dumps(a.project.resolve().as_posix())
        checked(lib.luaL_loadstring(state,text.encode()));checked(lib.lua_pcall(state,0,0,0))
        f=pathlib.Path(__file__).with_name('contact_contract.lua')
        checked(lib.luaL_loadfile(state,str(f.resolve()).encode()));checked(lib.lua_pcall(state,0,0,0))
        checked(lib.luaL_loadstring(state,b'return tostring(CONTRACT_TOTAL)'));checked(lib.lua_pcall(state,0,1,0))
        result['checks']['luaContactMockContracts']=int(lib.lua_tolstring(state,-1,None))
    finally:lib.lua_close(state)
    a.output.parent.mkdir(parents=True,exist_ok=True);a.output.write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')
    print(json.dumps(result))


if __name__=='__main__':main()
