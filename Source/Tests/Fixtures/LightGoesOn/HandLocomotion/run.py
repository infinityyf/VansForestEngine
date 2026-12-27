"""运行于有 .locomotion_test_copy 标记的独立副本，控制器从只读路径注入。"""
import json
import os
from pathlib import Path
import subprocess
import sys

here = Path(__file__).resolve().parent
root = Path(sys.argv[1]).resolve()
out = (root / sys.argv[2]).resolve()
if out.parent != root or not (root / '.locomotion_test_copy').is_file():
    raise ValueError('Use an isolated test copy and a new result directory')
out.mkdir()
engine = root / 'bin/ForestContractTests.exe'
source = Path(sys.argv[3]).read_text(encoding='utf8').rstrip()
assert source.endswith('return M')
render = root / 'ProjectSettings/RenderSettings.json'
settings = json.loads(render.read_bytes())
settings['outputResolution'].update(width=1280, height=720)
settings['upscaler'].update(backend='Off', quality='NativeAA')
render.write_text(json.dumps(settings), encoding='utf8')
scene = json.loads((root / 'Scenes/LightGoesOn.json').read_bytes())
scene['settings']['postProcess']['exposure']['exposureCompensation'] = 3.7
(root / 'Scenes/Verification.json').write_text(json.dumps(scene, ensure_ascii=False), encoding='utf8')
driver = (here / 'hands.lua').read_text(encoding='utf8')
(root / 'Scripts/leon_survival_controller.lua').write_text(
    source.removesuffix('return M') + '\n' + driver, encoding='utf8')
with (out / 'run.log').open('wb') as log:
    subprocess.run([engine, '--light-goes-on-locomotion-gpu', root, out],
                   cwd=root, stdout=log, stderr=subprocess.STDOUT, check=True, timeout=600,
                   creationflags=subprocess.CREATE_NO_WINDOW,
                   env=dict(os.environ, VK_INSTANCE_LAYERS='VK_LAYER_KHRONOS_validation', ALSOFT_DRIVERS='null'))
print('Captured', out.name, len(list((out / 'frames').glob('*.ppm'))))
