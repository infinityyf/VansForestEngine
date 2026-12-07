"""Apply both review diffs in memory and exercise the candidate Lua paths."""
import argparse,ctypes,hashlib,json,re
from pathlib import Path
ap=argparse.ArgumentParser()
ap.add_argument('project',type=Path)
ap.add_argument('--lua-dll',default='C:/Program Files/obs-studio/bin/64bit/lua51.dll')
args=ap.parse_args();root=args.project.resolve()
src=root/'SourceAssets/WarehouseInteraction_20261205'
low=src/'CrouchDefeatCandidate';stand=src/'DefeatCandidate'
load=lambda p:json.loads(p.read_text('utf-8-sig'))
sha=lambda b:hashlib.sha256(b).hexdigest()
manifest=load(low/'freeze.json')
assert sha((stand/'freeze.json').read_bytes())==manifest['prerequisiteStandingManifestSHA256']
for folder,key in [(src,'sourceHashes'),(root,'dependencies')]:
 for path,digest in manifest[key].items():assert sha((folder/path).read_bytes())==digest,path
def apply(path,raw,patch):
 i=patch.index('--- a/'+path+'\n')+2;lines=raw.decode('utf-8-sig').replace('\r\n','\n').splitlines(True);result=[];pos=0
 while i<len(patch) and not patch[i].startswith('--- a/'):
  line=patch[i];i+=1
  if line.startswith('@@'):
   start=int(re.match(r'@@ -(\d+)',line)[1])-1
   assert pos<=start;result.extend(lines[pos:start]);pos=start;continue
  if line[0] in ' -':
   assert lines[pos]==line[1:],(path,pos);pos+=1
  if line[0] in ' +':result.append(line[1:])
 return ''.join(result+lines[pos:]).replace('\n','\r\n' if b'\r\n' in raw else '\n').encode('utf-8-sig' if raw.startswith(b'\xef\xbb\xbf') else 'utf8')
files={}
for folder,diff in [(stand,'integration.patch'),(low,'increment.patch')]:
 patch=(folder/diff).read_text().splitlines(True)
 for r in load(folder/'freeze.json')['files']:
  p=r['path'];old=files.get(p)
  if old is None and (root/p).exists():old=(root/p).read_bytes()
  if old and sha(old)==r['newSHA256']:new=old
  else:
   assert (sha(old) if old else None)==r['baseSHA256'],p
   new=(folder/'Candidate'/p).read_bytes() if '.vclip' in p else apply(p,old,patch)
  assert sha(new)==r['newSHA256'] and len(new)==r['bytes'],p
  files[p]=new
lua=ctypes.CDLL(args.lua_dll);P=ctypes.c_void_p;I=ctypes.c_int;S=ctypes.c_char_p
lua.luaL_newstate.restype=P;L=lua.luaL_newstate()
lua.luaL_openlibs.argtypes=[P];lua.luaL_openlibs(L)
lua.luaL_loadstring.argtypes=[P,S];lua.lua_pcall.argtypes=[P,I,I,I]
lua.lua_tolstring.argtypes=[P,I,P];lua.lua_tolstring.restype=S;lua.lua_close.argtypes=[P]
def run(s):
 if lua.luaL_loadstring(L,s.encode()) or lua.lua_pcall(L,0,0,0):raise AssertionError(lua.lua_tolstring(L,-1,None))
try:
 for path,data in files.items():
  if path.endswith('.lua'):run('package.preload["'+Path(path).stem+'"]=function()\n'+data.decode('utf-8-sig')+'\nend')
 move=files['Scripts/leon_survival_controller.lua'].decode('utf-8-sig')
 run('M={LeonMove={}}\n'+move[move.index('function M.LeonMove:drive_warehouse_approach'):move.index('function M.LeonMove:end_quick_turn')])
 enemy=files['Scripts/palm_performance.lua'].decode('utf-8-sig')
 run('function checkpoint(self)\n'+enemy[enemy.index("  for _,name in ipairs({'enemy','player'})do"):enemy.index('  S.yaw=self.checkpoint.enemy.yaw')]+'\nend')
 run('function pending(self)\n'+enemy[enemy.index(' if self.pendingLowHit then'):enemy.index(' S.time=S.time+dt;S.clock=S.clock+dt')]+'\nend')
 run(Path(__file__).with_name('crouch_defeat_contract.lua').read_text('utf-8-sig'))
finally:lua.lua_close(L)
print(json.dumps(dict(freezeSHA256=sha((low/'freeze.json').read_bytes()),incrementHashes=6,ownerChecks=['low idle','forward/back brake','ordinary stop rejects crouch','lethal/nonlethal pending reaction','hold','early X before slot','saved foot and resize','blocked clearance','wrong height','slot terminal','distinct completed frames','cold standing calibration','foreign token'],native=False)))
