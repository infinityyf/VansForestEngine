"""DCC 候选的非服装内容保持与尺度检查；不是原生视觉接受。"""
import bpy,sys,json,hashlib,math
from pathlib import Path
from mathutils import Vector
from mathutils.bvhtree import BVHTree
args=sys.argv[sys.argv.index('--')+1:];source,candidate,output=map(Path,args)
prefixes=('Hero_Jacket_','Refinement_Hero_Jacket_','Refinement_Hero_Patch_')

def capture(path):
 bpy.ops.wm.open_mainfile(filepath=str(path));rows={}
 for o in bpy.data.objects:
  if o.name.startswith(prefixes):continue
  h=hashlib.sha256();h.update(o.type.encode());h.update(repr(tuple(tuple(float(v)for v in row)for row in o.matrix_world)).encode())
  if o.type=='MESH':
   for v in o.data.vertices:h.update(repr(tuple(v.co)).encode())
   for p in o.data.polygons:h.update(repr(tuple(p.vertices)).encode())
   h.update(repr([m.name if m else None for m in o.data.materials]).encode())
  rows[o.name]=h.hexdigest()
 return rows

before=capture(source);after=capture(candidate)
changed=sorted(k for k in before.keys()|after.keys()if before.get(k)!=after.get(k))
deps=bpy.context.evaluated_depsgraph_get();rows=[];finite=True
for o in bpy.data.objects:
 if not o.name.startswith(prefixes)or o.type not in ['MESH','CURVE']:continue
 ev=o.evaluated_get(deps);m=ev.to_mesh();m.calc_loop_triangles();vertices=[ev.matrix_world@v.co for v in m.vertices]
 finite&=all(math.isfinite(x)for v in vertices for x in v)
 rows.append(dict(name=o.name,vertices=len(m.vertices),triangles=len(m.loop_triangles),minZ=min(v.z for v in vertices),maxZ=max(v.z for v in vertices),materials=[a.name for a in m.materials if a]))
 ev.to_mesh_clear()
patch=next(r for r in rows if r['name']=='Refinement_Hero_Jacket_BlackCuffPatch')
shoulders=[r for r in rows if r['name'].startswith('Refinement_Hero_Jacket_Shoulder_')]
# 肩部外侧会自然低于横梁，不能以整片 minZ 当作支撑点。
# 对真正位于椅背横梁上方的求值顶点向下查询实际碰撞几何。
rail=bpy.data.objects['Chair_BackTopRail'];tree=BVHTree.FromObject(rail,deps);inverse=rail.matrix_world.inverted();support=[]
for o in bpy.data.objects:
 if not o.name.startswith('Refinement_Hero_Jacket_Shoulder_'):continue
 ev=o.evaluated_get(deps);m=ev.to_mesh()
 for v in m.vertices:
  world=ev.matrix_world@v.co;start=world+Vector((0,0,.10));local=inverse@start;direction=(inverse.to_3x3()@Vector((0,0,-1))).normalized()
  hit,normal,index,distance=tree.ray_cast(local,direction,.5)
  if hit is not None:support.append(world.z-(rail.matrix_world@hit).z)
 ev.to_mesh_clear()
checks=dict(nonGarmentObjectsUnchanged=not changed,finiteGeometry=finite,cuffAboveWindowSill=patch['minZ']>.69,
 shoulderSupportedAtChairRail=bool(support)and -.004<=min(support)<.012 and max(support)<.035,
 existingNativeMaterialsOnly=all((source.parents[2]/'Assets/Slice/Materials'/f'{m}.mat').exists()for r in rows for m in r['materials']))
report=dict(date='2026-12-03',type='DCCClueGarmentCandidateGeometryCheck',status='PASS'if all(checks.values())else'FAIL',
 scope='DCC non-garment meshes/transforms/material identity, finite geometry and clue/support dimensions; not native appearance, source texture pixels, collisions, performance or gameplay acceptance',
 source=str(source),candidate=str(candidate),checks=checks,changedNonGarmentObjects=changed,nonGarmentObjects=len(before),garmentTriangles=sum(r['triangles']for r in rows),
 supportRayHits=len(support),supportMinGapMeters=min(support)if support else None,supportMaxGapMeters=max(support)if support else None,garmentObjects=rows)
output.parent.mkdir(parents=True,exist_ok=True);output.write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
print(json.dumps({k:v for k,v in report.items()if k!='garmentObjects'},ensure_ascii=False));assert report['status']=='PASS'
