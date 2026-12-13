"""只读回放真实场景，比较玻璃 Capture 候选的记录、分层状态及最终画面。

由 qrenderdoc --python 运行；使用 TRANSPARENCY_AUDIT_SOURCE_ROOT、
TRANSPARENCY_CAPTURE_FILE、TRANSPARENCY_AUDIT_OUTPUT、GLASS_CANDIDATE_SPV。
不改变场景、材质、预算或正在运行的编辑器。
"""
import hashlib, json, math, os, struct, sys, traceback
from pathlib import Path
import renderdoc as rd

root = Path(os.environ['TRANSPARENCY_AUDIT_SOURCE_ROOT'])
out = Path(os.environ['TRANSPARENCY_AUDIT_OUTPUT'])
out.mkdir(parents=True, exist_ok=True)
sys.path.insert(0, str(root / 'Tools/Rendering/TransparencyCapture'))
from CaptureOutput import pipeline_bindings

report = dict(passed=False, scope='Frozen native frame; actual glass layers and candidate shader replay')
capture = controller = None
targets, replaced = [], []

def flatten(actions):
    return [item for action in actions for item in [action] + flatten(action.children)]

def bound(stage):
    pipe = controller.GetPipelineState()
    reflection = pipe.GetShaderReflection(stage)
    items = {}
    for definitions, used in [(reflection.readOnlyResources, pipe.GetReadOnlyResources(stage)),
                              (reflection.readWriteResources, pipe.GetReadWriteResources(stage))]:
        for item in used:
            if item.access.index < len(definitions):
                items[definitions[item.access.index].name] = item.descriptor
    return pipe, items

def resource(items, name):
    return next(v.resource for k, v in items.items() if name.lower() in k.lower())

