"""Bounded candidate data/logic checks; never launches Editor or writes production."""
from pathlib import Path
import argparse, array, hashlib, json, subprocess, wave

a=argparse.ArgumentParser()
a.add_argument('--author-root',type=Path,required=True)
a.add_argument('--lua',type=Path,required=True)
a.add_argument('--output',type=Path,required=True)
args=a.parse_args();root=args.author_root;candidate=root/'Candidate'
def read(p):return json.loads(p.read_text('utf-8-sig'))
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
base=read(root/'author_baseline.json')['postProcess']
profiles=[];timelines=[];audio=[]
for p in sorted((candidate/'PostProcess').glob('*.pprofile')):
    v=read(p)
    assert v['exposure']==base['exposure'] and v['toneMapping']==base['toneMapping'],p
    assert not any(v[k]['enable'] for k in ['dof','motionBlur','chromaticAberration']),p
    profiles.append(str(p))
for p in sorted((candidate/'Cinematics').glob('*.vtimeline')):
    v=read(p);end=v['durationTicks'];seen=set()
    assert end>0 and v['playbackRange']['endTick']==end
    for t in v['tracks']:
        assert t['type'] in ['Timeline.CameraCut','Timeline.CameraProperty'],(p,t['type'])
        assert t['id'] not in seen,(p,t['id']);seen.add(t['id'])
        for s in t['sections']:
            assert s['id'] not in seen,(p,s['id']);seen.add(s['id'])
            assert s['startTick']>=0 and s['durationTicks']>0 and s['startTick']+s['durationTicks']<=end,p
    timelines.append(dict(path=str(p),duration=end/60000,trackCount=len(v['tracks'])))
for p in sorted((candidate/'Audio').glob('*.wav')):
    with wave.open(str(p),'rb') as f:
        assert (f.getnchannels(),f.getsampwidth(),f.getframerate())==(1,2,48000),p
        frames=f.getnframes();pcm=array.array('h',f.readframes(frames))
    peak=max(abs(x) for x in pcm);assert 0<peak<32767,p
    audio.append(dict(path=str(p),frames=frames,peak=peak))
assert (len(profiles),len(timelines),len(audio))==(5,8,7)
manifest=read(root/'candidate_manifest.json')
for item in manifest['files']:
    p=Path(item['path']);assert p.stat().st_size==item['bytes'] and sha(p)==item['sha256'],p
fixture=Path(__file__).with_name('offline_candidate_check.lua')
run=subprocess.run([str(args.lua),str(fixture),str(candidate)],text=True,capture_output=True)
assert run.returncode==0,run.stdout+run.stderr
contracts=[line[9:] for line in run.stdout.splitlines() if line.startswith('CONTRACT ')]
assert len(contracts)==21,run.stdout
gates=read(root/'handoff_native_gates.json')
assert gates['gateCount']==len(gates['gates'])==12 and gates['nativePassed']==0
lua_parse=[]
for p in sorted(candidate.glob('*.lua'))+[Path(__file__).with_name('native_route.lua')]:
    parsed=subprocess.run([str(args.lua),'-e',"assert(load(io.read('*a'),'candidate','t'))"],input=p.read_text('utf-8'),text=True,encoding='utf-8',capture_output=True)
    assert parsed.returncode==0,(str(p),parsed.stderr)
    lua_parse.append(str(p))
delta=read(candidate/'SceneDelta.json');ids=set()
for op in delta['operations']:
    e=op['value'];assert op['expectedEntityAbsent']==e['id'] and e['id'] not in ids;ids.add(e['id'])
    for c in e['components']:assert c['id'] not in ids;ids.add(c['id'])
for item in read(candidate/'PublicationMap.json')['files']:
    assert sha(Path(item['source']))==item['sha256'],item['source']
result=dict(date='2026-12-05',type='Offline candidate validation receipt',status='PASS_OFFLINE_DATA_AND_MOCKED_LOGIC_ONLY',
    scope='Candidate JSON/ranges, existing Lua5.4.8 loadfile and mocked lifecycle contracts. No native physics, engine API, C++ profile codec, auditory or gameplay acceptance.',
    sceneBaseline=manifest['sceneBaseline'],profiles=profiles,timelines=timelines,audio=audio,
    lua=dict(executable=str(args.lua),sha256=sha(args.lua),fixture=str(fixture),fixtureSha256=sha(fixture),exitCode=run.returncode,stdout=run.stdout,contracts=contracts,parsedConcreteModulesAndRoute=lua_parse),
    native=dict(executed=False,gateCount=12,passed=0),manifestSha256=sha(root/'candidate_manifest.json'),supersedes='Earlier4-segment author-data-only receipt; no native gate superseded.')
args.output.parent.mkdir(parents=True,exist_ok=True)
args.output.write_text(json.dumps(result,ensure_ascii=False,indent=2)+'\n','utf-8')
print(json.dumps(dict(status=result['status'],profiles=len(profiles),timelines=len(timelines),audio=len(audio),offlineContracts=len(contracts),nativePassed=0)))
