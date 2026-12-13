"""独立 Blender 后台只读解析；禁止执行 .blend 自动脚本，禁止保存原文件。"""
import bpy,sys,json,math,hashlib
from pathlib import Path
from mathutils import Vector
import numpy as np

args=sys.argv[sys.argv.index('--')+1:];kind,out=args[0],Path(args[1]);out.mkdir(parents=True,exist_ok=True)
def value(v):
 try:return list(v)
 except TypeError:return v if isinstance(v,(float,int,str,bool))else str(v)
objects=[]
for obj in bpy.data.objects:
 row={'name':obj.name,'type':obj.type,'parent':obj.parent.name if obj.parent else None,'location':list(obj.location),'rotationEuler':list(obj.rotation_euler),'scale':list(obj.scale),'matrixWorld':[list(r)for r in obj.matrix_world]}
 if obj.type=='MESH':
  me=obj.data;me.calc_loop_triangles();v=np.array([list(obj.matrix_world@p.co)for p in me.vertices]);uv=np.array([list(x.uv)for x in me.uv_layers.active.data])if me.uv_layers.active else np.empty((0,2))
  row.update(mesh=me.name,vertices=len(me.vertices),polygons=len(me.polygons),triangles=len(me.loop_triangles),materials=[s.material.name if s.material else None for s in obj.material_slots],bounds=[v.min(0).tolist(),v.max(0).tolist()],dimensions=(v.max(0)-v.min(0)).tolist(),uvLayers=[x.name for x in me.uv_layers],uvRange=[uv.min(0).tolist(),uv.max(0).tolist()]if len(uv)else None,uvOutside01=int(np.any((uv<0)|(uv>1),axis=1).sum())if len(uv)else 0,negativeDeterminant=obj.matrix_world.determinant()<0,modifiers=[{'name':x.name,'type':x.type}for x in obj.modifiers])
  row['materialFaceCounts']={str(i):sum(p.material_index==i for p in me.polygons)for i in range(len(me.materials))}
 objects.append(row)
materials=[]
for mat in bpy.data.materials:
 row={'name':mat.name,'useNodes':mat.use_nodes,'diffuseColor':list(mat.diffuse_color),'nodes':[],'links':[]}
 if mat.use_nodes:
  for n in mat.node_tree.nodes:
   a={'name':n.name,'type':n.type,'label':n.label}
   if n.type=='TEX_IMAGE':a.update(image=n.image.name if n.image else None,interpolation=n.interpolation,extension=n.extension)
   if n.type in ['BSDF_PRINCIPLED','NORMAL_MAP','BUMP','MAPPING']:
    a['inputs']={s.name:value(s.default_value)for s in n.inputs if hasattr(s,'default_value') and not s.is_linked}
   row['nodes'].append(a)
  row['links']=[{'from':l.from_node.name+'.'+l.from_socket.name,'to':l.to_node.name+'.'+l.to_socket.name}for l in mat.node_tree.links]
 materials.append(row)
images=[]
for im in bpy.data.images:
 if im.type in ['RENDER_RESULT','COMPOSITING']:continue
 row={'name':im.name,'filepath':im.filepath,'resolvedPath':bpy.path.abspath(im.filepath),'size':list(im.size),'channels':im.channels,'colorspace':im.colorspace_settings.name,'packed':bool(im.packed_file),'source':im.source,'hasData':im.has_data,'format':im.file_format}
 if im.packed_file:
  ext={'JPEG':'.jpg','PNG':'.png','OPEN_EXR':'.exr'}.get(im.file_format,'.bin');f=out/('image_'+str(len(images))+ext);f.write_bytes(bytes(im.packed_file.data));row.update(extracted=str(f),sha256=hashlib.sha256(f.read_bytes()).hexdigest())
 images.append(row)
report={'date':'2026-12-08','type':'Read-only .blend inspection','status':'Parsed only; not integrated','kind':kind,'blenderVersion':bpy.app.version_string,'source':bpy.data.filepath,'unitScale':bpy.context.scene.unit_settings.scale_length,'unitSystem':bpy.context.scene.unit_settings.system,'objects':objects,'materials':materials,'images':images}
(out/'audit.json').write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
print('AUDIT_RESULT',json.dumps({'kind':kind,'objects':[(o['name'],o.get('vertices'),o.get('triangles'),o.get('dimensions'))for o in objects],'materialCount':len(materials),'images':images},ensure_ascii=False),flush=True)
# 同一中性工作室光，原模型纹理外观仅用作源资产观察，不当成 Forest 原生验收。
mesh=[o for o in bpy.context.scene.objects if o.type=='MESH']
for o in list(bpy.context.scene.objects):
 if o.type!='MESH':bpy.data.objects.remove(o,do_unlink=True)
lo=Vector(tuple(min((o.matrix_world@Vector(c))[i]for o in mesh for c in o.bound_box)for i in range(3)))
hi=Vector(tuple(max((o.matrix_world@Vector(c))[i]for o in mesh for c in o.bound_box)for i in range(3)))
center=(lo+hi)*.5;span=max(hi-lo)
scene=bpy.context.scene;scene.render.engine='CYCLES';scene.cycles.samples=16;scene.cycles.use_denoising=True;scene.render.resolution_x=960;scene.render.resolution_y=720;scene.render.resolution_percentage=100
scene.world=bpy.data.worlds.new('Audit_Studio');scene.world.use_nodes=True;scene.world.node_tree.nodes.get('Background').inputs['Color'].default_value=(.18,.18,.18,1);scene.world.node_tree.nodes.get('Background').inputs['Strength'].default_value=.6
scene.view_settings.view_transform='AgX';scene.render.image_settings.file_format='PNG'
for name,offset,power,size in [('Key',(-1.2,-1.5,2.4),800,1.5),('Fill',(1.8,.5,1.4),500,1.8)]:
 data=bpy.data.lights.new(name,'AREA');data.energy=power*span*span;data.shape='DISK';data.size=size*span;obj=bpy.data.objects.new(name,data);scene.collection.objects.link(obj);obj.location=center+Vector(offset)*span;obj.rotation_euler=(center-obj.location).to_track_quat('-Z','Y').to_euler()
camera=bpy.data.cameras.new('AuditCamera');co=bpy.data.objects.new('AuditCamera',camera);scene.collection.objects.link(co);scene.camera=co;camera.type='ORTHO';camera.ortho_scale=span*1.35
for name,offset in [('front',(1,-1,.65)),('rear',(-1,1,.65)),('top',(.01,.01,2.5))]:
 co.location=center+Vector(offset)*span*1.8;co.rotation_euler=(center-co.location).to_track_quat('-Z','Y').to_euler();scene.render.filepath=str(out/(name+'.png'));bpy.ops.render.render(write_still=True)
