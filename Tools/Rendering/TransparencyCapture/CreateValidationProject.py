"""Create an isolated two-plane renderer fixture using current project/asset schemas."""
import argparse
import copy
import json
import os
from pathlib import Path
import shutil
import struct
import uuid
import zlib


def write_json(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, indent=2, ensure_ascii=False) + '\n', encoding='utf-8')


def identifier():
    return str(uuid.uuid4())


def png_rows(path, rows):
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data) & 0xffffffff)
    width, height = len(rows[0])//4, len(rows)
    if not width or any(len(row) != width*4 for row in rows):
        raise ValueError('PNG rows must have a consistent positive RGBA width')
    path.write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 6, 0, 0, 0)) +
        chunk(b'IDAT', zlib.compress(b''.join(b'\x00'+bytes(row) for row in rows))) + chunk(b'IEND', b''))


def png(path, color):
    png_rows(path, [bytes(color)*8]*8)


def add_display_node(root, scene, fullscreen_guid, make_entity):
    """Use the ordinary scene-owned display pass so HDR fixtures reach Present."""
    assert not any(c.get('type') == 'ModelRenderer' and c['data'].get('renderType') == 'post_process'
        for e in scene['entities'] for c in e['components']), 'Display node already exists'
    guid = identifier()
    write_json(root/'Assets/Materials/ValidationPostprocess.mat', dict(schemaVersion=1, guid=guid,
        materialType='post_process', parameters={}, textures={}))
    write_json(root/'Assets/Materials/ValidationPostprocess.mat.meta',
        dict(guid=guid, importer='MaterialImporter', version=1, settings={}))
    scene['entities'].append(make_entity('ValidationPostprocess', [0,0,0], [0,0,0,1],
        dict(id=identifier(), type='ModelRenderer', version=1, enabled=True, data=dict(
            model={'guid': fullscreen_guid}, castShadows=False, receiveShadows=False,
            rayTracingMode='off', visibilityMask=4294967295,
            materialOverrides={'default': {'guid': guid}}, submeshMaterialOverrides={'0': {'guid': guid}},
            orphanOverrides={}, sourceNode=None, renderType='post_process', renderRole='post_process',
            shadowCasterMask=4294967295))))


def add_custom_surfaces(root):
    """Load the shipped custom material/pass assets through the project index."""
    engine = Path(__file__).resolve().parents[3]
    template = engine/'Source/Tests/Fixtures/TransparencyCustom'
    shaders = root/'Assets/Shaders/CustomTransparent'
    shaders.mkdir(parents=True)
    for name in ['Forward', 'Capture']:
        filename = 'CustomTransparent'+name+'.vshader'
        shader = json.loads((template/filename).read_text(encoding='utf-8'))
        shader['source'] = Path(os.path.relpath(engine/'EngineAssets/Shaders/CustomTransparent', root)).as_posix()
        shader['vertex'] = '../Common/DeformedSurface.vert'
        shader['fragment'] = 'CustomTransparent'+('Capture' if name=='Capture' else '')+'.frag'
        write_json(shaders/filename, shader)
        shutil.copy2(template/(filename+'.meta'), shaders/(filename+'.meta'))
    material = json.loads((template/'CustomTransparent.mat').read_text(encoding='utf-8'))
    expected = []
    for name, color, opacity in [('Red', [0.9,0.08,0.02], 0.65), ('Green', [0.02,0.75,0.15], 0.4)]:
        path = root/('Assets/Materials/'+name+'.mat')
        original = json.loads(path.read_text(encoding='utf-8'))
        instance = copy.deepcopy(material)
        instance['guid'] = original['guid']
        instance['parameters']['tint']['value'] = color
        instance['parameters']['opacity']['value'] = opacity
        write_json(path, instance)
        expected.append(dict(radiance=[c*opacity for c in color],
            transmittance=[1-opacity]*3, coverage=opacity))
    write_json(root/'expected_surfaces.json', expected)


