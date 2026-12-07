"""只检查 Blender 衣物形态的 CPU 预览，不能替代原生引擎画面接受。"""
import bpy,sys
from pathlib import Path
from mathutils import Vector

args=sys.argv[sys.argv.index('--')+1:];source=Path(args[0]);output=Path(args[1])
bpy.ops.wm.open_mainfile(filepath=str(source))
for o in bpy.data.objects:
 keep=o.name.startswith(('Hero_Jacket_','Refinement_Hero_Jacket_','Refinement_Hero_Patch_','Chair_'))
 o.hide_render=not keep
origin=Vector((3.010,1.826,0));u=Vector((.848,.530,0));n=Vector((.530,-.848,0))
target=origin+Vector((0,0,.73))

def aim(o,p):o.rotation_euler=(p-o.location).to_track_quat('-Z','Y').to_euler()

cam=bpy.data.objects.new('DCCInspectionCamera',bpy.data.cameras.new('DCCInspectionCamera'));bpy.context.collection.objects.link(cam)
cam.location=origin+n*2.7+u*.42+Vector((0,0,1.14));aim(cam,target);cam.data.type='ORTHO';cam.data.ortho_scale=1.5
scene=bpy.context.scene;scene.camera=cam
for name,p,power,size in [('DCC_Key',origin+n*2-u*1+Vector((0,0,2.6)),180,2),('DCC_Fill',origin+n-u*-1+Vector((0,0,1.8)),50,2)]:
 light=bpy.data.objects.new(name,bpy.data.lights.new(name,'AREA'));bpy.context.collection.objects.link(light);light.data.energy=power;light.data.shape='DISK';light.data.size=size;light.location=p;aim(light,target)
scene.world=bpy.data.worlds.new('DCCInspectionWorld');scene.world.use_nodes=True
scene.world.node_tree.nodes['Background'].inputs['Color'].default_value=(.075,.075,.075,1)
scene.world.node_tree.nodes['Background'].inputs['Strength'].default_value=.5
scene.render.engine='CYCLES';scene.cycles.device='CPU';scene.cycles.samples=24;scene.cycles.use_denoising=True
scene.render.resolution_x=800;scene.render.resolution_y=800;scene.render.resolution_percentage=100
scene.render.image_settings.file_format='PNG';scene.render.filepath=str(output);scene.render.film_transparent=False
scene.use_nodes=False;output.parent.mkdir(parents=True,exist_ok=True)
bpy.ops.render.render(write_still=True)
print('DCC_ONLY_NOT_NATIVE',output)
