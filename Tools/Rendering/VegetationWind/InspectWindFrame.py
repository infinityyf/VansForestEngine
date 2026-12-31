"""Read-only RenderDoc audit of an actual vegetation wind frame.

Run with qrenderdoc --python. Required environment: FOREST_WIND_SOURCE_ROOT,
FOREST_WIND_CAPTURE_FILE, FOREST_WIND_CAPTURE_OUTPUT and FOREST_WIND_SCENE_FILE.
This verifies production bindings and sampled poses, not full visual quality or
Vulkan synchronization. Native validation remains a separate gate.
"""
import hashlib
import json
import math
import os
from pathlib import Path
import struct
import sys
import traceback

import renderdoc as rd

sys.dont_write_bytecode = True
root = Path(os.environ['FOREST_WIND_SOURCE_ROOT']).resolve(strict=True)
out = Path(os.environ['FOREST_WIND_CAPTURE_OUTPUT']).resolve()
assert root in out.parents, 'Audit output must stay in the source workspace'
out.mkdir(parents=True, exist_ok=False)
sys.path.insert(0, str(root / 'Tools/Rendering/TransparencyCapture'))
from CaptureOutput import pipeline_bindings


def digest(data):
    return hashlib.sha256(data).hexdigest()


def flat(actions):
    return [a for action in actions for a in [action, *flat(action.children)]]


def bindings(pipe, stage):
    reflection = pipe.GetShaderReflection(stage)
    result = {}
    for definitions, used in [
            (reflection.readOnlyResources, pipe.GetReadOnlyResources(stage)),
            (reflection.readWriteResources, pipe.GetReadWriteResources(stage))]:
        for value in used:
            assert value.access.index < len(definitions)
            name = definitions[value.access.index].name
            if name.endswith('_var'):
                name = name[:-4]
            result[name.casefold()] = value.descriptor
    return result


def read_buffer(descriptor, offset, size):
    result = bytes(controller.GetBufferData(
        descriptor.resource, int(descriptor.byteOffset) + offset, size))
    assert len(result) == size, 'Incomplete buffer readback'
    return result


def matrix(data, offset=0):
    result = struct.unpack_from('<16f', data, offset)
    assert all(math.isfinite(v) for v in result), 'Nonfinite matrix'
    return result


def multiply(a, b):
    return tuple(sum(a[k * 4 + row] * b[column * 4 + k] for k in range(4))
                 for column in range(4) for row in range(4))


def transform(a, p):
    return tuple(sum(a[k * 4 + row] * p[k] for k in range(4)) for row in range(4))


def error(a, b):
    return max(abs(x - y) for x, y in zip(a, b))


identity = tuple(float(i % 5 == 0) for i in range(16))
report = dict(passed=False, scope='Actual Play frame bindings, sampled branch poses and Present; not full synchronization or visual quality')
capture = controller = None
code = 1


def artifact(program, stage):
    # Runtime uses the optimized, dependency-tracked artifact cache, not the
    # hand-compiled validation .spv beside the authoring source.
    directories = list((root / 'Library/Artifacts/Shaders/Programs').glob(program + '-*'))
    assert len(directories) == 1, 'Ambiguous runtime shader artifact: ' + program
    folder = directories[0]
    active = json.loads((folder / 'active.json').read_text(encoding='utf-8-sig'))
    assert active['programId'] == program
    folder = folder / 'Objects' / active['artifactKey']
    manifest = json.loads((folder / 'manifest.json').read_text(encoding='utf-8-sig'))
    stages = [s for s in manifest['stages'] if s['stage'] == stage]
    assert len(stages) == 1
    data = (folder / stages[0]['file']).read_bytes()
    report.setdefault('artifacts', {})[program + '/' + stage] = dict(
        artifactKey=active['artifactKey'], moduleSha256=digest(data),
        compiler=manifest['compiler'], dependencies=manifest['dependencies'])
    return data


