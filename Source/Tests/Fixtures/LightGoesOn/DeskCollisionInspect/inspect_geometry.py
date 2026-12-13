"""只读解析实际 OBJ、材质子实体和 Physics mesh；不移动或对齐输入。"""
from pathlib import Path
import hashlib
import json
import sys
import numpy as np
from PIL import Image, ImageDraw, ImageFont

sys.stdout.reconfigure(encoding='utf-8')
W = Path('D:/WorkSpace/ForestEngine')
P = W / 'LightGoesOnSliceDemoProject'
E = W / 'EngineDoc/07_Evidence/Physics/LightGoesOnOriginalDeskAlignment_20261211'
E.mkdir(parents=True, exist_ok=True)
scene_path = P / 'Scenes/LightGoesOn.json'
scene_bytes = scene_path.read_bytes()
scene = json.loads(scene_bytes)
by = {e['id']: e for e in scene['entities']}
root = by['956f8a6b-e64f-5061-bfc9-8cf242ab4cc3']
descendants = {root['id']}
while True:
    children = {e['id'] for e in by.values() if (e.get('parent') or {}).get('entityGuid') in descendants}
    if children <= descendants:
        break
    descendants |= children

def rotation(q):
    x, y, z, w = np.array(q) / np.linalg.norm(q)
    return np.array([[1-2*(y*y+z*z), 2*(x*y-z*w), 2*(x*z+y*w)],
                     [2*(x*y+z*w), 1-2*(x*x+z*z), 2*(y*z-x*w)],
                     [2*(x*z-y*w), 2*(y*z+x*w), 1-2*(x*x+y*y)]])

worlds = {}
def world(e):
    if e['id'] in worlds:
        return worlds[e['id']]
    t = next(c['data'] for c in e['components'] if c['type'] == 'Transform')
    m = np.eye(4)
    m[:3, :3] = rotation(t['rotation']) @ np.diag(t['scale'])
    m[:3, 3] = t['position']
    parent = e.get('parent')
    if parent:
        assert parent['kind'] == 'entity'
        m = world(by[parent['entityGuid']]) @ m
    worlds[e['id']] = m
    return m

def active(e):
    return e.get('active', True) and (not e.get('parent') or active(by[e['parent']['entityGuid']]))

physics = next(c for c in root['components'] if c['type'] == 'Physics')
renderers = [(by[k], c) for k in sorted(descendants) for c in by[k]['components']
             if c['type'] == 'ModelRenderer' and c.get('enabled', True) and active(by[k])]
wanted = {c['data']['model']['guid'] for e, c in renderers} | {physics['data']['mesh']}
index = {}
for path in (P/'Assets').rglob('*.meta'):
    try:
        meta = json.loads(path.read_bytes())
        if meta.get('guid') in wanted:
            index[meta['guid']] = (path.with_suffix(''), meta)
    except (ValueError, OSError):
        pass
assert set(index) == wanted

mesh_cache = {}
manifest = []
def mesh(guid):
    if guid in mesh_cache:
        return mesh_cache[guid]
    path, meta = index[guid]
    assert path.suffix.lower() == '.obj', path
    assert meta['settings'].get('sourceUpAxis', 'Y') == 'Y'
    vertices, faces = [], []
    for line in path.read_text('utf-8-sig').splitlines():
        fields = line.split()
        if not fields:
            continue
        if fields[0] == 'v':
            vertices.append([float(x) for x in fields[1:4]])
        elif fields[0] == 'f':
            face = [int(x.split('/')[0]) for x in fields[1:]]
            face = [x-1 if x > 0 else len(vertices)+x for x in face]
            faces.extend([[face[0], face[i], face[i+1]] for i in range(1, len(face)-1)])
    triangles = np.asarray(vertices, dtype=np.float64)[np.asarray(faces)]
    triangles *= meta['settings'].get('scaleFactor', 1)
    mesh_cache[guid] = triangles
    manifest.append(dict(guid=guid, path=path.relative_to(P).as_posix(), triangles=len(triangles),
                         sha256=hashlib.sha256(path.read_bytes()).hexdigest()))
    return triangles

def transformed(triangles, matrix):
    return triangles @ matrix[:3, :3].T + matrix[:3, 3]

render = np.concatenate([transformed(mesh(c['data']['model']['guid']), world(e)) for e, c in renderers])
collision_matrix = world(root).copy()
offset = physics['data'].get('shapeOffset', physics['data'].get('colliderOffset', [0, 0, 0]))
collision_matrix[:3, 3] += collision_matrix[:3, :3] @ np.asarray(offset)
collision = transformed(mesh(physics['data']['mesh']), collision_matrix)

def bounds(triangles):
    low, high = triangles.min((0, 1)), triangles.max((0, 1))
    return dict(minimum=low.tolist(), maximum=high.tolist(), center=((low+high)/2).tolist(), size=(high-low).tolist())

rb, cb = bounds(render), bounds(collision)

