"""Check the unpublished story delta in memory. Run from the project root with a Lua 5.4 executable as argv[1]."""
from pathlib import Path
import hashlib, json, math, re, struct, subprocess, sys, wave

root = Path('SourceAssets/WarehouseSequence_20261205/StoryResponse')
manifest = json.loads((root/'hashes.json').read_text(encoding='utf8'))
fixture = Path(__file__).with_name('story_response_check.lua')
patch = root/'story.patch'
def check(path, expected):
    assert hashlib.sha256(path.read_bytes()).hexdigest() == expected, path

check(patch, manifest['patch'])
check(fixture, manifest['fixture'])
check(root/'author_box.py', manifest['generator'])
subprocess.run(['git','apply','--check',str(patch)], check=True)
for name, digest in manifest['before'].items():
    check(Path(name), digest)

preload = []
for block in re.split(rb'(?m)^--- a/', patch.read_bytes())[1:]:
    name = block.splitlines()[0].decode()
    source = Path(name).read_bytes().splitlines(True)
    out, cursor = [], 0
    for part in re.split(rb'(?m)^@@ -',block)[1:]:
        header, *lines = part.splitlines(True)
        first = int(re.match(rb'\d+',header)[0])-1
        out.extend(source[cursor:first])
        cursor = first
        for line in lines:
            if line[:1] in (b' ', b'-'):
                assert source[cursor] == line[1:]
                cursor += 1
            if line[:1] in (b' ', b'+'):
                out.append(line[1:])
    content = b''.join(out + source[cursor:])
    assert hashlib.sha256(content).hexdigest() == manifest['candidate'][name]
    preload.append('package.preload.'+Path(name).stem+'=assert(load([====['+
                   content.decode() + ']====],"@'+name+'"))\n')
assert len(preload) == 6
subprocess.run([sys.argv[1],'-'],input=(''.join(preload)+fixture.read_text(encoding='utf8')).encode(),check=True)

audio = root/'WarehouseSequence_Inversion.wav'
check(audio,manifest['candidate']['Assets/Cinematics/WarehouseSequence/Audio/'+audio.name])
with wave.open(str(audio),'rb') as w:
    assert (w.getnchannels(),w.getsampwidth(),w.getframerate(),w.getnframes()) == (1,2,48000,153600)
    samples = struct.unpack('<153600h',w.readframes(w.getnframes()))
peak = max(map(abs,samples))/32768
assert 0.1 < peak < .8 and samples[0] == samples[-1] == 0
rates = []
for start in (12000,60000,108000):
    window = samples[start:start+24000]
    rates.append(2*sum(a<=0<b for a,b in zip(window,window[1:])))
assert rates == [64]*3
print('PASS hashes, patch, Lua parse and mono PCM. Peak %.2f dBFS, rising crossings per second %s' %
      (20*math.log10(peak),rates))
