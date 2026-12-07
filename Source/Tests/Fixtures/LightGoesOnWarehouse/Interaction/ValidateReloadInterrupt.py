"""In-memory patch replay, graph boundary and actual Lua owner checks. No Editor."""
import argparse,ctypes as c,hashlib,json,re,struct
from pathlib import Path
ap=argparse.ArgumentParser()
ap.add_argument('project',type=Path)
ap.add_argument('--lua-dll',default='C:/Program Files/obs-studio/bin/64bit/lua51.dll')
args=ap.parse_args();p=args.project.resolve()
d=p/'SourceAssets/WarehouseInteraction_20261205/ReloadInterruptCandidate'
load=lambda x:json.loads(x.read_text('utf-8-sig'))
sha=lambda b:hashlib.sha256(b).hexdigest()
m=load(d/'freeze.json');patch=d/m['patch'];assert sha(patch.read_bytes())==m['patchSHA256']
for path,digest in m['dependencies'].items():assert sha((p/path).read_bytes())==digest,path
lines=patch.read_text().splitlines(True)
def apply(path,raw):
 i=lines.index('--- a/'+path+'\n')+2;old=raw.decode('utf-8-sig').replace('\r\n','\n').splitlines(True);result=[];pos=0
 while i<len(lines) and not lines[i].startswith('--- a/'):
  line=lines[i];i+=1
  if line.startswith('@@'):
   start=int(re.match(r'@@ -(\d+)',line)[1])-1
   assert pos<=start;result.extend(old[pos:start]);pos=start;continue
  if line[0] in ' -':assert old[pos]==line[1:],path;pos+=1
  if line[0] in ' +':result.append(line[1:])
 return ''.join(result+old[pos:]).replace('\n','\r\n' if b'\r\n'in raw else '\n').encode('utf-8-sig' if raw.startswith(b'\xef\xbb\xbf') else 'utf8')
scripts={}
for row in m['files']:
 path=row['path'];raw=(p/path).read_bytes()
 if sha(raw)!=row['newSHA256']:
  assert sha(raw)==row['baseSHA256'],path
  raw=apply(path,raw)
 assert sha(raw)==row['newSHA256'] and len(raw)==row['bytes']
 scripts[Path(path).stem]=raw.decode('utf-8-sig')
g=p/'Assets/GAF/LeonPresentation'
action=load(g/'Reload.vaction');graph=load(g/'Reload.vactiongraph')
assert not action['phases']['commit']['operations'] and not action['phases']['cancel']['operations']
assert [n['properties']['operation'] for n in graph['nodes'] if n['type']=='Core.Graph.Invoke']==['AnimationEvents.Subscribe']*2
assert next(n for n in graph['nodes'] if n['guid']=='wait-animation')['properties']['timeoutSeconds']==15
for alias in ['WP_ReloadTactical','WP_ReloadTacticalCrouch']:
 raw=(p/('Assets/AnimationSources/Leon/Clips/'+alias+'.vclip')).read_bytes()
 h=json.loads(raw[22:22+struct.unpack_from('<I',raw,10)[0]])
 assert [(x['name'],x['time'])for x in h['events']]==[('Leon.Reload.Finished',3.25)]
lua=c.CDLL(args.lua_dll);V=c.c_void_p;I=c.c_int;S=c.c_char_p
lua.luaL_newstate.restype=V;L=lua.luaL_newstate()
lua.luaL_openlibs.argtypes=[V];lua.luaL_openlibs(L)
lua.luaL_loadstring.argtypes=[V,S];lua.lua_pcall.argtypes=[V,I,I,I]
lua.lua_tolstring.argtypes=[V,I,V];lua.lua_tolstring.restype=S;lua.lua_close.argtypes=[V]
def run(t):
 if lua.luaL_loadstring(L,t.encode()) or lua.lua_pcall(L,0,0,0):raise AssertionError(lua.lua_tolstring(L,-1,None))
def part(s,start,end):
 i=s.index(start);return s[i:s.index(end,i)]
try:
 for name,s in scripts.items():run('package.preload["'+name+'"]=function()\n'+s+'\nend')
 for name in ['leon_native_layers','leon_source_data','leon_survival_state']:
  run('package.preload["'+name+'"]=function()\n'+(p/('Scripts/'+name+'.lua')).read_text('utf-8-sig')+'\nend')
 s=scripts['leon_survival_controller'];b=(p/'Scripts/forest_lua_behaviors.lua').read_text('utf-8-sig');a=scripts['palm_performance']
 run('M={PlayerPistolController={}};Pistol=M.PlayerPistolController;state=require("leon_survival_state");character={}\n'
  +part(b,'local function action_handle_equals','local function is_action_active')
  +part(b,'function M.PlayerPistolController:ensure_pistol_subscription','function M.PlayerPistolController:activate_pistol_action')
  +part(s,'local function begin_weapon_action','local function curve')
  +part(s,'function Pistol:interrupt_reload_for_full_body','function Pistol:try_reload')
  +part(s,'function Pistol:on_pistol_action_ended','function Pistol:update_pistol_input')
  +'\nstartBusy=begin_weapon_action\n'+ 'C={}\n'+part(a,'local function ownsAttack','function C:resume_hunt')+'\ntaken=interrupt_taken_reload\nfunction C:pending()\n'
  +part(a,' if self.pendingLowHit then',' S.time=S.time+dt;S.clock=S.clock+dt')+'\nend')
 run(Path(__file__).with_name('reload_interrupt_contract.lua').read_text('utf-8-sig'))
 # Lua contract also asserts transition completion. Get its measured times.
 assert lua.luaL_loadstring(L,b'return report')==0 and lua.lua_pcall(L,0,1,0)==0
 rates=lua.lua_tolstring(L,-1,None).decode()
finally:lua.lua_close(L)
print(json.dumps(dict(manifestSHA256=sha((d/'freeze.json').read_bytes()),matchingFiles=3,graphBoundary='two animation subscriptions, 3.25 s marker, unchanged 15 s timeout, no commit/cancel resource operations',nativeLayerSeconds=rates,ownerChecks=['confirmed hit and duplicate','deferred low hit','death fallback','accepted full-body slot','rejected/queued slot','wrong host','shot protected','duplicate hit/death','stale generation','matching ended','normal completion','rejected cancel retains ownership','synchronous ended','torch flag unchanged','standing/crouch native layer return'],native=False)))
