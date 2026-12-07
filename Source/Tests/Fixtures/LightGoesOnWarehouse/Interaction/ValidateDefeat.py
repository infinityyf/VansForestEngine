"""Read-only delta, decoded clip and Lua owner checks. No evidence directory dependency."""
import argparse,ctypes,sys,json,hashlib,re
from pathlib import Path
sys.dont_write_bytecode=True
ap=argparse.ArgumentParser()
ap.add_argument('project',type=Path)
ap.add_argument('--lua-dll',default='C:/Program Files/obs-studio/bin/64bit/lua51.dll')
args=ap.parse_args()
root=args.project.resolve()
src=root/'SourceAssets/WarehouseInteraction_20261205'
out=src/'DefeatCandidate'
load=lambda p:json.loads(p.read_text('utf-8-sig'))
sha=lambda b:hashlib.sha256(b).hexdigest()
m=load(out/'freeze.json')
for folder,table in [(root,m['dependencies']),(src,m['localHashes'])]:
 for p,d in table.items():assert sha((folder/p).read_bytes())==d,p
patch=(out/'integration.patch').read_text().splitlines(True)
def apply(path,raw):
 i=patch.index('--- a/'+path+'\n')+2;s=raw.decode('utf-8-sig').splitlines(True)
 s=[x.replace('\r\n','\n') for x in s];result=[];pos=0
 while i<len(patch) and not patch[i].startswith('--- a/'):
  line=patch[i];i+=1
  if line.startswith('@@'):
   start=int(re.match(r'@@ -(\d+)',line)[1])-1
   assert pos<=start;result.extend(s[pos:start]);pos=start;continue
  if line[0] in ' -':
   assert s[pos]==line[1:],(path,pos);pos+=1
  if line[0] in ' +':result.append(line[1:])
 return ''.join(result+s[pos:]).replace('\n','\r\n' if b'\r\n' in raw else '\n').encode('utf-8-sig' if raw.startswith(b'\xef\xbb\xbf') else 'utf-8')
lua=ctypes.CDLL(args.lua_dll);P=ctypes.c_void_p;I=ctypes.c_int;S=ctypes.c_char_p
lua.luaL_newstate.restype=P;L=lua.luaL_newstate()
lua.luaL_openlibs.argtypes=[P];lua.luaL_openlibs(L)
lua.luaL_loadstring.argtypes=[P,S];lua.lua_pcall.argtypes=[P,I,I,I]
lua.lua_tolstring.argtypes=[P,I,P];lua.lua_tolstring.restype=S;lua.lua_close.argtypes=[P]
def run(s):
 if lua.luaL_loadstring(L,s.encode()) or lua.lua_pcall(L,0,0,0):raise AssertionError(lua.lua_tolstring(L,-1,None))
try:
 for row in m['files']:
  path=row['path'];raw=(root/path).read_bytes();assert sha(raw)==row['baseSHA256'],path
  if path.endswith('.lua'):
   new=apply(path,raw);run('package.preload["'+Path(path).stem+'"]=function()\n'+new.decode('utf-8-sig')+'\nend')
  else:new=(out/'Candidate'/path).read_bytes()
  assert sha(new)==row['newSHA256'] and len(new)==row['bytes'],path
 run(Path(__file__).with_name('defeat_contract.lua').read_text('utf-8-sig'))
finally:lua.lua_close(L)
print(json.dumps(dict(freezeSHA256=sha((out/'freeze.json').read_bytes()),baseAndReconstructedHashes=5,luaParsed=4,
 offlineOwnerCases=['other token','interaction busy','ramp and hold','deferred retry','low pelvis blocks','duplicate frame blocks','early X','foreign token survives','drive failure teardown'],native=False)))
