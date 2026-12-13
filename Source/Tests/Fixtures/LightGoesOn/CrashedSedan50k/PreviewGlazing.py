"""离线正交识别车窗边界；只保存诊断图，不写模型。"""
import bpy,json,sys
from pathlib import Path
from mathutils import Vector
from bpy_extras.object_utils import world_to_camera_view
P=Path('D:/WorkSpace/ForestEngine/LightGoesOnSliceDemoProject');E=P.parent/'EngineDoc/07_Evidence/AssetsBuild/LightGoesOnSedanGlassTwoSided_20261208';E.mkdir(parents=True,exist_ok=True)
mode=sys.argv[sys.argv.index('--')+1]if'--'in sys.argv else'diagnose'
ob=next(o for o in bpy.context.scene.objects if o.type=='MESH')
if mode=='clipped':
 bpy.data.objects.remove(ob,do_unlink=True);bpy.ops.import_scene.gltf(filepath=str(P/'Assets/Slice/CrashedSedan50k20261208/CrashedSedan50k.glb'));ob=next(o for o in bpy.context.scene.objects if o.type=='MESH');scl=2.4835063165798053;off=2.61149001121521-.9506564140319824*scl;mid=(-.4167669713497162+.4158085882663727)/2
 for v in ob.data.vertices:x,y,z=ob.matrix_world@v.co;v.co=((-y+off)/scl,x/scl+mid,z/scl-.3042048513889313)
 ob.matrix_world.identity()
me=ob.data;assigned=[f.material_index for f in me.polygons]
for o in list(bpy.context.scene.objects):
 if o!=ob:bpy.data.objects.remove(o,do_unlink=True)
mat=bpy.data.materials.new('DiagnosticTexture');mat.use_nodes=True;n=mat.node_tree.nodes;n.clear();out=n.new('ShaderNodeOutputMaterial');em=n.new('ShaderNodeEmission');tex=n.new('ShaderNodeTexImage');tex.image=bpy.data.images['Image_0'];mat.node_tree.links.new(tex.outputs['Color'],em.inputs['Color']);mat.node_tree.links.new(em.outputs[0],out.inputs[0]);me.materials.clear();me.materials.append(mat)
if mode=='clipped':
 glass=bpy.data.materials.new('SelectedGlass');glass.diffuse_color=(.02,.85,.35,1);glass.use_nodes=True;bs=glass.node_tree.nodes.get('Principled BSDF');bs.inputs['Base Color'].default_value=(.02,.85,.35,1);bs.inputs['Emission Color'].default_value=(.02,.85,.35,1);bs.inputs['Emission Strength'].default_value=1;me.materials.append(glass)
 for f in me.polygons:f.material_index=assigned[f.index]
s=bpy.context.scene;s.render.engine='CYCLES';s.cycles.samples=1;s.render.resolution_x=1600;s.render.resolution_y=800;s.render.resolution_percentage=100;s.view_settings.view_transform='Standard';s.world.color=(.04,.04,.04);s.render.film_transparent=True;s.render.image_settings.color_mode='RGBA'
data=bpy.data.cameras.new('IdentificationCamera');cam=bpy.data.objects.new('IdentificationCamera',data);s.collection.objects.link(cam);s.camera=cam;data.type='ORTHO';result={}
for name,pos,scale in [('sideNegativeY',(0,-4,0),2.1),('sidePositiveY',(0,4,0),2.1),('frontNegativeX',(-4,0,.13),1.05),('rearPositiveX',(4,0,.13),1.05)]:
 cam.location=pos;target=Vector((0,0,0 if name.startswith('side')else.13));cam.rotation_euler=(target-cam.location).to_track_quat('-Z','Y').to_euler();data.ortho_scale=scale;bpy.context.view_layer.update();s.render.filepath=str(E/(mode+'_'+name+'.png'));bpy.ops.render.render(write_still=True)
 # Image mapping makes later polygon selection an observed pixel-to-surface projection.
 mapping=[]
 for p in [(0,0,0),(.5,0,0),(0,0,.25),(0,.25,0)]:
  q=world_to_camera_view(s,cam,Vector(p));mapping.append({'source':p,'pixel':[q.x*1600,(1-q.y)*800]})
 result[name]={'camera':list(pos),'orthographicScale':scale,'mapping':mapping}
(E/(mode+'_projections.json')).write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')