try:
    scene_path = Path(os.environ['FOREST_WIND_SCENE_FILE']).resolve(strict=True)
    scene_bytes = scene_path.read_bytes()
    wind = json.loads(scene_bytes.decode('utf-8-sig'))['settings']['weather']['wind']
    length = math.hypot(wind['directionX'], wind['directionZ'])
    expected_wind = (wind['directionX'] / length, 0.0,
                     wind['directionZ'] / length, wind['speedMetersPerSecond'])
    assert expected_wind[3] > 0, 'Use an authored windy scene for this audit'
    report['scene'] = dict(path=str(scene_path), sha256=digest(scene_bytes), expectedWind=expected_wind)
    capture = rd.OpenCaptureFile()
    assert capture.OpenFile(os.environ['FOREST_WIND_CAPTURE_FILE'], '', None) == rd.ResultCode.Succeeded
    result, controller = capture.OpenCapture(rd.ReplayOptions(), None)
    assert result == rd.ResultCode.Succeeded
    actions = flat(controller.GetRootActions())
    keys, metadata = pipeline_bindings(controller, rd, actions)
    compute_hash = digest(artifact('TreeWind', 'comp'))
    report['computePipelineNames'] = [dict(names=sorted(value['readonly'] | value['readwrite']),
        moduleSha256=value['module_sha256']) for value in metadata['compute'].values()]
    compute_keys = {key for key, value in metadata['compute'].items()
                    if value['module_sha256'] == compute_hash}
    assert compute_keys, 'No production tree wind dispatch'
    report['dispatches'] = []
    simulated = {}
    for action in actions:
        if keys['compute'].get(action.eventId) not in compute_keys:
            continue
        controller.SetFrameEvent(action.eventId, False)
        pipe = controller.GetPipelineState()
        reflection = pipe.GetShaderReflection(rd.ShaderStage.Compute)
        module = bytes(reflection.rawBytes)
        assert digest(module) == compute_hash, 'Stale tree wind compute module'
        ds = bindings(pipe, rd.ShaderStage.Compute)
        pc = bytes(controller.GetVulkanPipelineState().pushconsts)
        assert error(struct.unpack_from('<4f', pc), expected_wind) < 1.e-5, 'Compute wind differs from authored weather'
        phase = struct.unpack_from('<4f', pc, 16)
        dt, count, instances, cooperative, warmup, serial = struct.unpack_from('<f3IfI', pc, 48)
        assert 0 < dt <= 1 and count > 1 and instances > 0 and warmup > 0
        inverse_length = struct.unpack_from('<f', pc, 120)[0]
        expected_scale = 1 / wind['turbulenceLengthMeters'] if wind['turbulenceIntensity'] else 0.
        assert math.isclose(inverse_length, expected_scale, rel_tol=1.e-5)
        bones = read_buffer(ds['bones'], 0, count * 176)
        # Reservations include hysteresis neighbours. Only slots actually updated this frame count.
        work = read_buffer(ds['work'], 0, instances * 8)
        simulated[ds['poses'].resource] = (ds['owners'].resource, phase)
        samples = []
        joint_error = skin_error = root_error = motion = history_delta = 0.0
        for tree, slot in struct.iter_unpack('<II', work):
            owner, frame, age, previous_age, *velocity = struct.unpack(
                '<II6f', read_buffer(ds['owners'], slot * 32, 32))
            if frame != serial or owner != tree + 1:
                continue
            assert all(math.isfinite(x) for x in velocity) and 0 <= previous_age <= age <= warmup
            samples.append(dict(slot=slot, tree=tree, velocityXZ=velocity[:2], previousXZ=velocity[2:]))
            states = read_buffer(ds['states'], slot * count * 96, count * 96)
            poses = read_buffer(ds['poses'], slot * count * 128, count * 128)
            for b in range(count):
                bone_offset = b * 176
                state_offset = b * 96
                pose_offset = b * 128
                parent = struct.unpack_from('<i', bones, bone_offset + 160)[0]
                angle = struct.unpack_from('<3f', states, state_offset)
                assert all(math.isfinite(v) for v in angle)
                motion = max(motion, math.sqrt(sum(v * v for v in angle)))
                model = matrix(states, state_offset + 32)
                current = matrix(poses, pose_offset)
                previous = matrix(poses, pose_offset + 64)
                inverse_bind = matrix(bones, bone_offset + 64)
                skin_error = max(skin_error, error(current, multiply(model, inverse_bind)))
                history_delta = max(history_delta, error(current, previous))
                if parent < 0:
                    root_error = max(root_error, error(current, identity))
                else:
                    assert parent < b, 'Non-topological wind hierarchy'
                    parent_model = matrix(states, parent * 96 + 32)
                    rest = matrix(bones, bone_offset)
                    expected = transform(parent_model, rest[12:16])
                    joint_error = max(joint_error, error(model[12:16], expected))
            if len(samples) == 2:
                break
        assert joint_error < 1.e-4 and skin_error < 1.e-4 and root_error < 1.e-4
        report['dispatches'].append(dict(event=action.eventId, bones=count, instances=instances,
            sampledInstances=len(samples), samples=samples, phase=phase, deltaTime=dt, cooperative=bool(cooperative),
            poseResource=str(ds['poses'].resource), moduleSha256=digest(module),
            jointError=joint_error, skinError=skin_error, rootError=root_error,
            sampledAngle=motion, sampledHistoryDelta=history_delta))
    assert any(d['sampledAngle'] > 1.e-6 and d['sampledHistoryDelta'] > 1.e-8
               for d in report['dispatches']), 'No active moving wind slot with history'
    graphics = {}
    graphics_hashes = {digest(artifact(program, 'vert')): kind
        for program, kind in [('TreeShadowGPU', 'shadow'), ('TreeGBuffer', 'main')]}
    for action in actions:
        key = keys['graphics'].get(action.eventId)
        if key is None or key in graphics:
            continue
        controller.SetFrameEvent(action.eventId, False)
        reflection = controller.GetPipelineState().GetShaderReflection(rd.ShaderStage.Vertex)
        graphics[key] = graphics_hashes.get(digest(bytes(reflection.rawBytes))) if reflection else None
    report['draws'] = []
    visible = dict(main=0, shadow=0)
    for action in actions:
        kind = graphics.get(keys['graphics'].get(action.eventId))
        if kind is None:
            continue
        controller.SetFrameEvent(action.eventId, False)
        pipe = controller.GetPipelineState()
        pc = bytes(controller.GetVulkanPipelineState().pushconsts)
        bone_count = struct.unpack_from('<I', pc, 20 if kind == 'shadow' else 16)[0]
        if not bone_count:
            continue
        ds = bindings(pipe, rd.ShaderStage.Vertex)
        pose = ds['treewindposes'].resource
        assert pose in simulated, 'Draw does not consume a simulated pose buffer'
        owner, phase = simulated[pose]
        assert ds['treewindowners'].resource == owner, 'Draw uses stale wind history'
        assert error(struct.unpack_from('<4f', pc, 48 if kind == 'shadow' else 32), phase) < 1.e-5
        reflection = pipe.GetShaderReflection(rd.ShaderStage.Vertex)
        assert graphics_hashes.get(digest(bytes(reflection.rawBytes))) == kind, 'Stale tree draw module'
        if action.numIndices > 0 and action.numInstances > 0:
            visible[kind] += int(action.numInstances)
        report['draws'].append(dict(event=action.eventId, kind=kind, bones=bone_count,
            instances=int(action.numInstances), indices=int(action.numIndices),
            poseResource=str(ds['treewindposes'].resource), vertexResource=str(ds['treewindvertices'].resource)))
    assert visible['main'] > 0 and visible['shadow'] > 0, 'No visible animated trees in main or shadow pass'
    report['visibleDrawInstanceTotals'] = visible
    # DemoHall's startup menu deliberately covers the viewport. Export the
    # actual scene after Display and before RuntimeUI, without clicking it away
    # or changing the project's startup behavior.
    displays = [a for a in actions if a.eventId in keys['graphics'] and
                {'colorInput', 'bloomResult'} <= metadata['graphics'][keys['graphics'][a.eventId]]['readonly']]
    assert displays, 'No scene Display draw'
    display = displays[-1]
    controller.SetFrameEvent(display.eventId, True)
    targets = controller.GetPipelineState().GetOutputTargets()
    textures = {t.resourceId: t for t in controller.GetTextures()}
    targets = [t.resource for t in targets if t.resource in textures]
    assert len(targets) == 1, 'Ambiguous scene Display output'
    saved = rd.TextureSave()
    saved.resourceId = targets[0]
    saved.mip = 0
    saved.slice.sliceIndex = 0
    saved.destType = rd.FileType.PNG
    assert controller.SaveTexture(saved, str(out / 'SceneBeforeUI.png'))
    report['sceneBeforeUI'] = dict(event=display.eventId, resource=str(targets[0]), image='SceneBeforeUI.png')
    present = max((a for a in actions if a.flags & rd.ActionFlags.Present), key=lambda a: a.eventId)
    controller.SetFrameEvent(present.eventId, True)
    saved = rd.TextureSave()
    saved.resourceId = present.copyDestination
    saved.mip = 0
    saved.slice.sliceIndex = 0
    saved.destType = rd.FileType.PNG
    assert controller.SaveTexture(saved, str(out / 'ActualPresent.png'))
    report['present'] = dict(event=present.eventId, resource=str(present.copyDestination), image='ActualPresent.png')
    report['passed'] = True
    code = 0
except BaseException:
    report['error'] = traceback.format_exc()
finally:
    if controller:
        controller.Shutdown()
    if capture:
        capture.Shutdown()
    (out / 'wind-frame.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
os._exit(code)
