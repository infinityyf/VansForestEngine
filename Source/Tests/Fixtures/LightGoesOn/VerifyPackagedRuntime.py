"""Native packaged render/profile/exit acceptance, including GPU query-pool cleanup."""
import argparse, json, os, subprocess, hashlib
from pathlib import Path

p=argparse.ArgumentParser()
for name in ("package", "output", "snapshot", "contracts"):
    p.add_argument("--"+name, type=Path, required=True)
args=p.parse_args()
package=args.package.resolve()
output=args.output.resolve()
output.mkdir(parents=True,exist_ok=False)
launcher=package/'Binaries/Windows/ForestGameLauncher.exe'
content=package/'Content'
frozen=args.snapshot.resolve()/'Content'
manifest=json.loads((content/'ForestPackage.json').read_bytes())
if manifest['contentArchive'] != 'Resources.fpak':
    raise ValueError("Unexpected package archive")
entry='Scenes/LightGoesOn.json'
with (content/manifest['contentArchive']).open('rb') as packed:
    packed.seek(-8, 2)
    if int.from_bytes(packed.read(8), 'little') != manifest['archiveIndexHash']:
        raise ValueError("Mismatched package index")
if dict(manifest,archiveIndexHash=0) != json.loads((frozen/'ForestPackage.json').read_bytes()) or manifest['scene'] != entry:
    raise ValueError("Expected the matching frozen LightGoesOn package")
with (output/'packed-read.log').open('wb') as log:
    subprocess.run([args.contracts.resolve(),'--io-package',content/'Resources.fpak',entry,frozen/entry],
                   cwd=output,stdout=log,stderr=subprocess.STDOUT,check=True,timeout=180)
env={k:v for k,v in os.environ.items()if not k.startswith('FORESTENGINE_')}
env.pop('VK_LOADER_LAYERS_DISABLE',None)
layer=output/"validation.log"
(output/"vk_layer_settings.txt").write_text(
    "khronos_validation.debug_action = VK_DBG_LAYER_ACTION_LOG_MSG\n"
    "khronos_validation.report_flags = error,warn,perf\n"
    f"khronos_validation.log_filename = {layer.as_posix()}\n", encoding="utf8")
env.update(VK_LAYER_SETTINGS_PATH=str(output),VK_INSTANCE_LAYERS='VK_LAYER_KHRONOS_validation',FORESTENGINE_GPU_PROFILE_DUMP_DIR=str(output/'profile'),
    FORESTENGINE_GPU_PROFILE_FIXED_WINDOW='1',FORESTENGINE_GPU_PROFILE_MEASUREMENT_FRAMES='32',
    FORESTENGINE_GPU_PROFILE_CAPTURE_DISPLAY='1',FORESTENGINE_GPU_PROFILE_EXIT_AFTER_DUMP='1')
with (output/'runtime.log').open('w',encoding='utf-8')as log:
    run=subprocess.run([str(launcher),'--width','1600','--height','900','--max-frames','10000'],cwd=package,env=env,stdout=log,stderr=subprocess.STDOUT,timeout=300)
text=(output/'runtime.log').read_text('utf-8',errors='replace')
display=output/'profile/final_display.png';trace=output/'profile/profiler_trace.json'
native=layer.read_text('utf8', errors='replace') if layer.is_file() else ''
checks=dict(layerLog=layer.is_file(),exitCode=run.returncode,renderLoop='Runtime handoff reached render-loop stage.'in text,
    validationErrors=(text+native).count('Validation Error:'),vulkanVUIDs=(text+native).count('VUID-'),engineErrors=text.count('[ERROR]'),
    displayCaptured=display.is_file(),profileTraceSaved=trace.is_file(),vmaAllocationsZero='allocations=0 allocBytes=0'in text,
    sceneSHA256=hashlib.sha256((frozen/entry).read_bytes()).hexdigest(),
    runtimeSHA256=hashlib.sha256((launcher.parent/'ForestRuntime.dll').read_bytes()).hexdigest())
passed=checks['layerLog'] and checks['exitCode']==0 and checks['renderLoop']and checks['validationErrors']==0 and checks['vulkanVUIDs']==0 and checks['engineErrors']==0 and checks['displayCaptured']and checks['profileTraceSaved']and checks['vmaAllocationsZero']
report=dict(status='PASS'if passed else'FAIL',scope='Packaged startup, native display/profile capture after warmup, automatic normal exit; not a continuous encounter playthrough',checks=checks)
(output/'result.json').write_text(json.dumps(report,indent=2),encoding='utf-8');print(json.dumps(report));raise SystemExit(0 if passed else 1)