def add_particle_grid(root, scene, quad_guid, baseline_scene, make_entity):
    """Static particles over an opaque emissive plane, with nonzero height-fog emission."""
    template = copy.deepcopy(scene['entities'][1]['components'][1]['data'])
    scene['entities'] = scene['entities'][:1]
    fog = scene['settings']['environment']['heightFog']
    fog.update(enabled=True, groundHeightWorldMeters=0, visibilityAtGroundMeters=40,
        densityFalloffHeightMeters=10000, startDistanceMeters=0,
        nearFadeDistanceMeters=0, maximumDistanceMeters=100, farFadeDistanceMeters=0,
        singleScatteringAlbedo=[0, 0, 0], emissivePerMeter=[0.03, 0.01, 0.02],
        skyLightingScale=0, mainLightVolumetricScale=0, receiveCloudShadows=False)
    for source_entity in baseline_scene['entities']:
        light = next((c for c in source_entity['components'] if c['type'] == 'DirectionalLight'), None)
        if light:
            data = copy.deepcopy(light['data']); data['intensity'] = 0
            scene['entities'].append(make_entity('ValidationLight', [0, 0, 0], [0, 0, 0, 1],
                {'id': identifier(), 'type': 'DirectionalLight', 'version': 1, 'enabled': True, 'data': data}))
            break
    texture_meta = json.loads((root/'Assets/Textures/Red.png.meta').read_text(encoding='utf-8'))
    red = texture_meta['guid']
    green = json.loads((root/'Assets/Textures/Green.png.meta').read_text(encoding='utf-8'))['guid']
    blue, material = identifier(), identifier()
    png(root/'Assets/Textures/Background.png', (90, 120, 200, 255))
    texture_meta['guid'] = blue
    write_json(root/'Assets/Textures/Background.png.meta', texture_meta)
    write_json(root/'Assets/Materials/Background.mat', dict(schemaVersion=1, guid=material, materialType='pbr_emissive',
        parameters=dict(albedo=[1,1,1], metallic=0, roughness=1, ao=1, emissive_intensity=1),
        textures={'basecolor': {'guid': blue}, 'emissive': {'guid': blue}}))
    write_json(root/'Assets/Materials/Background.mat.meta',
        dict(guid=material, importer='MaterialImporter', version=1, settings={}))
    # Both windings make this a reliable opaque endpoint for the existing back-face culling rule.
    with (root/'Assets/Models/CrossingQuad.obj').open('a', encoding='utf-8') as model:
        model.write('f 1/1/1 3/3/1 2/2/1\nf 1/1/1 4/4/1 3/3/1\n')
    template.update(renderType='opaque', materialOverrides={'default': {'guid': material}},
        submeshMaterialOverrides={'0': {'guid': material}})
    background = make_entity('OpaqueBackground', [0,0,0.2], [0,0,0,1],
        dict(id=identifier(), type='ModelRenderer', version=1, enabled=True, data=template))
    background['components'][0]['data']['scale'] = [3,3,1]
    scene['entities'].append(background)
    modes = ['Billboard', 'CardAlpha', 'CardAdditive', 'CardHalfBlendAdd', 'CardBlendAdd',
        'CardAlphaSoft', 'CardHalfBlendAddSoft', 'SixWay', 'Ribbon', 'RibbonSoft']
    cells = []
    for index, name in enumerate(modes):
        ribbon = name.startswith('Ribbon')
        renderer = dict(type='Ribbon' if ribbon else 'Billboard', textureGuid=red,
            lightingMode='SpriteCard' if name.startswith('Card') else 'SixWayLit' if name=='SixWay' else 'UnlitFlipbook',
            simulationOrder='Stable', renderSortMode='None', spriteSheet=dict(enabled=False, columns=1, rows=1),
            volumetric=dict(enabled=False))
        if name.startswith('Card'):
            output = name[4:].removesuffix('Soft')
            renderer['spriteCard'] = dict(output=output, softIntersection=0.5 if name.endswith('Soft') else 0)
        if name == 'SixWay':
            renderer['sixWayLighting'] = dict(positiveAxesTextureGuid=red, negativeAxesTextureGuid=green,
                lightIntensity=0, ambientIntensity=0, emissiveIntensity=1, absorptionStrength=0,
                lightmapRemapMin=0, lightmapRemapMax=1)
        if ribbon:
            renderer['ribbon'] = dict(rootMode='None', rootWidth=0.25, rootColor=[0.8,0.7,0.4,0.7],
                maxSegmentLength=2, uvFlowSpeed=0, softIntersection=0.5 if name.endswith('Soft') else 0,
                tipFadeDistance=0)
        initialize = [dict(module='InitLifetime', lifetime=dict(mode='Constant', value=600)),
            dict(module='InitSize', size=dict(mode='Constant', value=0.25 if ribbon else 0.75)),
            dict(module='InitColor', color=[0.8,0.7,0.4,0.7])]
        if ribbon: initialize.append(dict(module='InitPositionShape', shape='Edge', radius=0.35))
        count = 3 if ribbon else 2 if name=='Billboard' else 1
        asset = {'name': name, 'global': dict(duration=600, loop=False, prewarm=False, startDelay=0,
            emissionFrame='World', fixedStep=0, maxSubsteps=8, drainFade=0),
            'emitters': [dict(name=name, enabled=True, maxParticles=count,
                spawn=dict(type='Burst', bursts=[dict(time=0, count=count, cycles=1, interval=1)]),
                initialize=initialize, update=[], renderer=renderer)]}
        if ribbon: asset['emitters'][0]['spawn'] = dict(type='RateOverTime', rate=6)
        guid = identifier()
        write_json(root/('Assets/Particles/'+name+'.particle'), asset)
        write_json(root/('Assets/Particles/'+name+'.particle.meta'),
            dict(guid=guid, importer='ParticleImporter', version=1, settings={}, subAssets={}))
        position = [-2+index%5, 0.65 if index<5 else -0.65, 0]
        scene['entities'].append(make_entity(name, position, [0,0,0,1],
            dict(id=identifier(), type='Particle', version=1, enabled=True,
                data=dict(asset={'guid': guid}, play_on_awake=True))))
        cells.append(dict(name=name, position=position, instances=count))
    write_json(root/'validation_cells.json', cells)


