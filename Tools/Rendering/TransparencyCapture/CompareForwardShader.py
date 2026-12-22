"""Read-only replay comparing current forward stages with pre-refactor SPIR-V.

Run with qrenderdoc --python, TRANSPARENCY_CAPTURE_FILE, TRANSPARENCY_AUDIT_OUTPUT
and either TRANSPARENCY_REFERENCE_FORWARD_SPV (SimpleColor) or
TRANSPARENCY_REFERENCE_PARTICLE_DIR (the static particle validation grid).
"""
import hashlib
import json
import math
import os
from pathlib import Path
import struct
import traceback
import renderdoc as rd

output = Path(os.environ['TRANSPARENCY_AUDIT_OUTPUT'])
output.mkdir(parents=True, exist_ok=True)
report = {'status': 'opening'}
capture = controller = None
replacements = []
replaced = []
exit_code = 1


def flatten(actions):
    return [item for action in actions for item in [action, *flatten(action.children)]]


def particle_sources(names):
    if 'positiveAxesTex' in names: return 'ParticleSixWay', 'ParticleSixWay'
    if 'ribbonTexture' in names: return 'ParticleRibbon', 'ParticleRibbonSoft' if 'sceneDepth' in names else 'ParticleRibbon'
    if 'colorTexture' in names: return 'ParticleCard', 'ParticleCardSoft' if 'sceneDepth' in names else 'ParticleCard'
    if 'particleTex' in names: return 'Particle', 'Particle'
    return None


try:
    capture = rd.OpenCaptureFile()
    result = capture.OpenFile(os.environ['TRANSPARENCY_CAPTURE_FILE'], '', None)
    assert result == rd.ResultCode.Succeeded, str(result)
    result, controller = capture.OpenCapture(rd.ReplayOptions(), None)
    assert result == rd.ResultCode.Succeeded, str(result)
    names = {r.resourceId: r.name for r in controller.GetResources()}
    draws, references, programs = [], {}, {}
    glass_instances = 0
    color = None
    particle_dir = os.environ.get('TRANSPARENCY_REFERENCE_PARTICLE_DIR')
    glass_dir = os.environ.get('TRANSPARENCY_REFERENCE_GLASS_DIR')
    for action in flatten(controller.GetRootActions()):
        if not action.flags & rd.ActionFlags.Drawcall: continue
        controller.SetFrameEvent(action.eventId, True)
        pipeline = controller.GetPipelineState()
        reflection = pipeline.GetShaderReflection(rd.ShaderStage.Pixel)
        if reflection is None: continue
        sampled = {r.name for r in reflection.readOnlyResources}
        paths = []
        if glass_dir:
            if 'opaqueSceneColor' not in sampled: continue
            paths = [(rd.ShaderStage.Vertex, Path(glass_dir)/'TransmissionGlass.vert.spv'),
                     (rd.ShaderStage.Pixel, Path(glass_dir)/'TransmissionGlass.frag.spv')]
            program = 'TransmissionGlass'
        elif particle_dir:
            source = particle_sources(sampled)
            if source is None: continue
            family, fragment = source
            paths = [(rd.ShaderStage.Vertex, Path(particle_dir)/(family+'_'+family+'.vert.spv')),
                     (rd.ShaderStage.Pixel, Path(particle_dir)/(family+'_'+fragment+'.frag.spv'))]
            program = fragment
        else:
            if 'baseColorTex' not in sampled: continue
            paths = [(rd.ShaderStage.Pixel, Path(os.environ['TRANSPARENCY_REFERENCE_FORWARD_SPV']))]
            program = 'SimpleColor'
        targets = [t.resource for t in pipeline.GetOutputTargets() if names.get(t.resource) == 'ColorImage']
        if not targets: continue
        color = targets[0]
        draws.append(action.eventId)
        if glass_dir: glass_instances += action.numInstances
        programs[program] = programs.get(program, 0)+1
        for stage, path in paths:
            key = pipeline.GetShader(stage), stage
            assert key not in references or references[key] == path, 'Ambiguous original shader reference'
            references[key] = path
    if particle_dir:
        expected = {'Particle': 1, 'ParticleCard': 4, 'ParticleCardSoft': 2,
                    'ParticleRibbon': 1, 'ParticleRibbonSoft': 1, 'ParticleSixWay': 1}
        assert programs == expected, 'Missing real particle draws: '+str(programs)
    elif glass_dir:
        assert glass_instances == 6, 'Expected six real Glass instances, found '+str(glass_instances)+' in '+str(len(draws))+' draws'
    else:
        assert len(draws) == 2, 'Expected two real forward-transparent mesh draws'
    assert references and color is not None, 'No forward output to compare'
    event = draws[-1]
    controller.SetFrameEvent(event, True)
    before = bytes(controller.GetTextureData(color, rd.Subresource()))
    built = {}
    shader_hashes = {}
    for (original, stage), path in references.items():
        key = str(path), stage
        if key not in built:
            source = path.read_bytes()
            target, messages = controller.BuildTargetShader('main', rd.ShaderEncoding.SPIRV, source,
                rd.ShaderCompileFlags(), stage)
            assert target != rd.ResourceId.Null(), messages
            built[key] = target
            replacements.append(target)
            shader_hashes[path.name] = hashlib.sha256(source).hexdigest()
        controller.ReplaceResource(original, built[key])
        replaced.append(original)
    controller.SetFrameEvent(event, True)
    after = bytes(controller.GetTextureData(color, rd.Subresource()))
    assert len(before) == len(after) and len(before)%8 == 0, 'Unexpected HDR format/size'
    maximum = maximum_alpha = changed = pixels = covered = 0
    for a, b in zip(struct.iter_unpack('<4e', before), struct.iter_unpack('<4e', after)):
        assert all(math.isfinite(v) for v in a+b), 'Nonfinite forward output'
        error = max(abs(x-y) for x, y in zip(a[:3], b[:3]))
        maximum = max(maximum, error)
        maximum_alpha = max(maximum_alpha, abs(a[3]-b[3]))
        changed += int(a != b)
        covered += int(max(a[:3]) > 0)
        pixels += 1
    assert covered > 0, 'Blank image cannot establish equivalence'
    report.update(status='compared', passed=changed == 0, draw_events=draws, programs=programs, glass_instances=glass_instances,
        pixels=pixels, covered_pixels=covered, changed_pixels=changed, maximum_rgb_error=maximum,
        maximum_alpha_error=maximum_alpha, current_hdr_sha256=hashlib.sha256(before).hexdigest(),
        reference_hdr_sha256=hashlib.sha256(after).hexdigest(), reference_shader_sha256=shader_hashes)
    exit_code = 0 if report['passed'] else 1
except Exception:
    report.update(status='failed', passed=False, error=traceback.format_exc())
finally:
    (output/'forward-shader-comparison.json').write_text(json.dumps(report, indent=2)+'\n', encoding='utf-8')
    if controller is not None:
        for original in replaced: controller.RemoveReplacement(original)
        for target in replacements: controller.FreeTargetResource(target)
        controller.Shutdown()
    if capture is not None: capture.Shutdown()
    os._exit(exit_code)