def snapshot(event):
    controller.SetFrameEvent(event, True)
    _, items = bound(rd.ShaderStage.Compute)
    data = bytes(controller.GetBufferData(resource(items, 'Metadata'), 0, 0))
    words = struct.unpack('<' + 'I' * (len(data) // 4), data)
    f = words[:24]
    stats = words[f[7]:f[7]+8]
    bad_payloads = []
    if os.environ.get('GLASS_DUMP_BAD_PAYLOADS') == '1' and f[15]:
        payload_count = min(words[f[15]-1], f[19])
        for index in range(payload_count):
            payload = struct.unpack_from('<16f', data, (f[15]+index*16)*4)
            if any(not math.isfinite(value) for value in payload):
                bad_payloads.append(dict(index=index, values=[v if math.isfinite(v) else str(v) for v in payload]))
    assert f[12] == 0, 'Use a resident/window frame for this diagnostic; peeling needs per-peel snapshots'
    pixels = f[5] // 3
    packed = bool(f[10] & 0x80000000)
    keys = b'' if packed else bytes(controller.GetBufferData(resource(items, 'FrontKeys'), 0, f[5]*8))
    pages = {p for p in words[24:24+f[3]] if p < f[4]}
    slots, layers = [], {}
    for page in pages:
        for dense in range(page*256, (page+1)*256):
            selected = []
            if not packed:
                for rank in range(3):
                    if struct.unpack_from('<I', keys, (dense*3+rank)*8)[0] == 0xffffffff:
                        break
                    selected.append(dense*3+rank)
            count, offset = words[f[11]+dense], words[f[11]+pixels+dense]
            selected.extend(range((0 if packed else f[5])+offset, (0 if packed else f[5])+offset+count))
            slots.extend((dense, slot) for slot in selected)
            layers[len(selected)] = layers.get(len(selected), 0)+1
    raw = bytes(controller.GetBufferData(resource(items, 'SurfaceRecords'), 0,
                (max(slot for _, slot in slots)+1)*48))
    records = {}
    for dense, slot in slots:
        r = struct.unpack_from('<12I', raw, slot*48)
        if not r[2] & 0x04000000:
            continue
        color = (*struct.unpack('<2e', struct.pack('<I', r[4])), struct.unpack('<2e', struct.pack('<I', r[5]))[0])
        coverage = struct.unpack('<2e', struct.pack('<I', r[5]))[1]
        blend_alpha = struct.unpack('<2e', struct.pack('<I', r[7]))[1]
        records[(dense, r[0], r[1])] = (coverage, blend_alpha, color)
    values = [v[0] for v in records.values()]
    assert values and all(math.isfinite(v) and 0 <= v <= 1 for v in values)
    return records, dict(frame=list(f), stats=list(stats), layerHistogram=layers, queryRecords=len(values),
        coverageMinimum=min(values), coverageMaximum=max(values), partialCoverage=sum(0 < v < 1 for v in values),
        badPayloads=bad_payloads[:16])

def save_display(event, name):
    controller.SetFrameEvent(event, True)
    pipe = controller.GetPipelineState()
    target = pipe.GetOutputTargets()[0].resource
    raw = bytes(controller.GetTextureData(target, rd.Subresource()))
    save = rd.TextureSave()
    save.resourceId = target
    save.destType = rd.FileType.PNG
    save.mip = 0
    save.slice.sliceIndex = 0
    assert controller.SaveTexture(save, str(out / (name+'.png')))
    return raw

try:
    capture = rd.OpenCaptureFile()
    assert capture.OpenFile(os.environ['TRANSPARENCY_CAPTURE_FILE'], '', None) == rd.ResultCode.Succeeded
    status, controller = capture.OpenCapture(rd.ReplayOptions(), None)
    assert status == rd.ResultCode.Succeeded, str(status)
    actions = flatten(controller.GetRootActions())
    keys, metadata = pipeline_bindings(controller, rd, actions)
    capture_keys = {key for key, info in metadata['graphics'].items()
        if 'opaqueSceneColor' in info['readonly'] and any('surfacerecords' in n.lower() for n in info['readwrite'])}
    resolve_keys = {key for key, info in metadata['compute'].items()
        if 'transparencySceneColor' in info['readonly'] | info['readwrite']
        and any('surfacerecords' in n.lower() for n in info['readwrite'] | info['readonly'])}
    display_keys = {key for key, info in metadata['graphics'].items()
        if {'colorInput', 'bloomResult'} <= info['readonly']}
    resolves = [a.eventId for a in actions if keys['compute'].get(a.eventId) in resolve_keys]
    displays = [a.eventId for a in actions if keys['graphics'].get(a.eventId) in display_keys]
    assert capture_keys and resolves and displays, 'Missing real glass capture/resolve/display chain'
    event, display = resolves[-1], displays[-1]
    before, report['before'] = snapshot(event)
    image_before = save_display(display, 'Before')
    source = Path(os.environ['GLASS_CANDIDATE_SPV']).read_bytes()
    shader, messages = controller.BuildTargetShader('main', rd.ShaderEncoding.SPIRV, source,
        rd.ShaderCompileFlags(), rd.ShaderStage.Fragment)
    assert shader != rd.ResourceId.Null(), messages
    targets.append(shader)
    for key in capture_keys:
        original = metadata['graphics'][key]['shader']
        controller.ReplaceResource(original, shader)
        replaced.append(original)
    after, report['after'] = snapshot(event)
    image_after = save_display(display, 'Candidate')
    common = before.keys() & after.keys()
    report.update(recordIdentityUnchanged=before.keys() == after.keys(),
        changedCoverage=sum(before[k][0] != after[k][0] for k in common),
        changedDisplayPixels=sum(image_before[i:i+8] != image_after[i:i+8] for i in range(0,len(image_before),8)),
        candidateSha256=hashlib.sha256(source).hexdigest(), capturePrograms=len(capture_keys),
        resolveEvent=event, displayEvent=display,
        beforeDisplaySha256=hashlib.sha256(image_before).hexdigest(),
        afterDisplaySha256=hashlib.sha256(image_after).hexdigest(), passed=True)
    report['candidateCaptureValid'] = all(report['after']['stats'][i] == 0 for i in (1,2,6,7))
    if os.environ.get('GLASS_REQUIRE_VALID_CAPTURE') == '1':
        assert report['candidateCaptureValid'], report['after']['stats']
        assert report['after']['stats'][3] == report['after']['stats'][4] == report['after']['stats'][5]
        assert report['before']['layerHistogram'] == report['after']['layerHistogram']
        assert report['after']['partialCoverage'] > 0 and not report['after']['badPayloads']
except BaseException:
    report['passed'] = False
    report['error'] = traceback.format_exc()
finally:
    (out/'layer-comparison.json').write_text(json.dumps(report, indent=2)+'\n', encoding='utf-8')
    if controller:
        for original in replaced:
            controller.RemoveReplacement(original)
        for shader in targets:
            controller.FreeTargetResource(shader)
        controller.Shutdown()
    if capture:
        capture.Shutdown()
os._exit(0 if report['passed'] else 1)