def add_hair_layers(root, scene, quad_guid, baseline_scene, make_entity, lighting):
    """Overlapping ShortCut receivers with nonzero fog and distinct near-layer colors."""
    template = copy.deepcopy(scene['entities'][1]['components'][1]['data'])
    scene['entities'] = scene['entities'][:1]
    fog = scene['settings']['environment']['heightFog']
    fog.update(enabled=True, groundHeightWorldMeters=0, visibilityAtGroundMeters=12,
        densityFalloffHeightMeters=10000, startDistanceMeters=0,
        nearFadeDistanceMeters=0, maximumDistanceMeters=100, farFadeDistanceMeters=0,
        singleScatteringAlbedo=[0, 0, 0], emissivePerMeter=[0.03, 0.01, 0.02],
        skyLightingScale=0, mainLightVolumetricScale=0, receiveCloudShadows=False)
    source_light = next(e for e in baseline_scene['entities']
        if any(c['type'] == 'DirectionalLight' for c in e['components']))
    light = next(c for c in source_light['components'] if c['type'] == 'DirectionalLight')
    light_entity = make_entity('ValidationLight', [0, 0, 0],
        source_light['components'][0]['data']['rotation'], copy.deepcopy(light))
    light_entity['components'][1]['id'] = identifier()
    scene['entities'].append(light_entity)
    # 当前 Scene apply 的空列表保留默认区域；显式关闭非空区域才能验证无探针路径。
    region = copy.deepcopy(baseline_scene['settings']['globalIllumination']['regions'][0])
    region.update(enabled=lighting == 'gi', center=[0, 0, 0], size=[8, 8, 8], probeSpacingAxes=[2, 2, 2])
    scene['settings']['globalIllumination']['regions'] = [region]
    metadata = json.loads((root/'Assets/Textures/Red.png.meta').read_text(encoding='utf-8'))
    def texture(name, color):
        guid = identifier()
        path = root/('Assets/Textures/'+name+'.png')
        png(path, color)
        value = copy.deepcopy(metadata)
        value['guid'] = guid
        write_json(path.with_name(path.name+'.meta'), value)
        return {'guid': guid}
    alpha = texture('HairCoverage', (120, 120, 120, 255))
    background_texture = texture('HairBackground', (35, 50, 90, 255))
    background_material = identifier()
    write_json(root/'Assets/Materials/HairBackground.mat', dict(schemaVersion=1, guid=background_material,
        materialType='pbr_emissive',
        parameters=dict(albedo=[1, 1, 1], metallic=0, roughness=1, ao=1, emissive_intensity=1),
        textures=dict(basecolor=background_texture, emissive=background_texture)))
    write_json(root/'Assets/Materials/HairBackground.mat.meta',
        dict(guid=background_material, importer='MaterialImporter', version=1, settings={}))
    project = json.loads((root/'ForestProject.json').read_text(encoding='utf-8'))
    background_data = copy.deepcopy(template)
    background_data.update(model={'guid': project['runtimeAssetBindings']['cube']}, renderType='opaque',
        materialOverrides={'default': {'guid': background_material}},
        submeshMaterialOverrides={'0': {'guid': background_material}})
    background = make_entity('OpaqueHairBackground', [0, 0, 0.8], [0, 0, 0, 1],
        dict(id=identifier(), type='ModelRenderer', version=1, enabled=True, data=background_data))
    background['components'][0]['data']['scale'] = [8, 5, 0.05]
    scene['entities'].append(background)
    colors = [(45, 22, 8, 255), (205, 170, 105, 255), (110, 38, 12, 255),
              (60, 18, 7, 255), (185, 135, 55, 255)]
    layers = []
    for index, color in enumerate(colors):
        material = identifier()
        name = 'HairLayer'+str(index)
        write_json(root/('Assets/Materials/'+name+'.mat'), dict(guid=material, materialType='hair',
            parameters=dict(longitudinalRoughness=0.21, azimuthalRoughness=0.3,
                cuticleTiltDegrees=2, normalScale=0, aoStrength=0, coverageCutoff=0,
                coverageScale=1, flowStrength=0, castShadows=False),
            textures=dict(basecolor=texture(name, color), alpha=alpha)))
        write_json(root/('Assets/Materials/'+name+'.mat.meta'),
            dict(guid=material, importer='MaterialImporter', version=1, settings={}))
        data = copy.deepcopy(template)
        data.update(renderType='opaque', materialOverrides={'default': {'guid': material}},
            submeshMaterialOverrides={'0': {'guid': material}})
        # 第三层的相同深度必须保留现行 LESS_OR_EQUAL 语义。
        depth = [-0.3, -0.1, 0.1, 0.1, 0.35][index]
        scene['entities'].append(make_entity(name, [0, 0, depth], [0, 0, 0, 1],
            dict(id=identifier(), type='ModelRenderer', version=1, enabled=True, data=data)))
        layers.append(dict(name=name, depth=depth, albedo_rgba=color))
    write_json(root/'validation_cells.json', dict(kind='hair', lighting=lighting, layers=layers))


