"""Generate a self-contained HDR/occlusion scene for native post-process contracts."""
import argparse
import json
import shutil
from pathlib import Path
import uuid

ROOT = Path(__file__).parent / 'Project'
NAMESPACE = uuid.UUID('78117d48-12a7-412f-956e-4a81775d9c62')


def guid(name):
    return str(uuid.uuid5(NAMESPACE, name))


def write(path, value):
    path = ROOT / path
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, indent=2) + '\n', encoding='utf-8')


def asset(path, value, importer):
    identity = guid(path)
    write(path, value if path.endswith('.pprofile') else dict(value, guid=identity))
    write(path + '.meta', dict(guid=identity, importer=importer, version=1, settings={}))
    return identity


def component(name, kind, data):
    return dict(id=guid(name + kind), type=kind, version=1, enabled=True, data=data)


def entity(name, position, scale, extra):
    return dict(id=guid(name), name=name, parent=None, components=[
        component(name, 'Transform', dict(position=position, rotation=[0, 0, 0, 1], scale=scale)), *extra])


def main(sun):
    mesh = 'Assets/Models/Cube.obj'
    (ROOT / mesh).parent.mkdir(parents=True, exist_ok=True)
    # Per-face vertices provide correct flat normals and UV tangents.
    lines = ['o Cube']
    faces = [((1, 0, 0), [(1,-1,-1),(1,1,-1),(1,1,1),(1,-1,1)]),
             ((-1,0,0), [(-1,-1,1),(-1,1,1),(-1,1,-1),(-1,-1,-1)]),
             ((0,1,0), [(-1,1,-1),(-1,1,1),(1,1,1),(1,1,-1)]),
             ((0,-1,0), [(-1,-1,1),(-1,-1,-1),(1,-1,-1),(1,-1,1)]),
             ((0,0,1), [(1,-1,1),(1,1,1),(-1,1,1),(-1,-1,1)]),
             ((0,0,-1), [(-1,-1,-1),(-1,1,-1),(1,1,-1),(1,-1,-1)])]
    for i, (normal, vertices) in enumerate(faces):
        lines += ['v ' + ' '.join(map(str, v)) for v in vertices]
        lines += ['vt 0 0', 'vt 1 0', 'vt 1 1', 'vt 0 1']
        lines += ['vn ' + ' '.join(map(str, normal))]
        for triangle in [(0,1,2),(0,2,3)]:
            lines.append('f ' + ' '.join(f'{i*4+j+1}/{i*4+j+1}/{i+1}' for j in triangle))
    (ROOT / mesh).write_text('\n'.join(lines) + '\n', encoding='utf-8')
    write(mesh + '.meta', dict(guid=guid(mesh), importer='ModelImporter', version=1,
        settings=dict(generateNormals='ifMissing', generateTangents=True, importMaterials=False,
                      importAnimations=False, buildRayTracingData=True, collision='none'), subAssets={}))
    entities = []
    camera = entity('Camera', [496,66.8,381.2], [1,1,1], [
        component('Camera', 'Camera', dict(fov=60, nearClip=0.1, farClip=1000))])
    entities.append(camera)
    patches = [(f'Gray{i}', [489.5,65.9,378.0+i*0.8], [0.04,1.0,0.36], [1,1,1], intensity)
               for i, intensity in enumerate([0.005,0.018,0.06,0.18,0.5,1,4,16,64])]
    for name, position, scale, intensity in [
        ('Foreground', [493,66.0,381.7], [0.05,0.75,0.035], 0.03),
        ('BrightPoint', [489,67.1,380.4], [0.03,0.035,0.035], 128),
        ('Background', [479,65.8,381.2], [0.05,2.5,8], 0.18)]:
        patches.append((name, position, scale, [0.7,0.9,1.0], intensity))
    for name, position, scale, color, intensity in patches:
        decal = sun is not None and name == 'Gray0'
        parameters = dict(albedo=[.3,.2,.1], opacity=.6, colorWeight=.65, normalWeight=0,
                          roughnessWeight=.24, roughness=.48, sortPriority=10) if decal else dict(emissive_color=color, emissive_intensity=intensity)
        material = asset(f'Assets/Materials/{name}.mat', dict(schemaVersion=2,
            shader=dict(guid='740e0715-dc98-5662-be39-08e7d51a8c65' if decal else '8615ca80-1022-5077-8a75-ad4ba6963036'),
            parameters=parameters, textures={}), 'MaterialImporter')
        renderer = dict(model=dict(guid=guid(mesh)), materialOverrides=dict(default=dict(guid=material)),
                        castShadows=not decal, receiveShadows=True, renderType='decal' if decal else 'opaque',
                        rayTracingMode='disabled' if decal else 'off')
        entities.append(entity(name, position, scale, [component(name, 'ModelRenderer', renderer)]))
    profile = asset('Assets/Neutral.pprofile', dict(colorGrading=dict(saturation=1.0)), 'PostProcessProfileImporter')
    # Both spatial and camera scopes go through the production loader and snapshot path.
    entities.append(entity('UnboundVolume', [0,0,0], [1,1,1], [component('UnboundVolume','PostProcessVolume',
        dict(profile=dict(guid=profile), fields=['colorGrading.saturation'], shape='Unbound', priority=0))]))
    camera['components'].append(component('Camera','PostProcessVolume',
        dict(profile=dict(guid=profile), fields=['colorGrading.saturation'], scope='Camera')))
    for item in entities:
        if item['name'] in ['Camera', 'UnboundVolume']:
            continue
        transform = item['components'][0]['data']
        x, y, z = transform['position']
        transform['position'] = [496 + z - 381.2, 133.6 - y, 381.2 + x - 496]
        transform['scale'][0], transform['scale'][2] = transform['scale'][2], transform['scale'][0]
    scene = json.loads((ROOT / 'Scenes/Main.json').read_text(encoding='utf-8'))
    if sun:
        entities.append(sun)
        for key in ('skyLighting', 'physicalAtmosphere'):
            scene['settings']['environment'][key]['enabled'] = True
    scene.update(sceneGuid=guid('scene'), entities=entities)
    write('Scenes/Main.json', scene)
    print(ROOT)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--presentation', type=Path, nargs=2, metavar=('OUTPUT', 'LIGHT_SCENE'))
    request = parser.parse_args().presentation
    sun = None
    if request:
        output, source = request
        if output.resolve().is_relative_to(ROOT.resolve()):
            parser.error("Choose a new output outside the fixture")
        sun = next((item for item in json.loads(source.read_bytes())['entities'] if not item.get('parent') and
                    any(c['type'] == 'DirectionalLight' and c['enabled'] for c in item['components'])), None)
        if not sun:
            parser.error("An enabled root directional light is required")
        ROOT = shutil.copytree(ROOT, output, ignore=shutil.ignore_patterns('Builds', 'Library'))
    main(sun)
