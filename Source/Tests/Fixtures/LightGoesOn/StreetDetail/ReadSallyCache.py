"""只读检查当前 VANSMSH v8 实际打包数据；默认结果由调用者明确指定到外层证据目录。"""
from pathlib import Path
import argparse
import hashlib
import json
import struct
import numpy as np


class Cache:
    def __init__(self, path):
        self.data = path.read_bytes()
        self.offset = 0

    def pod(self, fmt):
        result = struct.unpack_from('<' + fmt, self.data, self.offset)
        self.offset += struct.calcsize('<' + fmt)
        return result

    def string(self):
        size, = self.pod('I')
        result = self.data[self.offset:self.offset + size].decode('utf-8')
        self.offset += size
        return result

    def vector(self, dtype):
        count, = self.pod('Q')
        result = np.frombuffer(self.data, dtype=dtype, count=count, offset=self.offset).copy()
        self.offset += count * np.dtype(dtype).itemsize
        return result


def normalized(values):
    length = np.linalg.norm(values, axis=-1)
    return values / np.maximum(length[..., None], 1e-12)


def distribution(values):
    values = np.asarray(values)
    return dict(count=int(values.size), minimum=float(values.min()), maximum=float(values.max()),
                median=float(np.median(values)), percentile05=float(np.quantile(values, .05)),
                percentile95=float(np.quantile(values, .95)), mean=float(values.mean())) if values.size else dict(count=0)


def matrix(transform):
    x, y, z, w = transform['rotation']
    result = np.eye(4)
    result[:3, :3] = np.array([[1-2*(y*y+z*z), 2*(x*y-z*w), 2*(x*z+y*w)],
                               [2*(x*y+z*w), 1-2*(x*x+z*z), 2*(y*z-x*w)],
                               [2*(x*z-y*w), 2*(y*z+x*w), 1-2*(x*x+y*y)]]) @ np.diag(transform['scale'])
    result[:3, 3] = transform['position']
    return result