def add_deep_layers(root, scene, layer_count):
    """One merged draw, varied colors/coverage/depths, and a small actual footprint."""
    scene['entities'] = scene['entities'][:2]
    node = scene['entities'][1]
    node['name'] = 'DeepTransparency'
    node['components'][0]['data']['rotation'] = [0, 0, 0, 1]
    model = ['o DeepLayers', 'vn 0 0 -1']
    for i in range(layer_count):
        depth = -0.4+((i*29)%37)*0.02
        u = ((i%8)+0.5)/8
        model += [f'v -0.12 -0.12 {depth}', f'v 0.12 -0.12 {depth}', f'v 0 0.12 {depth}',
            f'vt {u-0.01} 0.49', f'vt {u+0.01} 0.49', f'vt {u} 0.51']
        first = i*3+1
        model.append('f '+' '.join(f'{j}/{j}/1' for j in range(first, first+3)))
    (root/'Assets/Models/CrossingQuad.obj').write_text('\n'.join(model)+'\n', encoding='utf-8')
    palette = [(255, 24, 8, 16), (8, 230, 64, 24), (12, 55, 255, 32), (230, 175, 25, 40),
               (180, 30, 120, 48), (20, 180, 210, 56), (120, 90, 30, 64), (210, 210, 180, 20)]
    png_rows(root/'Assets/Textures/Red.png', [b''.join(bytes(x) for x in palette)]*8)
    fog = scene['settings']['environment']['heightFog']
    fog.update(enabled=True, groundHeightWorldMeters=0, visibilityAtGroundMeters=40,
        densityFalloffHeightMeters=10000, startDistanceMeters=0,
        nearFadeDistanceMeters=0, maximumDistanceMeters=100, farFadeDistanceMeters=0,
        singleScatteringAlbedo=[0, 0, 0], emissivePerMeter=[0.03, 0.01, 0.02],
        skyLightingScale=0, mainLightVolumetricScale=0, receiveCloudShadows=False)
    write_json(root/'validation_cells.json', dict(kind='deep', layer_count=layer_count,
        expected_primitive_count=layer_count, palette_rgba=palette))


