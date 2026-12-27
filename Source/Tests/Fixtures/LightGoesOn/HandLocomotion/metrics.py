"""Read post-animation poses and express fingertip landmarks in the gun's local frame (cm)."""
import io
import re
import numpy as np
import pandas as pd


def rows(text, key, columns):
    data = '\n'.join(re.findall(key + r',([^\r\n]+?),END', text))
    return pd.read_csv(io.StringIO(data), names=columns.split())


def unit(v):
    return v / np.linalg.norm(v, axis=1, keepdims=True)


def dot(a, b):
    return np.sum(a * b, axis=1)


def relative(a, b):
    u, v = -a[:, :3], b[:, :3]
    return unit(np.column_stack((u*b[:, 3:] + v*a[:, 3:] + np.cross(u, v),
                                 a[:, 3]*b[:, 3] - dot(u, v))))


def gun_space(points, t):
    p = (points - t[['gx', 'gy', 'gz']].values) * 100
    for ax in (2, 1, 0):
        a, b = (ax+1)%3, (ax+2)%3
        theta = np.radians(t[['rx','ry','rz'][ax]].values)
        c, s = np.cos(theta), np.sin(theta)
        p[:, a], p[:, b] = c*p[:, a]+s*p[:, b], c*p[:, b]-s*p[:, a]
    return p


def read(folder):
    text = (folder / 'run.log').read_text(encoding='utf8', errors='replace')
    t = rows(text, 'TRACE', 'frame stage n base phase action time epoch busy aim carry variant left right '
             'ground bottom vx vy vz gx gy gz rx ry rz').set_index('frame')
    h = rows(text, 'HAND', 'frame name x y z qx qy qz qw')
    grouped = {k:g.set_index('frame').reindex(t.index) for k, g in h.groupby('name')}
    xyz = {k:g[['x','y','z']].values for k, g in grouped.items()}
    q = {k:g[['qx','qy','qz','qw']].values for k, g in grouped.items()}
    for side in ('l','r'):
        for finger in ('index','middle','ring','pinky'):
            a,b,c = (xyz[f'{finger}_0{i}_{side}'] for i in (1,2,3))
            t[f'{finger}_{side}'] = np.degrees(np.arccos(np.clip(dot(unit(b-a), unit(c-b)), -1, 1)))
        rel = relative(q['index_metacarpal_'+side], q['pinky_metacarpal_'+side])
        t['arch_'+side] = np.degrees(2*np.arccos(np.clip(np.abs(rel@rel[0]), 0, 1)))
        t['wrist_'+side] = np.linalg.norm(gun_space(xyz['hand_'+side], t), axis=1)
    pos = {k:gun_space(v,t) for k,v in xyz.items()}
    for k in ('weapon_r','index_03_r','middle_02_r','thumb_03_l','thumb_03_r'):
        for i, axis in enumerate('xyz'):
            t[k+'_'+axis] = pos[k][:,i]
    return t, xyz, pos
