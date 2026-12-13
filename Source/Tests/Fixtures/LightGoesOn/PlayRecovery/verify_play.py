"""Exercise the native Editor Play/Stop commands without desktop automation."""
from pathlib import Path
import hashlib
import json
import os
import subprocess
import sys
import time

W = Path('D:/WorkSpace/ForestEngine')
P = W / 'LightGoesOnSliceDemoProject'
E = W / 'EngineDoc/07_Evidence/Navigation/LightGoesOnPlayRecovery_20261211'
out = E / sys.argv[1]
out.mkdir(parents=True, exist_ok=False)
exe = W / 'ForestEngine/.build/cmake-win/ForestEngine/Release/ForestEditor.exe'
scene = P / 'Scenes/LightGoesOn.json'
sha = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
busy = subprocess.run(['powershell', '-NoProfile', '-Command',
    "Get-Process ForestEditor,ForestRuntime,ForestAssetTool,ForestContractTests -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Id"], capture_output=True, text=True).stdout.strip()
assert not busy, ('Leave existing native sessions untouched', busy)
env = {k: v for k, v in os.environ.items() if not k.startswith('FORESTENGINE_')}
env.update(FORESTENGINE_AUTOPEN_PROJECT=str(P), FORESTENGINE_AUTOCLOSE_SECONDS=sys.argv[2] if len(sys.argv)>2 else '150',
    FORESTENGINE_AUTOPLAY_SECONDS='6', FORESTENGINE_AUTOPLAY_PREVIEW_FRAMES='4',
    FORESTENGINE_AUTOPLAY_CYCLES='2')
before = sha(scene)
start = time.time()
with (out/'stdout.log').open('w', encoding='utf-8') as stdout, (out/'stderr.log').open('w', encoding='utf-8') as stderr:
    proc = subprocess.Popen([str(exe)], cwd=exe.parent, env=env, stdout=stdout, stderr=stderr, creationflags=subprocess.CREATE_NO_WINDOW)
    (out/'launch.json').write_text(json.dumps(dict(pid=proc.pid, sceneSHA256=before, exeSHA256=sha(exe), env={k:v for k,v in env.items() if k.startswith('FORESTENGINE_')}), indent=2), 'utf-8')
    print('NATIVE_PLAY_STARTED', proc.pid, flush=True)
    code = proc.wait(timeout=210)
log = (out/'stdout.log').read_text('utf-8', errors='replace')
logger = exe.parent/'LOG/ForestEngine.log'
if logger.exists():
    (out/'ForestEngine.log').write_bytes(logger.read_bytes())
confirmed = [line for line in log.splitlines() if '[Editor] Automation Play confirmed:' in line]
completed = [line for line in log.splitlines() if '[Editor] Automation Play first completed Editor frame:' in line]
stopped = [line for line in log.splitlines() if '[Editor] Automation Stop requested;' in line]
errors = [line for line in log.splitlines() if '[ERROR]' in line]
result = dict(exitCode=code, elapsedSeconds=time.time()-start, sceneBefore=before, sceneAfter=sha(scene),
    confirmed=confirmed, completed=completed, stopped=stopped, errors=errors,
    success=code==0 and before==sha(scene) and len(confirmed)==2 and len(completed)==2 and len(stopped)==1 and not errors)
(out/'result.json').write_text(json.dumps(result, ensure_ascii=False, indent=2), 'utf-8')
print(json.dumps(result, ensure_ascii=False), flush=True)
if 'Baseline' not in sys.argv[1]:
    assert result['success'], 'Native Play/Stop verification failed; inspect preserved evidence'