def add_glass_grid(root, scene, baseline_scene, make_entity, layers):
    """Current Glass optics over a patterned opaque endpoint and transparent layers."""
    template = copy.deepcopy(scene['entities'][1]['components'][1]['data'])
    red = template['materialOverrides']['default']['guid']
    scene['entities'] = scene['entities'][:1]
    for source in baseline_scene['entities']:
        light = next((c for c in source['components'] if c['type'] == 'DirectionalLight'), None)
        if light:
            data = copy.deepcopy(light['data'])
            data['intensity'] = 1
            scene['entities'].append(make_entity('GlassLight', [0, 0, 0], [0, 0, 0, 1],
                dict(id=identifier(), type='DirectionalLight', version=1, enabled=True, data=data)))
            break
    texture = identifier()
    png_rows(root/'Assets/Textures/GlassBackground.png', [
        bytes(sum(([30, 80, 180, 255] if (x//4+y//4)%2 else [220, 160, 60, 255]
                   for x in range(64)), [])) for y in range(32)])
    meta = json.loads((root/'Assets/Textures/Red.png.meta').read_text(encoding='utf-8'))
    meta['guid'] = texture
    write_json(root/'Assets/Textures/GlassBackground.png.meta', meta)
    background = identifier()
    write_json(root/'Assets/Materials/GlassBackground.mat', dict(schemaVersion=1, guid=background,
        materialType='pbr_emissive', parameters=dict(albedo=[1,1,1], metallic=0, roughness=1,
        ao=1, emissive_intensity=1), textures={'basecolor': {'guid': texture}, 'emissive': {'guid': texture}}))
    write_json(root/'Assets/Materials/GlassBackground.mat.meta',
        dict(guid=background, importer='MaterialImporter', version=1, settings={}))
    # The opaque endpoint is visible for either existing winding convention.
    with (root/'Assets/Models/CrossingQuad.obj').open('a', encoding='utf-8') as model:
        model.write('f 1/1/1 3/3/1 2/2/1\nf 1/1/1 4/4/1 3/3/1\n')
    def plane(name, position, scale, material, angle=0, opaque=False):
        data = copy.deepcopy(template)
        data.update(renderType='opaque' if opaque else 'transparent',
            materialOverrides={'default': {'guid': material}}, submeshMaterialOverrides={'0': {'guid': material}})
        entity = make_entity(name, position, [0, angle, 0, (1-angle*angle)**0.5],
            dict(id=identifier(), type='ModelRenderer', version=1, enabled=True, data=data))
        entity['components'][0]['data']['scale'] = scale
        scene['entities'].append(entity)
    plane('GlassOpaqueEndpoint', [0,0,0.8], [3,3,1], background, opaque=True)
    cells = []
    for index in range(6):
        mode = index % 3
        guid = identifier()
        parameters = dict(baseColor=[0.9,0.97,1], alphaCoverage=0.8 if index<3 else 1,
            roughness=0.06 if index<3 else 0.35, transmission=0.82, ior=1.5,
            thickness=0.08, attenuationColor=[0.88,0.96,1], attenuationDistance=2,
            normalScale=1, refractionStrength=0.6, refractionMode=mode, reflectionStrength=0.5,
            scatteringColor=[0.72,0.92,1], scatteringStrength=0.18)
        write_json(root/f'Assets/Materials/Glass{index}.mat', dict(schemaVersion=1, guid=guid,
            materialType='pbr_transmission', parameters=parameters, textures={}))
        write_json(root/f'Assets/Materials/Glass{index}.mat.meta',
            dict(guid=guid, importer='MaterialImporter', version=1, settings={}))
        position = [-1.4+(index%3)*1.4, 0.7 if index<3 else -0.7, -0.4]
        plane(f'Glass{index}', position, [0.38,0.4,1], guid, angle=0.12)
        for layer in range(layers):
            plane(f'GlassBehind{index}_{layer}', [position[0]+0.15, position[1], 0.1+0.5*layer/max(layers-1,1)],
                [0.28,0.34,1], red, angle=-0.12)
        if layers>1:
            plane(f'GlassNested{index}',[position[0]-0.15,position[1],0.35],[0.38,0.4,1],guid,angle=-0.12)
        cells.append(dict(index=index, position=position, mode=mode, parameters=parameters, behind_layers=layers))
    write_json(root/'validation_glass.json', cells)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--baseline-project', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    kind = parser.add_mutually_exclusive_group()
    kind.add_argument('--particles', action='store_true')
    kind.add_argument('--glass', type=int, nargs='?', const=1, default=0, metavar='LAYERS')
    kind.add_argument('--hair', choices=['sky', 'gi'])
    kind.add_argument('--deep-layers', type=int)
    kind.add_argument('--custom', action='store_true')
    args = parser.parse_args()
    if args.glass and not 1 <= args.glass <= 256:
        parser.error('--glass layers must be in [1, 256]')
    if args.deep_layers is not None and not 4 <= args.deep_layers <= 4096:
        parser.error('--deep-layers must be in [4, 4096]')
    source, root = args.baseline_project.resolve(), args.output.resolve()
    if root.exists():
        raise RuntimeError('Refusing to overwrite an existing validation project')
    original = json.loads((source / 'ForestProject.json').read_text(encoding='utf-8'))
    for folder in ['Assets/Models', 'Assets/Materials', 'Assets/Textures', 'Assets/UI', 'Scripts', 'Scenes', 'ProjectSettings']:
        (root / folder).mkdir(parents=True, exist_ok=True)
    project = copy.deepcopy(original)
    project.update(projectName='TransparencyValidation', defaultScene='Scenes/Crossing.json')
    project['assetDatabase'] = {'assetsRoot': 'Assets', 'importedArtifactRoot': 'Library/Artifacts'}
    project['assetDirectories'] = {key: 'Assets/' + directory for key, directory in
        [('materials', 'Materials'), ('models', 'Models'), ('textures', 'Textures'), ('ui', 'UI')]}
    project['assetDirectories']['scripts'] = 'Scripts'
    primitive_sources = {}
    required = set(original['runtimeAssetBindings'].values())
    for metadata_path in (source/'Assets').rglob('*.meta'):
        metadata = json.loads(metadata_path.read_text(encoding='utf-8-sig'))
        guid = metadata.get('guid')
        if guid not in required: continue
        if guid in primitive_sources: raise RuntimeError('Duplicate runtime primitive GUID: '+guid)
        primitive_sources[guid] = metadata_path.with_suffix('')
    for role, guid in original['runtimeAssetBindings'].items():
        if guid not in primitive_sources: raise RuntimeError('Missing runtime primitive source: '+role)
        path = primitive_sources[guid]
        if path.suffix.lower() != '.obj': raise RuntimeError('Validation requires OBJ runtime primitives: '+role)
        shutil.copy2(path, root / 'Assets/Models' / path.name)
        shutil.copy2(path.with_name(path.name + '.meta'), root / 'Assets/Models' / (path.name + '.meta'))
    write_json(root / 'ForestProject.json', project)
    for name in ['PhysicsSettings.json', 'PhysicsLayers.json', 'NavigationSettings.json', 'AudioMix.json']:
        shutil.copy2(source / 'ProjectSettings' / name, root / 'ProjectSettings' / name)
    settings = json.loads((source / project['renderSettings']).read_text(encoding='utf-8'))
    settings['upscaler'].update(backend='Off', quality='NativeAA', fsrDebugView=False)
    settings['commandRecording'].update(parallelEnabled=False, framesInFlight=1, asyncComputeEnabled=False)
    settings['outputResolution'] = {'width': 640, 'height': 360}
    settings['projectRenderPasses'] = []
    settings['mainCameraHiZCulling']['enabled'] = False
    settings['transparency'] = {'enabled': not args.hair, 'captureBudgetMiB': 64}
    if args.deep_layers:
        settings['outputResolution'] = {'width': 320, 'height': 180}
        settings['transparency']['captureBudgetMiB'] = 1
    if args.glass > 1: settings['outputResolution'] = {'width': 320, 'height': 180}
    write_json(root / project['renderSettings'], settings)
    baseline_scene = json.loads((source / original['defaultScene']).read_text(encoding='utf-8'))
    scene_settings = copy.deepcopy(baseline_scene['settings'])
    scene_settings['globalIllumination']['regions'] = []
    scene_settings['reflectionProbes']['probes'] = []
    scene_settings.pop('terrain', None)
    scene_settings.pop('water', None)
    scene_settings.pop('vegetation', None)
    scene_settings.pop('pcgSplines', None)
    def disable(value):
        if isinstance(value, dict):
            for key, item in value.items():
                if key == 'enabled': value[key] = False
                else: disable(item)
        elif isinstance(value, list):
            for item in value: disable(item)
    disable(scene_settings)
    scene_settings['environment']['physicalAtmosphere']['celestialBodies'] = []
    scene = {'schemaVersion': 2, 'sceneGuid': identifier(), 'entities': [], 'settings': scene_settings}
    def entity(name, position, rotation, extra):
        return {'id': identifier(), 'name': name, 'parent': None, 'components': [
            {'id': identifier(), 'type': 'Transform', 'version': 1, 'enabled': True,
             'data': {'position': position, 'rotation': rotation, 'scale': [1, 1, 1]}}, extra]}
    scene['entities'].append(entity('MainCamera', [0, 0, -4], [0, 0.7071067811865476, 0, 0.7071067811865476],
        {'id': identifier(), 'type': 'Camera', 'version': 1, 'enabled': True,
         'data': {'fov': 60, 'nearClip': 0.1, 'farClip': 100}}))
    quad_guid = identifier()
    quad = root / 'Assets/Models/CrossingQuad.obj'
    quad.write_text('o Quad\nv -1.5 -1.2 0\nv 1.5 -1.2 0\nv 1.5 1.2 0\nv -1.5 1.2 0\n'
        'vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\nvn 0 0 -1\nf 1/1/1 2/2/1 3/3/1\nf 1/1/1 3/3/1 4/4/1\n', encoding='utf-8')
    cube_source = primitive_sources[original['runtimeAssetBindings']['cube']]
    quad_metadata = json.loads(cube_source.with_name(cube_source.name+'.meta').read_text(encoding='utf-8'))
    quad_metadata.update(guid=quad_guid, subAssets={})
    quad_metadata['settings'].update(importMaterials=False, importAnimations=False, buildRayTracingData=False, collision='none')
    write_json(quad.with_name(quad.name + '.meta'), quad_metadata)
    texture_template = next((source / 'Assets/Textures').rglob('*.png.meta'))
    texture_metadata = json.loads(texture_template.read_text(encoding='utf-8'))
    for name, color, angle in [('Red', (255, 24, 8, 170), 0.3826834323650898), ('Green', (8, 230, 64, 170), -0.3826834323650898)]:
        texture_guid, material_guid = identifier(), identifier()
        texture = root / ('Assets/Textures/' + name + '.png')
        png(texture, color)
        metadata = copy.deepcopy(texture_metadata)
        metadata['guid'] = texture_guid
        write_json(texture.with_name(texture.name + '.meta'), metadata)
        write_json(root / ('Assets/Materials/' + name + '.mat'), {'schemaVersion': 1, 'guid': material_guid,
            'materialType': 'transparent', 'parameters': {}, 'textures': [
                {'slot': 'diffuse', 'texture': {'guid': texture_guid}},
                {'slot': 'opacity', 'texture': {'guid': texture_guid}}]})
        write_json(root / ('Assets/Materials/' + name + '.mat.meta'),
            {'guid': material_guid, 'importer': 'MaterialImporter', 'version': 1, 'settings': {}})
        scene['entities'].append(entity(name, [0, 0, 0], [0, angle, 0, 0.9238795325112867],
            {'id': identifier(), 'type': 'ModelRenderer', 'version': 1, 'enabled': True, 'data': {
                'model': {'guid': quad_guid}, 'castShadows': False, 'receiveShadows': False,
                'rayTracingMode': 'off', 'visibilityMask': 4294967295, 'materialOverrides': {'default': {'guid': material_guid}},
                'submeshMaterialOverrides': {'0': {'guid': material_guid}}, 'orphanOverrides': {}, 'sourceNode': None,
                'renderType': 'transparent', 'shadowCasterMask': 4294967295}}))
    if args.particles: add_particle_grid(root, scene, quad_guid, baseline_scene, entity)
    if args.glass: add_glass_grid(root, scene, baseline_scene, entity, args.glass)
    if args.hair: add_hair_layers(root, scene, quad_guid, baseline_scene, entity, args.hair)
    if args.deep_layers: add_deep_layers(root, scene, args.deep_layers)
    if args.custom: add_custom_surfaces(root)
    # Display geometry is fixture-owned; source projects need not publish this
    # mesh as a runtime primitive binding.
    display_guid = identifier()
    display_quad = root/'Assets/Models/ValidationFullscreen.obj'
    display_quad.write_text('o Display\nv -1 1 1\nv 1 1 1\nv 1 -1 1\nv -1 -1 1\n'
        'vt 0 1\nvt 1 1\nvt 1 0\nvt 0 0\nvn 0 1 0\n'
        'f 1/1/1 2/2/1 3/3/1\nf 1/1/1 3/3/1 4/4/1\n', encoding='utf-8')
    display_metadata = copy.deepcopy(quad_metadata)
    display_metadata['guid'] = display_guid
    write_json(display_quad.with_name(display_quad.name+'.meta'), display_metadata)
    add_display_node(root, scene, display_guid, entity)
    write_json(root / project['defaultScene'], scene)
    print(root)


if __name__ == '__main__':
    main()
