"""Build a fresh, small source project for --gi-receiver-motion-editor.

The baseline supplies project schemas, a camera, a light and a cube binding.
No source project's scene, asset cache or project settings are modified.
"""
import argparse
import copy
import json
import math
from pathlib import Path
import subprocess
import sys

ENGINE = Path(__file__).resolve().parents[4]
TOOLS = ENGINE / 'Tools/Rendering/TransparencyCapture'
sys.path.insert(0, str(TOOLS))
from CreateValidationProject import identifier, png, png_rows, write_json


def read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def make_axis_maps(assets, right_only=False):
    maps = []
    for positive in [True, False]:
        guid = identifier()
        maps.append(guid)
        name = 'Positive.png' if positive else 'Negative.png'
        path = assets / 'Textures' / ('Right' + name if right_only else name)
        rgb = (255, 0, 0) if positive else (0, 0, 0)
        if not right_only:
            rgb = (255, 255, 255)
        rows = []
        for y in range(64):
            row = bytearray()
            for x in range(64):
                radius = math.hypot(x - 31.5, y - 31.5) / 32
                opacity = int(255 * min(1, max(0, (1 - radius) * 2)))
                row.extend((*rgb, opacity if positive else 0))
            rows.append(bytes(row))
        png_rows(path, rows)
        write_json(path.with_suffix('.png.meta'), dict(guid=guid, importer='TextureImporter', version=1,
                   settings=dict(usage='linearParticle', generateMipmaps=True), subAssets={}))
    return maps


