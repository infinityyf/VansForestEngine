"""比较真实 UE 采样与导入片段；坐标基来自同源 bind，失败不修改资产。"""
import argparse
import itertools
import json
from pathlib import Path
import struct

import numpy as np

parser = argparse.ArgumentParser()
parser.add_argument('--ue-evidence', type=Path, required=True)
parser.add_argument('--clip', type=Path, required=True)
parser.add_argument('--output', type=Path, required=True)
args = parser.parse_args()
mapping = json.loads((args.ue_evidence / 'ue_bone_mapping.json').read_text(encoding='utf-8'))
samples = json.loads((args.ue_evidence / 'ue_source_face_samples.json').read_text(encoding='utf-8'))
fallbacks = {row['bone'] for row in json.loads(
    (args.ue_evidence / 'inactive_source_track_corrections.json').read_text(encoding='utf-8'))}
raw = args.clip.read_bytes()
assert raw[:6] == b'VCLIP\0'
header_bytes = struct.unpack_from('<I', raw, 10)[0]
header = json.loads(raw[22:22 + header_bytes])
position = 22 + header_bytes
tracks = {}
for bone in header['bones']:
    count = bone['keyframeCount']
    tracks[bone['name']] = np.frombuffer(raw, dtype='<f4', count=count * 11, offset=position).reshape(count, 11).copy()
    position += count * 44
bones = {bone['name']: bone for bone in header['bones']}
names = [row['target'] for row in mapping['mappings']]
source_bind = np.array([mapping['target_refs'][name]['local'][:3] for name in names])
target_bind = np.array([np.array(bones[name]['localTransform']).reshape(4, 4).T[:3, 3] for name in names])
best = None
for perm in itertools.permutations(range(3)):
    for signs in itertools.product([-1, 1], repeat=3):
        basis = np.eye(3)[list(perm)] * np.array(signs)[:, None]
        error = float(np.max(np.abs(source_bind @ basis.T * .01 - target_bind)))
        if best is None or error < best[0]: best = (error, basis)
bind_error, basis = best
assert bind_error < 1.e-5, bind_error

def rotation(quaternion):
    x, y, z, w = quaternion / np.linalg.norm(quaternion)
    return np.array([[1-2*(y*y+z*z), 2*(x*y-z*w), 2*(x*z+y*w)],
                     [2*(x*y+z*w), 1-2*(x*x+z*z), 2*(y*z-x*w)],
                     [2*(x*z-y*w), 2*(y*z+x*w), 1-2*(x*x+y*y)]])

maximum_position = maximum_rotation = maximum_scale = 0.0
sample_count = 0
for index, name in enumerate(names):
    keys = tracks[name]
    assert len(keys), name
    for key in keys:
        frame = min(round(float(key[0]) * samples['fps']), len(samples['frames']) - 1)
        source = np.array(mapping['target_refs'][name]['local'] if name in fallbacks else samples['frames'][frame][index])
        maximum_position = max(maximum_position, float(np.max(np.abs(basis @ source[:3] * .01 - key[1:4]))))
        maximum_rotation = max(maximum_rotation, float(np.max(np.abs(basis @ rotation(source[3:7]) @ basis.T - rotation(key[4:8])))))
        maximum_scale = max(maximum_scale, float(np.max(np.abs(np.abs(basis) @ source[7:] - key[8:]))))
        sample_count += 1
outside = [name for name, keys in tracks.items() if len(keys) and name not in names]
report = dict(bones=header['boneCount'], facialTracks=len(names), nonfacialTracks=outside,
              comparedKeys=sample_count, basis=basis.tolist(), bindPositionErrorMeters=bind_error,
              maximumPositionErrorMeters=maximum_position, maximumRotationMatrixError=maximum_rotation,
              maximumScaleError=maximum_scale, rootMotion=header['rootMotion'],
              nodeTransformChannels=len(header['nodeTransformChannels']))
report['passed'] = not outside and maximum_position < 1.e-5 and maximum_rotation < 1.e-4 and maximum_scale < 1.e-5
args.output.parent.mkdir(parents=True, exist_ok=True)
args.output.write_text(json.dumps(report, indent=2), encoding='utf-8')
print(json.dumps(report, indent=2))
assert report['passed'], report
