"""Audit grass texture dimensions, mip storage and shared material consumers without editing assets."""
import argparse
import json
from collections import defaultdict
from pathlib import Path

from PIL import Image, ImageChops


def read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def guid(value):
    return value.get('guid', '') if isinstance(value, dict) else ''


def mip_layout(width, height, channels, compressed, opaque):
    levels = []
    while True:
        if compressed:
            block_bytes = 8 if channels in (1, 3) or (channels == 4 and opaque) else 16
            size = ((width + 3) // 4) * ((height + 3) // 4) * block_bytes
        else:
            size = width * height * (4 if channels == 3 else channels)
        levels.append(dict(width=width, height=height, bytes=size))
        if width == height == 1:
            return levels
        width, height = max(1, width // 2), max(1, height // 2)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    project = args.project.resolve()
    assets = project / 'Assets'
    index = {}
    for path in assets.rglob('*.meta'):
        meta = read(path)
        identity = meta.get('guid')
        if identity:
            source = path.with_suffix('')
            if identity in index and index[identity][0] != source:
                raise ValueError('Duplicate author asset GUID: ' + identity)
            index[identity] = source, meta

    active_plants = set()
    recipes = []
    for path in (assets / 'Vegetation').glob('*.json'):
        recipe = read(path)
        if 'regions' not in recipe:
            continue
        recipes.append(str(path.relative_to(project)))
        for region in recipe['regions']:
            if not region.get('enabled', True):
                continue
            for layer in region.get('layers', []):
                if layer.get('enabled', True) and layer.get('category') == 'grass':
                    active_plants.add(guid(layer.get('plant')))

    grass_materials = defaultdict(list)
    for identity in sorted(active_plants):
        source, _ = index[identity]
        plant = read(source)
        if plant.get('category') != 'grass':
            raise ValueError('Grass layer references another plant category: ' + str(source))
        for variant in plant.get('variants', []):
            for part in variant.get('parts', []):
                material = guid(part.get('material'))
                if material:
                    grass_materials[material].append(str(source.relative_to(project)))

    consumers = defaultdict(list)
    for path in assets.rglob('*.mat'):
        material = read(path)
        for slot, value in material.get('textures', {}).items():
            for texture in value if isinstance(value, list) else [value]:
                identity = guid(texture)
                if identity:
                    consumers[identity].append(dict(material=str(path.relative_to(project)),
                        shader=material['shader']['guid'], slot=slot))

    selected = defaultdict(list)
    materials = []
    for identity, plants in sorted(grass_materials.items()):
        path, _ = index[identity]
        material = read(path)
        materials.append(dict(path=str(path.relative_to(project)), guid=identity, plants=sorted(set(plants))))
        for slot, texture in material.get('textures', {}).items():
            identity = guid(texture)
            if identity:
                selected[identity].append(dict(material=str(path.relative_to(project)), slot=slot))

    textures = []
    for identity, grass_uses in sorted(selected.items()):
        path, meta = index[identity]
        settings = meta.get('settings', {})
        with Image.open(path) as image:
            width, height = image.size
            mode = image.mode
            red, green, blue, alpha = image.convert('RGBA').split()
            rgb_equal = ImageChops.difference(red, green).getbbox() is None and ImageChops.difference(red, blue).getbbox() is None
            extrema = [value.getextrema() for value in (red, green, blue, alpha)]
        channels = settings.get('importChannel', 4)
        compressed = settings.get('useCompress', True)
        opaque = extrema[3] == (255, 255) and settings.get('mipFilter') not in ('colorCoverage', 'attributeCoverage')
        levels = mip_layout(width, height, channels, compressed, opaque)
        uses = consumers[identity]
        scalar_only = bool(uses) and all(use['shader'] == 'f1d08525-0847-546a-8acc-5230536903fb' and
            use['slot'] in ('RoughnessMap', 'AoMap', 'TranslucencyMap') for use in uses)
        resident_mip = 0
        limit = settings.get('maxResidentDimension', 0)
        while limit and max(levels[resident_mip]['width'], levels[resident_mip]['height']) > limit:
            resident_mip += 1
        resident_levels = levels[resident_mip:]
        if not settings.get('needMip', True):
            resident_levels = resident_levels[:1]
        total = sum(level['bytes'] for level in resident_levels)
        lossless_r8 = scalar_only and rgb_equal and not compressed and channels == 4 and settings.get('colorSpace', '').lower() == 'linear'
        scalar_bytes = sum(level['width'] * level['height'] for level in resident_levels)
        textures.append(dict(guid=identity, path=str(path.relative_to(project)), width=width, height=height,
            sourceMode=mode, settings=settings, channelExtrema=extrema, rgbChannelsEqual=rgb_equal,
            grassConsumers=grass_uses, allMaterialConsumers=uses, scalarOnlyGrassUse=scalar_only,
            residentBaseMip=resident_mip, residentWidth=resident_levels[0]['width'], residentHeight=resident_levels[0]['height'],
            estimatedGpuBytes=total, estimatedMipLevels=resident_levels,
            losslessR8Eligible=lossless_r8, estimatedR8Savings=total-scalar_bytes if lossless_r8 else 0))
    report = dict(scope='Author recipes and import metadata; GPU formats/LOD require native verification',
        project=str(project), recipes=recipes, grassPlantCount=len(active_plants), materials=materials, textures=textures,
        estimatedGpuBytes=sum(texture['estimatedGpuBytes'] for texture in textures),
        estimatedLosslessR8Savings=sum(texture['estimatedR8Savings'] for texture in textures))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding='utf-8')
    print(json.dumps(dict(plants=report['grassPlantCount'], materials=len(materials), textures=len(textures),
        estimatedMiB=report['estimatedGpuBytes']/1048576,
        eligibleR8=sum(texture['losslessR8Eligible'] for texture in textures),
        estimatedR8SavingsMiB=report['estimatedLosslessR8Savings']/1048576)))


if __name__ == '__main__':
    main()