def inspect(path, world):
    cache = Cache(path)
    assert cache.data[:8] == b'VANSMSH\0'
    cache.offset = 8
    version, flags, sections, tangent, scale = cache.pod('4If')
    assert version == 8 and flags & 1
    cache.offset = 32
    source_size, source_time, source_hash = cache.pod('QqQ')
    rows = []
    all_world = []
    for index in range(sections):
        vertex_count, index_count, stride, section_flags = cache.pod('iiII')
        material, node, node_path = cache.string(), cache.string(), cache.string()
        bind = np.array(cache.pod('16f')).reshape(4, 4, order='F')
        packed = cache.vector('<f2').astype(np.float32).reshape(vertex_count, stride // 2)
        cpu = cache.vector('<f4').reshape(vertex_count, 8)
        uv_cpu = cache.vector('<f4').reshape(vertex_count, 2)
        faces = cache.vector('<i4').reshape(-1, 3)
        assert faces.size == index_count and faces.min() >= 0 and faces.max() < vertex_count
        # 这两栋建筑没有植被骨权重或LOD skin；拒绝猜测其它二进制结构的跨度。
        bones, = cache.pod('Q'); assert bones == 0
        winds, = cache.pod('Q'); assert winds == 0
        maximum_displacement, = cache.pod('f'); assert section_flags == 0
        imported = [cache.string() for _ in range(7)]
        material_parameters = cache.pod('15f')
        positions, uv, normals = packed[:, :3], packed[:, 3:5], packed[:, 5:8]
        points = positions @ world[:3, :3].T + world[:3, 3]
        all_world.append(points)
        row = dict(index=index, material=material, node=node, nodePath=node_path,
                   vertices=vertex_count, triangles=index_count//3, strideBytes=stride,
                   nodeBindIdentity=bool(np.allclose(bind, np.eye(4))),
                   cpuLocalBounds=[cpu[:, :3].min(0).tolist(), cpu[:, :3].max(0).tolist()],
                   packedLocalBounds=[positions.min(0).tolist(), positions.max(0).tolist()],
                   packedWorldBoundsUsingEntityTransform=[points.min(0).tolist(), points.max(0).tolist()],
                   maxPositionQuantizationMetres=float(np.linalg.norm(positions-cpu[:, :3], axis=1).max()),
                   maxUVQuantization=float(np.linalg.norm(uv-uv_cpu, axis=1).max()),
                   packedNormalLength=distribution(np.linalg.norm(normals, axis=1)))
        if stride == 24:
            tangents, handedness = packed[:, 8:11], packed[:, 11]
            normal, tangent_frame = normalized(normals), normalized(tangents)
            row['packedTangentLength'] = distribution(np.linalg.norm(tangents, axis=1))
            row['absoluteNormalDotTangent'] = distribution(np.abs(np.sum(normal*tangent_frame, axis=1)))
            row['degenerateNTFrames'] = int(np.sum(np.linalg.norm(np.cross(normals, tangents), axis=1)<1e-4))
            row['handednessValues'] = sorted(float(x) for x in set(handedness))
            pp, tt = positions[faces], uv[faces]
            e1, e2 = pp[:, 1]-pp[:, 0], pp[:, 2]-pp[:, 0]
            d1, d2 = tt[:, 1]-tt[:, 0], tt[:, 2]-tt[:, 0]
            determinant = d1[:, 0]*d2[:, 1]-d1[:, 1]*d2[:, 0]
            area = np.linalg.norm(np.cross(e1, e2), axis=1)
            good = (np.abs(determinant)>1e-10) & (area>1e-10)
            expected_u = (e1[good]*d2[good, 1, None]-e2[good]*d1[good, 1, None])/determinant[good, None]
            expected_v = (e2[good]*d1[good, 0, None]-e1[good]*d2[good, 0, None])/determinant[good, None]
            ns = normal[faces[good]]
            actual_u = tangent_frame[faces[good]]
            actual_v = normalized(np.cross(ns, actual_u))*handedness[faces[good]][:, :, None]
            eu = np.repeat(expected_u[:, None, :], 3, axis=1)
            ev = np.repeat(expected_v[:, None, :], 3, axis=1)
            eu = normalized(eu-ns*np.sum(eu*ns, axis=2, keepdims=True))
            ev = normalized(ev-ns*np.sum(ev*ns, axis=2, keepdims=True))
            cosine_u = np.sum(eu*actual_u, axis=2).reshape(-1)
            cosine_v = np.sum(ev*actual_v, axis=2).reshape(-1)
            row.update(uvDerivativeValidTriangles=int(good.sum()),
                       uvDegenerateTriangles=int((np.abs(determinant)<=1e-10).sum()),
                       geometryDegenerateTriangles=int((area<=1e-10).sum()),
                       tangentVsCachedGPU_U_Derivative=distribution(cosine_u),
                       bitangentVsCachedGPU_V_Derivative=distribution(cosine_v),
                       reversedUTangentSamples=int((cosine_u<-.1).sum()),
                       reversedVBitangentSamples=int((cosine_v<-.1).sum()))
        rows.append(row)
    assert cache.offset == len(cache.data), (cache.offset, len(cache.data))
    # 只有源bind为I时，实体矩阵直接变换缓存几何的范围才无歧义。
    assert all(x['nodeBindIdentity'] for x in rows)
    all_world = np.concatenate(all_world)
    return dict(path=str(path), sha256=hashlib.sha256(cache.data).hexdigest(), version=version,
                sourceSize=source_size, sourceTimestamp=source_time, sourceHash=str(source_hash),
                tangentImportHeader=tangent, importScale=scale, parsedToExactEOF=True,
                allNodeBindsIdentity=True, sectionCount=sections,
                worldBounds=[all_world.min(0).tolist(), all_world.max(0).tolist()], sections=rows)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--inventory', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    inventory = json.loads(args.inventory.read_text('utf-8-sig'))
    result = dict(date='2026-12-07', type='read_only_current_vmesh_packed_TBN_audit',
                  sceneBaseline=inventory['sceneSha256'], models=[],
                  limits=['Reads current cached packed buffers, not a RenderDoc GPU readback.',
                          'UV correlations use actual quantized cached UV and position, including importer flips.',
                          'Nonzero cross(N,T) proves a frame exists; UV direction quality remains separately reported.'])
    for node in inventory['nodes']:
        model = next(x for x in inventory['models'] if x['guid'] == node['model'])
        entry = inspect(args.project/model['cache']['path'], matrix(node['transform']))
        entry.update(guid=node['model'], name=node['name'])
        result['models'].append(entry)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, ensure_ascii=False, indent=2)+'\n', 'utf-8')
    print(json.dumps({'output': str(args.output), 'models': [dict(guid=x['guid'], sections=x['sectionCount'],
          strides=sorted(set(s['strideBytes']for s in x['sections'])), worldBounds=x['worldBounds'],
          degenerateNT=sum(s.get('degenerateNTFrames',0)for s in x['sections']),
          reversedUVsamples=sum(s.get('reversedUTangentSamples',0)+s.get('reversedVBitangentSamples',0)for s in x['sections']))for x in result['models']]}))


if __name__ == '__main__':
    main()