def create(source, root, capture, frames, world_probes=False, axis_guids=None):
    subprocess.run([sys.executable, '-B', TOOLS / 'CreateValidationProject.py',
                    '--baseline-project', source, '--output', root], check=True)
    project = read(root / 'ForestProject.json')
    project.update(projectName='ParticleSixWayRoom', scriptSearchPaths=['Scripts'])
    write_json(root / 'ForestProject.json', project)
    settings = read(root / project['renderSettings'])
    settings['transparency']['enabled'] = capture
    write_json(root / project['renderSettings'], settings)
    scene = read(root / project['defaultScene'])
    scene['settings'].pop('crowd', None)
    scene['settings'].pop('reflectionProbes', None)
    camera, red, green, display = scene['entities']
    gi = scene['settings']['globalIllumination']
    gi.pop('fixedWorld', None)
    gi.update(mode='clipmapDDGI', regions=[dict(
        stableId=1, name='Smoke receiver', enabled=True, mode='uniform',
        worldOnly=False, followView=False, center=[0, 0, 0], gridDimensions=[8, 6, 8],
        probeSpacing=0.5, raysPerProbe=100, normalBias=0.05,
        volumeFadeDistance=0.25, priority=1,
        trace=dict(maxDistance=8, minVoxelSize=0, scatterMinVoxelSize=0))])
    gi['placement'].update(maxProbeUpdatesPerFrame=64, maxRaysPerFrame=16384)
    if world_probes:
        gi['world'].update(enabled=True, voxelSize=.25, coverageDistance=16, levelCount=3, maxBricks=512,
                           bricksPerFrame=64, maxTraceSteps=256)
        # Even after a 0.5m move, keep the far billboard vertex at 1.85m
        # inside the full-weight range (14/2 - 2 guard cells)*0.5 - 0.25 = 2.25m.
        gi['regions'][0].update(worldOnly=True, followView=True, gridDimensions=[14, 8, 24])
    scene['entities'] = [camera, display]
    assets = root / 'Assets'
    model = assets / 'Models/CrossingQuad.obj.meta'
    info = read(model)
    info['settings']['buildRayTracingData'] = True
    write_json(model, info)
    # Use one inward winding consistent with -Z. Coplanar reverse faces make
    # RT back-face classification ambiguous and invalidate many probe samples.
    quad = model.with_suffix('')
    vertices = [s for s in quad.read_text(encoding='utf-8').splitlines() if not s.startswith('f ')]
    quad.write_text('\n'.join(vertices + ['f 1/1/1 3/3/1 2/2/1', 'f 1/1/1 4/4/1 3/3/1', '']), encoding='utf-8')

    def material(name, rgb, intensity):
        path = assets / 'Textures' / (name + '.png')
        png(path, (*rgb, 255))
        layout = read(assets / 'Textures/Red.png.meta')
        if name == 'Black':
            layout['guid'] = identifier()
            write_json(path.with_suffix('.png.meta'), layout)
        tex = {'guid': read(path.with_suffix('.png.meta'))['guid']}
        path = assets / 'Materials' / (name + '.mat')
        guid = read(path)['guid'] if path.exists() else identifier()
        write_json(path, dict(schemaVersion=2, guid=guid, shader=dict(guid='b1f770e9-f20c-5e2e-88b0-35181b29f752'),
                   parameters=dict(albedo=[1, 1, 1], metallic=0, roughness=1, ao=1, emissive_intensity=intensity),
                   textures=dict(BaseMap=tex, EmissionMap=tex)))
        write_json(path.with_suffix('.mat.meta'), dict(guid=guid, importer='MaterialImporter', version=1, settings={}))
        return guid

    def panel(name, guid, x, z, angle, width):
        obj = copy.deepcopy(red)
        obj.update(name=name, id=identifier())
        transform, mesh = obj['components']
        transform['id'], mesh['id'] = identifier(), identifier()
        transform['data'].update(position=[x, 0, z], scale=[width, 1.4, 1],
                                 rotation=[0, math.sin(angle / 2), 0, math.cos(angle / 2)])
        mesh['data'].update(rayTracingMode='auto', renderType='opaque',
                            materialOverrides={'default': {'guid': guid}}, submeshMaterialOverrides={'0': {'guid': guid}})
        scene['entities'].append(obj)

    left = material('Red', (255, 0, 0), 3)
    right = material('Green', (0, 255, 0), 3)
    black = material('Black', (0, 0, 0), 0)
    panel('RedWall', left, -1.7, 0, -math.pi / 2, 1)
    panel('GreenWall', right, 1.7, 0, math.pi / 2, 1)
    panel('Backdrop', black, 0, 1.5, 0, 1.3)
    panel('Divider', black, 0, 0, math.pi / 2, 1)
    source_project = read(source / 'ForestProject.json')
    source_scene = read(source / source_project['defaultScene'])
    sun = next(c for e in source_scene['entities'] for c in e['components'] if c['type'] == 'DirectionalLight')
    light = copy.deepcopy(camera)
    light.update(name='TestSun', id=identifier())
    light['components'][0]['id'] = identifier()
    light['components'][1] = copy.deepcopy(sun)
    light['components'][1]['id'] = identifier()
    light['components'][1]['data']['intensity'] = 0
    scene['entities'].append(light)
    maps = axis_guids if axis_guids is not None else make_axis_maps(assets)
    lighting = dict(positiveAxesTextureGuid=maps[0], negativeAxesTextureGuid=maps[1],
                    lightIntensity=0, ambientIntensity=1, emissiveIntensity=0, absorptionStrength=0,
                    lightmapRemapMin=0, lightmapRemapMax=1)
    renderer = dict(type='Billboard', lightingMode='SixWayLit', sixWayLighting=lighting,
                    spriteSheet=dict(enabled=False, columns=1, rows=1))
    emitter = dict(name='Static smoke', enabled=True, maxParticles=1,
                   spawn=dict(type='Burst', bursts=[dict(time=0, count=1, cycles=1, interval=1)]),
                   initialize=[dict(module='InitLifetime', lifetime=dict(mode='Constant', value=600)),
                               dict(module='InitSize', size=dict(mode='Constant', value=1))],
                   update=[], outputs=[renderer])
    guid = identifier()
    write_json(assets / 'Particles/Smoke.particle', {'name': 'Smoke', 'global': dict(
        duration=600, loop=False, prewarm=False, startDelay=0, fixedStep=0, maxSubsteps=8,
        drainFade=0, emissionFrame='World'), 'emitters': [emitter]})
    write_json(assets / 'Particles/Smoke.particle.meta', dict(guid=guid, importer='ParticleImporter', version=1,
                                                            settings={}, subAssets={}))
    for x in (-0.85, 0.85):
        particle = copy.deepcopy(camera)
        particle.update(name='SmokeLeft' if x < 0 else 'SmokeRight', id=identifier())
        particle['components'][0]['id'] = identifier()
        particle['components'][0]['data'].update(position=[x, 0, 0], rotation=[0, 0, 0, 1])
        particle['components'][1] = dict(id=identifier(), type='Particle', version=1, enabled=True,
                                        data=dict(asset={'guid': guid}, play_on_awake=True))
        scene['entities'].append(particle)
    write_json(root / project['defaultScene'], scene)
    config = dict(engineRoot=ENGINE.as_posix(), output=(root / 'run').as_posix(), width=640, height=360,
                  projectRendering=True, play=True, previewExposureCompensation=0, fixedPreviewDeltaSeconds=1/60,
                  warmupFrames=frames - 1, captureFrames=[frames - 1], captureImages=['sceneColor', 'display'],
                  advanceSimulation=True, expectedSurfaceInstances=2, expectedParticleGI=world_probes,
                  keys=[dict(frame=0, offset=[0, 0, 0], rotation=[0, 0, 0])])
    config['expectedClipmapWorld'] = world_probes
    write_json(root / 'room.json', config)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--baseline-project', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--capture', action='store_true')
    parser.add_argument('--world-probes', action='store_true')
    parser.add_argument('--frames', type=int, default=32)
    args = parser.parse_args()
    if args.frames < 1 or args.output.exists():
        parser.error('Use a new project directory and at least one frame')
    create(args.baseline_project.resolve(), args.output.resolve(), args.capture, args.frames, args.world_probes)