def ray_surfaces(triangles, axis, first, second, points):
    t = triangles
    low, high = t.min(1), t.max(1)
    a = t[:, 0]
    b, c = t[:, 1]-a, t[:, 2]-a
    determinant = b[:, first]*c[:, second]-b[:, second]*c[:, first]
    result = []
    for u, v in points:
        selected = ((low[:, first] <= u) & (high[:, first] >= u) &
                    (low[:, second] <= v) & (high[:, second] >= v) & (np.abs(determinant)>1e-12))
        ids = np.flatnonzero(selected)
        x, y = u-a[ids, first], v-a[ids, second]
        s = (x*c[ids, second]-y*c[ids, first])/determinant[ids]
        q = (b[ids, first]*y-b[ids, second]*x)/determinant[ids]
        inside = (s >= -1e-7) & (q >= -1e-7) & (s+q <= 1+1e-7)
        hit = a[ids, axis]+s*b[ids, axis]+q*c[ids, axis]
        hit = hit[inside]
        result.append([float(hit.min()), float(hit.max())] if len(hit) else [np.nan, np.nan])
    return np.asarray(result)

ray_reports = []
for axis, first, second in [(1, 0, 2), (2, 0, 1), (0, 2, 1)]:
    low = np.minimum(rb['minimum'], cb['minimum'])
    high = np.maximum(rb['maximum'], cb['maximum'])
    xs = np.linspace(low[first], high[first], 43)[1:-1]
    ys = np.linspace(low[second], high[second], 31)[1:-1]
    points = np.array(np.meshgrid(xs, ys)).reshape(2, -1).T
    r, c = ray_surfaces(render, axis, first, second, points), ray_surfaces(collision, axis, first, second, points)
    rh, ch = np.isfinite(r[:, 0]), np.isfinite(c[:, 0])
    both = rh & ch
    errors = np.abs(r[both]-c[both]).ravel()
    ray_reports.append(dict(axis='XYZ'[axis], rays=len(points), bothHit=int(both.sum()),
        renderOnly=int((rh & ~ch).sum()), collisionOnly=int((ch & ~rh).sum()),
        surfaceDifferenceMetres=dict(median=float(np.median(errors)), p95=float(np.percentile(errors, 95)), maximum=float(errors.max()))))

report = dict(scope='Saved scene and actual source meshes in world space; not a capture of unsaved Editor state or live PhysX actor poses',
    sceneSHA256=hashlib.sha256(scene_bytes).hexdigest(), rootGuid=root['id'], rootName=root['name'],
    renderEntities=len(renderers), renderTriangles=len(render), collisionTriangles=len(collision),
    rootWorldMatrix=world(root).tolist(), renderBounds=rb, collisionBounds=cb,
    boundsMinimumDifference=(np.array(cb['minimum'])-rb['minimum']).tolist(),
    boundsMaximumDifference=(np.array(cb['maximum'])-rb['maximum']).tolist(),
    boundsCenterDistanceMetres=float(np.linalg.norm(np.array(cb['center'])-rb['center'])), rayComparisons=ray_reports,
    meshes=manifest)
(E/'geometry_comparison.json').write_text(json.dumps(report, ensure_ascii=False, indent=2), 'utf-8')

font = ImageFont.truetype('C:/Windows/Fonts/msyh.ttc', 20)
small = ImageFont.truetype('C:/Windows/Fonts/msyh.ttc', 15)
image = Image.new('RGB', (1800, 1330), '#f5f5f1')
draw = ImageDraw.Draw(image)
draw.text((24, 10), '原办公桌：实际 OBJ + 场景世界变换；未做自动对齐', fill='#151b22', font=font)
draw.text((24, 42), f'蓝：{len(renderers)} 个启用的渲染实体   橙：父节点 Physics 网格   三列使用相同坐标范围', fill='#343a40', font=small)
views = [(0, 2, '俯视 XZ'), (0, 1, '正视 XY'), (2, 1, '侧视 ZY')]
blue, orange = '#2274b5', '#e68020'
for row, (ax, ay, title) in enumerate(views):
    low = np.minimum(render.min((0, 1)), collision.min((0, 1)))[[ax, ay]]
    high = np.maximum(render.max((0, 1)), collision.max((0, 1)))[[ax, ay]]
    for col, (label, parts) in enumerate([('渲染', [(render, blue)]), ('碰撞', [(collision, orange)]), ('叠加', [(render, blue), (collision, orange)])]):
        x0, y0 = 15+600*col, 82+410*row
        draw.text((x0+12, y0), title+' / '+label, fill='#151b22', font=font)
        draw.rectangle((x0+8, y0+35, x0+580, y0+390), outline='#bfc4c8')
        scale = min(530/(high[0]-low[0]), 320/(high[1]-low[1]))
        center = (low+high)/2
        for triangles, color in parts:
            projected = triangles[:, :, [ax, ay]]
            pixels = (projected-center)*[scale, -scale]+[x0+294, y0+210]
            for tri in pixels:
                draw.line([tuple(tri[0]), tuple(tri[1]), tuple(tri[2]), tuple(tri[0])], fill=color, width=1)
        draw.text((x0+14, y0+365), '世界坐标 m：'+str(np.round(low, 3).tolist())+' → '+str(np.round(high, 3).tolist()), fill='#454b50', font=small)
draw.text((24, 1310), '范围：当前磁盘场景；运行时碰撞是否同步仍需读取实际 PhysX actor pose。', fill='#454b50', font=small)
image.save(E/'render_collision_overlay.png')
assert scene_path.read_bytes() == scene_bytes
print(json.dumps({k:v for k,v in report.items() if k not in ['meshes','rootWorldMatrix']}, ensure_ascii=False, indent=2))
print('OVERLAY', E/'render_collision_overlay.png')
