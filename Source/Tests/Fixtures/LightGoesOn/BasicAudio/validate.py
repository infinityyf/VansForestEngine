"""Validate basic-audio configuration closure, preserved animation payloads and documentation."""
from pathlib import Path
import argparse,json,hashlib,struct,base64,difflib,re,subprocess,csv
from urllib.parse import unquote
root=Path('D:/WorkSpace/ForestEngine')
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def main():
 a=argparse.ArgumentParser();a.add_argument('--project',type=Path,required=True);a.add_argument('--output',type=Path,required=True);a=a.parse_args();p=a.project.resolve();out=a.output.resolve();out.mkdir(parents=True,exist_ok=True)
 assert root/'EngineDoc/07_Evidence'in out.parents
 if not(out/'validation.json').exists():(out/'validation.json').write_text('{}',encoding='utf-8')
 errors=[];scene=json.loads((p/'Scenes/LightGoesOn.json').read_text('utf-8-sig'));old=json.loads((out/'Before/Scenes/LightGoesOn.json').read_text('utf-8-sig'));byid={x['id']:x for x in scene['entities']}
 assert len(byid)==len(scene['entities'])
 for e in old['entities']:
  now=byid[e['id']];assert e['name']==now['name']and e['parent']==now['parent']
  components={x['id']:x for x in now['components']}
  for c in e['components']:
   current=json.loads(json.dumps(components[c['id']]))
   if c['type']=='Script'and c['data'].get('entry')=='LeonPistol':
    current['data']['fields'].pop('flashlightOnSound');current['data']['fields'].pop('flashlightOffSound')
   if current!=c:errors.append('Existing component changed outside audio scope: '+e['name']+'/'+c['id'])
 assets=json.loads((out/'assets.json').read_text('utf-8'))['files'];known={};waves=[]
 for f in (p/'Assets').rglob('*.wav.meta'):
  m=json.loads(f.read_text('utf-8-sig'));known[m['guid']]=str(f)
 for x in assets:
  f=p/x['path'];m=json.loads(Path(str(f)+'.meta').read_text('utf-8-sig'));assert m['guid']==x['guid']and sha(f)==x['sha256'];assert m['settings']['bus']in json.loads((p/'ProjectSettings/AudioMix.json').read_text('utf-8'))['buses']
  import wave
  with wave.open(str(f))as w:
   assert w.getframerate()==48000 and w.getsampwidth()==2;assert w.getnchannels()==(1 if m['settings']['spatial']else 2)
   waves.append(dict(path=x['path'],channels=w.getnchannels(),duration=w.getnframes()/w.getframerate()))
 refs=[]
 for e in scene['entities']:
  for c in e['components']:
   if c['type']=='Audio':refs.append(c['data']['source']['guid'])
   if c['type']=='Script':
    for v in c['data'].get('fields',{}).values():
     if isinstance(v,dict)and v.get('domain')=='ProjectAsset'and v.get('assetType')=='audio':refs.append(v['guid'])
 assert all(x in known for x in refs)
 headers=json.loads((out/'clip_headers_before.json').read_text('utf-8'));events=0
 first={x['path']:x for x in json.loads((out/'clip_events.json').read_text('utf-8'))['clips']}
 for rel,encoded in headers.items():
  raw=(p/rel).read_bytes();n=struct.unpack_from('<I',raw,10)[0];h=json.loads(raw[22:22+n]);original=base64.b64decode(encoded);oldh=json.loads(original[22:]);newEvents=h.pop('events');oldh.pop('events',None)
  assert h==oldh,rel+' changed non-event header fields';assert hashlib.sha256(raw[22+n:]).hexdigest()==first[rel]['payloadSHA256']
  steps=[v for v in newEvents if v['name'].startswith('LGO.Foot.')];assert all(v['payload']=={'type':'string','value':Path(rel).stem}for v in steps)
  assert all(0<=v['time']<=h['duration']for v in newEvents);events+=len(steps)
 lua=root/'.scratch/FixtureArea263/lua.exe';test=subprocess.run([str(lua),str(Path(__file__).with_name('contract.lua'))],capture_output=True,text=True);(out/'lua_contract.log').write_text(test.stdout+test.stderr,encoding='utf-8');assert test.returncode==0
 original=(out/'Before/Scripts/leon_survival_controller.lua').read_text('utf-8-sig').splitlines();current=(p/'Scripts/leon_survival_controller.lua').read_text('utf-8-sig').splitlines();(out/'controller.diff').write_text('\n'.join(difflib.unified_diff(original,current,fromfile='before',tofile='after'))+'\n',encoding='utf-8')
 assert json.loads((p/'ForestProject.json').read_text('utf-8-sig'))['defaultScene']=='Scenes/LightGoesOn.json';assert not(p/'Scripts/_basic_audio_verification.lua').exists();assert not(p/'Scenes/_BasicAudio_Verification.json').exists()
 pages=[p/'Docs/基础音效.md',root/'EngineDoc/04_RefactorAndOptimization/Audio/灯火如常_基础音效配置接入与原生验证_20261206.md',out/'README.md'];links=0
 for page in pages:
  for m in re.finditer(r'!?\[[^\]\n]*\]\((<[^>\n]+>|[^\s)]+)\)',page.read_text('utf-8-sig')):
   url=m[1].strip('<>')
   if url.startswith(('http:','https:','#','codex:')):continue
   target=unquote(url.split('#',1)[0]);links+=1
   if target and not(page.parent/target).resolve().exists():errors.append('Broken link: '+str(page)+' '+target)
 policy=subprocess.run(['python',str(root/'ForestEngine/ForestEngine/Tools/Documentation/CheckEngineDocPolicy.py')],capture_output=True,text=True,encoding='utf-8',errors='replace');(out/'documentation_policy.log').write_text(policy.stdout+policy.stderr,encoding='utf-8');assert policy.returncode==0
 result=dict(date='2026-12-06',type='Configuration and source preservation validation',status='PASS'if not errors else'FAIL',errors=errors,newAudioAssets=len(assets),productionWavAssets=len(known),resolvedAudioReferences=len(refs),sceneEntities=len(scene['entities']),newEntities=len(scene['entities'])-len(old['entities']),preservedClipPayloads=len(headers),footContactEvents=events,luaBoundaryContract='PASS',localLinksChecked=links,documentationPolicy='PASS',defaultEntryRestored=True,temporaryDriverRemoved=True,sceneSHA256=sha(p/'Scenes/LightGoesOn.json'),waves=waves,scope='Configuration closure, retained payloads and listed native receipts only; no full acoustic/art/performance acceptance')
 (out/'validation.json').write_text(json.dumps(result,ensure_ascii=False,indent=2),encoding='utf-8');print(json.dumps({k:v for k,v in result.items()if k!='waves'},ensure_ascii=False));assert not errors
if __name__=='__main__':main()
