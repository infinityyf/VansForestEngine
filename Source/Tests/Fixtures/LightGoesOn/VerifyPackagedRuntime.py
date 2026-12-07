"""Native packaged render/profile/exit acceptance, including GPU query-pool cleanup."""
import argparse, json, os, subprocess, hashlib
from pathlib import Path

p=argparse.ArgumentParser();p.add_argument('--package',type=Path,required=True);p.add_argument('--output',type=Path,required=True);args=p.parse_args()
package=args.package.resolve();output=args.output.resolve();output.mkdir(parents=True,exist_ok=False)
launcher=package/'Binaries/Windows/ForestGameLauncher.exe'
env={k:v for k,v in os.environ.items()if not k.startswith('FORESTENGINE_')}
env.pop('VK_LOADER_LAYERS_DISABLE',None)
env.update(VK_INSTANCE_LAYERS='VK_LAYER_KHRONOS_validation',FORESTENGINE_GPU_PROFILE_DUMP_DIR=str(output/'profile'),
    FORESTENGINE_GPU_PROFILE_FIXED_WINDOW='1',FORESTENGINE_GPU_PROFILE_MEASUREMENT_FRAMES='32',
    FORESTENGINE_GPU_PROFILE_CAPTURE_DISPLAY='1',FORESTENGINE_GPU_PROFILE_EXIT_AFTER_DUMP='1')
with (output/'runtime.log').open('w',encoding='utf-8')as log:
    run=subprocess.run([str(launcher),'--width','1600','--height','900','--max-frames','10000'],cwd=package,env=env,stdout=log,stderr=subprocess.STDOUT,timeout=300)
text=(output/'runtime.log').read_text('utf-8',errors='replace')
display=output/'profile/final_display.png';trace=output/'profile/profiler_trace.json'
checks=dict(exitCode=run.returncode,renderLoop='Runtime handoff reached render-loop stage.'in text,
    validationErrors=text.count('Validation Error:'),vulkanVUIDs=text.count('VUID-'),engineErrors=text.count('[ERROR]'),
    displayCaptured=display.is_file(),profileTraceSaved=trace.is_file(),vmaAllocationsZero='allocations=0 allocBytes=0'in text,
    sceneSHA256=hashlib.sha256((package/'Content/Scenes/LightGoesOn.json').read_bytes()).hexdigest(),
    runtimeSHA256=hashlib.sha256((launcher.parent/'ForestRuntime.dll').read_bytes()).hexdigest())
passed=checks['exitCode']==0 and checks['renderLoop']and checks['validationErrors']==0 and checks['vulkanVUIDs']==0 and checks['engineErrors']==0 and checks['displayCaptured']and checks['profileTraceSaved']and checks['vmaAllocationsZero']
report=dict(status='PASS'if passed else'FAIL',scope='Packaged startup, native display/profile capture after warmup, automatic normal exit; not a continuous encounter playthrough',checks=checks)
(output/'result.json').write_text(json.dumps(report,indent=2),encoding='utf-8');print(json.dumps(report));raise SystemExit(0 if passed else 1)
