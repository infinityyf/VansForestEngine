"""只读新源UV岛/几何清单；不保存输入.blend。"""
import bpy,json,collections
from pathlib import Path
import numpy as np
P=Path('D:/WorkSpace/ForestEngine/LightGoesOnSliceDemoProject');E=P.parent/'EngineDoc/07_Evidence/AssetsBuild/LightGoesOnSedanGlassTwoSided_20261208';E.mkdir(parents=True,exist_ok=True)
ob=next(o for o in bpy.context.scene.objects if o.type=='MESH');me=ob.data;uv=me.uv_layers.active;parent=list(range(len(me.polygons)))
def root(i):
 while parent[i]!=i:parent[i]=parent[parent[i]];i=parent[i]
 return i
edges={}
for face in me.polygons:
 ls=list(face.loop_indices)
 for j,l in enumerate(ls):
  other=ls[(j+1)%len(ls)];key=tuple(sorted([(me.loops[k].vertex_index,*tuple(round(t,6)for t in uv.data[k].uv))for k in [l,other]]))
  if key in edges:parent[root(face.index)]=root(edges[key])
  else:edges[key]=face.index
groups=collections.defaultdict(list)
for f in me.polygons:groups[root(f.index)].append(f.index)
pos=np.array([list(v.co)for v in me.vertices],dtype=np.float32);faces=np.array([list(f.vertices)for f in me.polygons],dtype=np.int32);uvs=np.array([[list(uv.data[l].uv)for l in f.loop_indices]for f in me.polygons],dtype=np.float32)
im=bpy.data.images['Image_0'];pixels=np.empty(len(im.pixels),dtype=np.float32);im.pixels.foreach_get(pixels);pixels=pixels.reshape(im.size[1],im.size[0],4)
rows=[];faceisland=np.zeros(len(faces),dtype=np.int32)
for i,ids in enumerate(sorted(groups.values(),key=lambda a:-len(a))):
 vv=pos[np.unique(faces[ids])];coords=np.mean(uvs[ids],axis=1);ix=np.clip((coords[:,0]*(im.size[0]-1)).astype(int),0,im.size[0]-1);iy=np.clip((coords[:,1]*(im.size[1]-1)).astype(int),0,im.size[1]-1);rgb=np.median(pixels[iy,ix,:3],axis=0);faceisland[ids]=i
 rows.append({'island':i,'triangles':len(ids),'faces':ids,'bounds':[vv.min(0).tolist(),vv.max(0).tolist()],'rgbMedianLinearBlender':rgb.tolist(),'uvBounds':[uvs[ids].min((0,1)).tolist(),uvs[ids].max((0,1)).tolist()]})
np.savez_compressed(E/'source_mesh.npz',positions=pos,faces=faces,uvs=uvs,faceisland=faceisland,normals=np.array([list(f.normal)for f in me.polygons],dtype=np.float32))
(E/'uv_islands.json').write_text(json.dumps(rows,indent=2)+'\n',encoding='utf-8')
print('ISLANDS',len(rows))
for r in rows[:60]:print(r['island'],r['triangles'],np.round(r['bounds'],3).tolist(),np.round(r['rgbMedianLinearBlender'],3).tolist())
