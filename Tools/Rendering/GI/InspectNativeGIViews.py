"""Inspect linear native Editor GI readbacks; generated views are diagnostic only."""
import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw
from CheckFixedWorldDirectionalRun import check_guide_luminance


def statistics(values):
    finite = np.isfinite(values)
    clean = values[finite].astype(np.float64)
    return dict(samples=int(values.size), nonfinite=int((~finite).sum()),
                zeroFraction=float(np.mean(clean == 0)) if clean.size else None,
                mean=float(clean.mean()) if clean.size else None,
                percentiles=np.percentile(clean, [0, 50, 90, 95, 99, 100]).tolist() if clean.size else [])


def view(rgb, exposure):
    # 仅可视化采用 Reinhard+sRGB，不改动引擎曝光或原始线性读回。
    value = np.maximum(np.nan_to_num(rgb.astype(np.float32)), 0) * exposure
    value = value / (1 + value)
    value = np.where(value <= .0031308, 12.92 * value, 1.055 * value ** (1 / 2.4) - .055)
    return Image.fromarray(np.uint8(np.clip(value * 255, 0, 255)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--capture', required=True, type=Path)
    args = parser.parse_args()
    root = args.capture
    metadata = json.loads((root / 'capture.json').read_text(encoding='utf-8'))
    arrays = {}
    for name, spec in metadata['images'].items():
        arrays[name] = np.memmap(root / (name + '.bin'), mode='r', dtype=spec['dtype'],
                                shape=(spec['layers'], spec['height'], spec['width'], spec['components']))
    position, normal = arrays['position'][0], arrays['normal'][0]
    valid = (position[..., 3] > 0) & (np.linalg.norm(normal[..., :3].astype(np.float32), axis=-1) > .1)
    report = dict(scope='Linear readback inspection, not visual/FPS acceptance',
                  renderFrame=metadata['renderFrame'], receivingPixels=int(valid.sum()), images={})
    for name in ('albedo', 'material', 'gtao', 'diffuseExitant', 'finalDisplayLinear', 'exposureEV'):
        if name in arrays:
            report['images'][name] = statistics(arrays[name])
    if 'guideLuminance' in arrays:
        report['images']['guideLuminance'] = check_guide_luminance(
            arrays['guideLuminance'][..., 0], arrays['partitionRadiance'], arrays['partitionLeaves'][..., 0])
    sheet = Image.new('RGB', (960 * 3, 564 * 2), '#202020')
    draw = ImageDraw.Draw(sheet)
    for column, name in enumerate(('raw', 'temporal', 'filtered')):
        value = arrays[name][0]
        mask = valid if value.shape[:2] == valid.shape else np.ones(value.shape[:2], dtype=bool)
        report['images'][name] = dict(rgb=statistics(value[..., :3][mask]), alpha=statistics(value[..., 3][mask]))
        for row, exposure in enumerate((1, 16)):
            image = view(value[..., :3], exposure)
            image.save(root / f'{name}_view_x{exposure}.png')
            image = image.resize((960, 540), Image.Resampling.LANCZOS)
            sheet.paste(image, (column * 960, row * 564 + 24))
            draw.text((column * 960 + 8, row * 564 + 6), f'{name}: diagnostic Reinhard x{exposure}, sRGB', fill='white')
    sheet.save(root / 'ssgi_stages.png')
    for name in ('cacheRadiance', 'partitionRadiance'):
        if name not in arrays:
            continue
        value = arrays[name]
        report['images'][name] = dict(rgb=statistics(value[..., :3]), alpha=statistics(value[..., 3]))
        anchor_y = np.minimum(np.arange(value.shape[1]) * 16 + 8, valid.shape[0] - 1)
        anchor_x = np.minimum(np.arange(value.shape[2]) * 16 + 8, valid.shape[1] - 1)
        anchor_valid = valid[np.ix_(anchor_y, anchor_x)]
        if name == 'partitionRadiance':
            anchor_valid &= arrays['partitionLeaves'][0, ..., 0] != np.uint32(0xffffffff)
        samples = value[:31] if name == 'partitionRadiance' else value
        active = np.broadcast_to(anchor_valid, samples.shape[:-1])
        known = np.abs(samples[..., 3]) >= .5
        report['images'][name]['activeRGB'] = statistics(samples[..., :3][active])
        report['images'][name]['unknownFraction'] = float(np.mean(~known[active])) if active.any() else None
        report['images'][name]['knownBlackFraction'] = float(np.mean(
            (np.max(samples[..., :3], axis=-1)[active & known]) == 0)) if (active & known).any() else None
        # 每个方向独立绘制，保持角域索引可核对，避免角度平均掩盖零值。
        cols = 8
        rows = (value.shape[0] + cols - 1) // cols
        sheet = Image.new('RGB', (240 * cols, 160 * rows), '#202020')
        draw = ImageDraw.Draw(sheet)
        for layer in range(value.shape[0]):
            tile = view(value[layer, ..., :3], 16).resize((240, 136), Image.Resampling.NEAREST)
            x, y = layer % cols * 240, layer // cols * 160
            sheet.paste(tile, (x, y + 24))
            draw.text((x + 4, y + 5), f'direction {layer}: x16', fill='white')
        sheet.save(root / f'{name}_directions.png')
    for region in metadata['regions']:
        index = region['index']
        state = np.fromfile(root / f'probeState_{index}.bin', dtype=np.float32).reshape(-1, 12)
        words = state.view(np.uint32)
        published = words[:, 8] == 1
        contributes = published & (state[:, 3] > 0)
        row = dict(published=int(published.sum()), contributes=int(contributes.sum()),
                   targetOffset=statistics(state[published, :3]), traceOffset=statistics(state[published, 4:7]))
        for field in ('worldIrradiance', 'worldRadiance', 'worldVisibility'):
            name = f'{field}_{index}'
            value = arrays[name]
            row[field] = statistics(value[..., :min(3, value.shape[-1])])
            tile = 7 if field == 'worldIrradiance' else 12
            # 物理槽每页 16x16；只统计已发布且几何可贡献的 tile 内部。
            tiles = value.reshape(value.shape[0], value.shape[1] // tile, tile,
                                  value.shape[2] // tile, tile, value.shape[3]).transpose(0, 1, 3, 2, 4, 5)
            tiles = tiles.reshape(-1, tile, tile, value.shape[3])
            assert len(tiles) == len(state)
            row[field + 'Contributing'] = statistics(tiles[contributes, 1:-1, 1:-1, :min(3, value.shape[-1])])
            if value.shape[-1] < 3:
                continue
            cols = 10
            rows = (value.shape[0] + cols - 1) // cols
            sheet = Image.new('RGB', (192 * cols, 212 * rows), '#202020')
            draw = ImageDraw.Draw(sheet)
            for layer in range(value.shape[0]):
                tile = view(value[layer, ..., :3], 16).resize((192, 192), Image.Resampling.NEAREST)
                x, y = layer % cols * 192, layer // cols * 212
                sheet.paste(tile, (x, y + 20))
                draw.text((x + 4, y + 4), f'page {layer}: x16', fill='white')
            sheet.save(root / f'{name}_pages.png')
        report[f'world_{index}'] = row
    (root / 'inspection.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
