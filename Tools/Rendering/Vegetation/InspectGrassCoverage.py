"""Export captured alpha mip chains for the grass draws with most fragment invocations.

Run with qrenderdoc --python; use FOREST_GRASS_SOURCE_ROOT, CAPTURE_FILE,
CAPTURE_OUTPUT and DRAW_REPORT (all prefixed FOREST_GRASS_).
This is a read-only replay diagnostic, not a native performance measurement.
"""
import json
import os
from pathlib import Path
import traceback

import renderdoc as rd

root = Path(os.environ['FOREST_GRASS_SOURCE_ROOT']).resolve()
output = Path(os.environ['FOREST_GRASS_CAPTURE_OUTPUT']).resolve()
assert root.parent.parent in output.parents
output.mkdir(parents=True, exist_ok=False)
report = dict(passed=False, scope='Captured alpha mip inspection; not native performance')
capture = controller = None
code = 1
try:
    draws = json.loads(Path(os.environ['FOREST_GRASS_DRAW_REPORT']).read_text())['draws']
    ranked = sorted((draw for draw in draws if draw['phase'] == 'depth'),
        key=lambda draw: draw['counters'].get('PSInvocations', 0), reverse=True)
    selected = {}
    for draw in ranked:
        identity = draw['textures']['grassAlbedo']
        if identity not in selected:
            selected[identity] = draw
        if len(selected) == 3:
            break
    capture = rd.OpenCaptureFile()
    assert capture.OpenFile(os.environ['FOREST_GRASS_CAPTURE_FILE'], '', None) == rd.ResultCode.Succeeded
    result, controller = capture.OpenCapture(rd.ReplayOptions(), None)
    assert result == rd.ResultCode.Succeeded, str(result)
    textures = {str(texture.resourceId): texture for texture in controller.GetTextures()}
    report['textures'] = []
    for identity, draw in selected.items():
        controller.SetFrameEvent(draw['eventId'], True)
        texture = textures[identity]
        item = dict(resource=identity, width=texture.width, height=texture.height,
            format=texture.format.Name(), draw=draw, mipImages=[])
        for mip in range(texture.mips):
            save = rd.TextureSave()
            save.resourceId = texture.resourceId
            save.mip = mip
            save.slice.sliceIndex = 0
            save.destType = rd.FileType.PNG
            save.alpha = rd.AlphaMapping.Preserve
            name = identity.split('::')[-1] + '_mip' + str(mip) + '.png'
            assert controller.SaveTexture(save, str(output / name)), name
            item['mipImages'].append(name)
        report['textures'].append(item)
        (output / 'grass_coverage.json').write_text(json.dumps(report, indent=2))
    report['passed'] = True
    code = 0
except Exception:
    report['error'] = traceback.format_exc()
finally:
    (output / 'grass_coverage.json').write_text(json.dumps(report, indent=2))
    if controller is not None:
        controller.Shutdown()
    if capture is not None:
        capture.Shutdown()
    os._exit(code)
