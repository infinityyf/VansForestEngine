"""只读解码两张砖法线当前BC1 mip0，与原PNG比较角度及块边附加误差。"""
from pathlib import Path
import argparse
import hashlib
import json
import struct
import numpy as np
from PIL import Image


def sha(data):
    return hashlib.sha256(data).hexdigest()


def describe(values):
    return dict(count=int(values.size), mean=float(np.mean(values)),
                median=float(np.median(values)), percentile95=float(np.quantile(values, .95)),
                percentile99=float(np.quantile(values, .99)), maximum=float(np.max(values)))


def normalize(values):
    return values/np.maximum(np.linalg.norm(values, axis=-1, keepdims=True), 1e-12)


def angle(a, b):
    return np.degrees(np.arccos(np.clip(np.sum(a*b, axis=-1), -1, 1)))


def decode_bc1(payload, width, height):
    assert width % 4 == 0 and height % 4 == 0
    blocks = np.frombuffer(payload, dtype=np.uint8).reshape(-1, 8).astype(np.uint32)
    c0, c1 = blocks[:, 0]+blocks[:, 1]*256, blocks[:, 2]+blocks[:, 3]*256
    def endpoint(c):
        r, g, b = (c >> 11) & 31, (c >> 5) & 63, c & 31
        return np.stack([(r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)], axis=1).astype(np.float32)/255
    a, b = endpoint(c0), endpoint(c1)
    palette = np.stack([a, b, (2*a+b)/3, (a+2*b)/3], axis=1)
    three = c0 <= c1
    palette[three, 2] = (a[three]+b[three])/2
    palette[three, 3] = 0
    bits = blocks[:, 4]+blocks[:, 5]*256+blocks[:, 6]*65536+blocks[:, 7]*16777216
    indices = ((bits[:, None] >> (2*np.arange(16, dtype=np.uint32)[None, :])) & 3).astype(int)
    rgb = palette[np.arange(blocks.shape[0])[:, None], indices]
    rgb = rgb.reshape(height//4, width//4, 4, 4, 3).transpose(0, 2, 1, 3, 4).reshape(height, width, 3)
    return rgb, int(np.sum(three[:, None] & (indices == 3)))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--inventory', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    inventory = json.loads(args.inventory.read_text('utf-8-sig'))
    rows = []
    for slot in ['2', '11']:
        texture = next(t for t in inventory['textures'] if any(u['node'].endswith('/Structure') and u['submesh'] == slot and u['role'] == 'normal' for u in t['usedBy']))
        image_path, artifact_path = args.project/texture['path'], args.project/texture['artifact']['path']
        png = image_path.read_bytes()
        assert sha(png) == texture['sourceSha256'], 'Source normal changed since the frozen inventory'
        source = np.asarray(Image.open(image_path).convert('RGB'), dtype=np.float32)/255
        raw = artifact_path.read_bytes()
        version, fmt, width, height, count = struct.unpack_from('<5I', raw, 8)
        assert fmt == 5 and [width, height] == texture['sourceExtent'] and texture['meta']['colorSpace'] == 'linear'
        table, data_offset = struct.unpack_from('<QQ', raw, 40)
        mip_w, mip_h, offset, size = struct.unpack_from('<IIQQ', raw, table)
        assert (mip_w, mip_h) == (width, height)
        payload = raw[data_offset+offset:data_offset+offset+size]
        decoded, black_three_colour = decode_bc1(payload, width, height)
        source_raw, decoded_raw = source*2-1, decoded*2-1
        source_n, decoded_n = normalize(source_raw), normalize(decoded_raw)
        valid = np.linalg.norm(source_raw, axis=2) > .1
        errors = angle(source_n, decoded_n)[valid]
        boundaries, interiors = [], []
        for axis, length in [(1, width), (0, height)]:
            if axis == 1:
                original_edge = angle(source_n[:, 1:], source_n[:, :-1]); compressed_edge = angle(decoded_n[:, 1:], decoded_n[:, :-1])
                boundary = np.broadcast_to((np.arange(1, length) % 4 == 0)[None, :], original_edge.shape)
            else:
                original_edge = angle(source_n[1:], source_n[:-1]); compressed_edge = angle(decoded_n[1:], decoded_n[:-1])
                boundary = np.broadcast_to((np.arange(1, length) % 4 == 0)[:, None], original_edge.shape)
            residual = compressed_edge-original_edge
            boundaries.append(np.stack([original_edge[boundary], compressed_edge[boundary], residual[boundary]], axis=1))
            interiors.append(np.stack([original_edge[~boundary], compressed_edge[~boundary], residual[~boundary]], axis=1))
        boundary, interior = np.concatenate(boundaries), np.concatenate(interiors)
        def edge_report(x):
            return dict(sourceNeighbourAngleDegrees=describe(x[:, 0]), decodedNeighbourAngleDegrees=describe(x[:, 1]),
                        absoluteAdditionalStepDegrees=describe(np.abs(x[:, 2])),
                        positiveAddedStepDegrees=describe(np.maximum(0, x[:, 2])))
        rgba_bytes = sum(m['width']*m['height']*4 for m in texture['artifact']['mipTable'])
        rows.append(dict(submesh=slot, normalGuid=texture['guid'], sourcePath=texture['path'], sourceSha256=sha(png),
                         vtexPath=texture['artifact']['path'], vtexSha256=sha(raw), width=width, height=height,
                         sourceMode=texture['sourceMode'], compression='BC1 linear, four-channel authoring input', mip=0,
                         threeColourBlackIndexPixels=black_three_colour, lowLengthSourceNormalsExcluded=int((~valid).sum()),
                         normalAngularErrorDegrees=describe(errors),
                         angularErrorFractionAbove={str(threshold): float(np.mean(errors > threshold)) for threshold in [1, 2, 5, 10]},
                         blockBoundaries=edge_report(boundary), withinBlocks=edge_report(interior),
                         boundaryMinusInteriorMeanAbsoluteResidualDegrees=float(np.mean(np.abs(boundary[:, 2]))-np.mean(np.abs(interior[:, 2]))),
                         fullMipChainBC1Bytes=texture['artifact']['dataBytes'], hypotheticalUncompressedRGBA8Bytes=rgba_bytes,
                         hypotheticalAdditionalPayloadBytes=rgba_bytes-texture['artifact']['dataBytes']))
    result = dict(date='2026-12-07', type='read_only_current_BC1_normal_quantization_analysis',
                  sceneBaseline=inventory['sceneSha256'], textures=rows,
                  method='Standard CPU BC1 RGB565 endpoint expansion/interpolation; decode current vtex mip0, linear RGB→normalized tangent-space XYZ; compare to untouched PNG. Boundary residual subtracts original PNG neighbour angle before comparing block edges with within-block edges.',
                  limits=['This is current cooked-data quantization, not a GPU hardware decoder readback or temporal sparkle reproduction.',
                          'Source PNGs may already contain prior exporter/game compression. Reported error is only this extra PNG→current vtex BC1 step.',
                          'Pixel errors cannot identify the dominant cause of grey bands, wrong transmission, z-fighting or temporal shimmer.',
                          'A private useCompress=false comparison would preserve PNG pixel dimensions and source bytes; no asset or metadata was changed by this fixture.'])
    result['recommendation'] = dict(
        priority='先修正材质角色和叠面，恢复原砖纹后做原生观察；本量化不把BC1预设为首因。',
        productionChange='本步骤不修改正式法线、metadata或引擎。',
        optionalPrivateComparison='若正确原砖恢复后仍有砖面镜面闪烁，可仅将这两张同尺寸原PNG建立私有useCompress=false对照，保持其余条件一致；是否采用由原生比较决定。',
        hypotheticalAdditionalFullMipPayloadBytes=sum(x['hypotheticalAdditionalPayloadBytes'] for x in rows),
        allocationLimit='上述为理论纹理payload增量，不是实测VMA allocation增量。')
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, ensure_ascii=False, indent=2)+'\n', 'utf-8')
    print(json.dumps({'output': str(args.output), 'textures': [dict(slot=r['submesh'], angular=r['normalAngularErrorDegrees'],
          boundaryResidual=r['blockBoundaries']['absoluteAdditionalStepDegrees']['mean'],
          withinResidual=r['withinBlocks']['absoluteAdditionalStepDegrees']['mean'],
          hypotheticalAdditionalPayloadBytes=r['hypotheticalAdditionalPayloadBytes'])for r in rows]}))


if __name__ == '__main__':
    main()
