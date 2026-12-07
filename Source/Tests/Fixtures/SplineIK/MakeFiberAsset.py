"""用 Blender 后台制作普通蒙皮测试束；不依赖引擎或打开的 Blender 会话。"""
import argparse
import json
import math
import sys
from pathlib import Path

import bpy
from mathutils import Vector


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--output", required=True)
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])
    output = Path(args.output).resolve()
    output.mkdir(parents=True, exist_ok=True)
    bpy.ops.object.select_all(action="SELECT")
    bpy.ops.object.delete(use_global=False)
    scene = bpy.context.scene
    bpy.context.preferences.filepaths.file_preview_type = "NONE"
    scene.unit_settings.system = "METRIC"
    scene.unit_settings.scale_length = 1.0
    scene.render.fps = 60
    scene.frame_start, scene.frame_end = 1, 2

    sides, rings, length = 16, 73, 2.4
    vertices, faces = [], []
    for ring in range(rings):
        u = ring / (rings - 1)
        # 尖端保留非零封口，根口有适度过渡；不靠体积保持修改器修形。
        radius = .042 * (1 - .65 * u ** 4)
        for side in range(sides):
            angle = 2 * math.pi * side / sides
            vertices.append((radius * math.cos(angle), radius * .9 * math.sin(angle), length * u))
    for ring in range(rings - 1):
        for side in range(sides):
            a = ring * sides + side
            b = ring * sides + (side + 1) % sides
            faces.append((a, b, b + sides, a + sides))
    faces.append(tuple(reversed(range(sides))))
    faces.append(tuple((rings - 1) * sides + side for side in range(sides)))
    data = bpy.data.meshes.new("Fiber_A_Mesh")
    data.from_pydata(vertices, [], faces)
    data.update()
    mesh = bpy.data.objects.new("SK_Fiber_A", data)
    scene.collection.objects.link(mesh)
    uv = data.uv_layers.new(name="UVMap")
    for polygon in data.polygons:
        polygon.use_smooth = polygon.loop_total == 4
        for loop_index in polygon.loop_indices:
            vertex = data.loops[loop_index].vertex_index
            ring, side = divmod(vertex, sides)
            # 四边形接缝一侧使用 1，避免色条跨整幅纹理插值。
            seam = polygon.loop_total == 4 and polygon.index % sides == sides - 1
            uv.data[loop_index].uv = (1.0 if seam and side == 0 else side / sides, ring / (rings - 1))
    image = bpy.data.images.new("Fiber_DebugStripe", width=64, height=512)
    pixels = []
    for y in range(512):
        for x in range(64):
            color = (.95, .30, .06) if x < 12 else (.18, .64, .52)
            if y % 32 < 2:
                color = (.035, .06, .07)
            pixels.extend((*color, 1.0))
    image.pixels.foreach_set(pixels)
    image.filepath_raw = str(output / "Fiber_DebugStripe.png")
    image.file_format = "PNG"
    image.save()
    material = bpy.data.materials.new("M_Fiber_Debug")
    material.use_nodes = True
    bsdf = material.node_tree.nodes.get("Principled BSDF")
    bsdf.inputs["Roughness"].default_value = .38
    texture = material.node_tree.nodes.new("ShaderNodeTexImage")
    texture.image = image
    material.node_tree.links.new(texture.outputs["Color"], bsdf.inputs["Base Color"])
    mesh.data.materials.append(material)

    armature = bpy.data.armatures.new("Fiber_A_Skeleton")
    rig = bpy.data.objects.new("Fiber_A_Armature", armature)
    scene.collection.objects.link(rig)
    bpy.context.view_layer.objects.active = rig
    rig.select_set(True)
    bpy.ops.object.mode_set(mode="EDIT")
    for i in range(25):
        bone = armature.edit_bones.new(f"DEF_Fiber_{i:02d}")
        bone.head = (0, 0, i * .1)
        bone.tail = (0, 0, (i + 1) * .1 if i < 24 else 2.45)
        if i:
            bone.parent = armature.edit_bones[f"DEF_Fiber_{i - 1:02d}"]
            bone.use_connect = True
    bpy.ops.object.mode_set(mode="OBJECT")
    groups = [mesh.vertex_groups.new(name=f"DEF_Fiber_{i:02d}") for i in range(25)]
    for ring in range(rings):
        coordinate = 24 * ring / (rings - 1)
        low = min(24, int(coordinate))
        high = min(24, low + 1)
        blend = coordinate - low
        indices = list(range(ring * sides, (ring + 1) * sides))
        groups[low].add(indices, 1 - blend, "REPLACE")
        if high != low and blend:
            groups[high].add(indices, blend, "REPLACE")
    modifier = mesh.modifiers.new("LinearSkin", "ARMATURE")
    modifier.object = rig
    modifier.use_deform_preserve_volume = False
    mesh.parent = rig

    # 只导出普通骨、蒙皮与短 Neutral 动作；曲线/制作约束留在源工程。
    rig.animation_data_create()
    action = bpy.data.actions.new("A_Fiber_Neutral")
    rig.animation_data.action = action
    for pose_bone in rig.pose.bones:
        pose_bone.rotation_mode = "QUATERNION"
        for frame in (1, 2):
            pose_bone.keyframe_insert(data_path="location", frame=frame)
            pose_bone.keyframe_insert(data_path="rotation_quaternion", frame=frame)
            pose_bone.keyframe_insert(data_path="scale", frame=frame)
    bpy.ops.object.select_all(action="DESELECT")
    rig.select_set(True)
    mesh.select_set(True)
    bpy.context.view_layer.objects.active = rig
    bpy.ops.export_scene.fbx(filepath=str(output / "SK_Fiber_A.fbx"), use_selection=True,
                             object_types={"ARMATURE", "MESH"}, add_leaf_bones=False,
                             apply_scale_options="FBX_SCALE_ALL",
                             use_armature_deform_only=True, bake_anim=True,
                             bake_anim_use_all_actions=False, bake_anim_use_nla_strips=False,
                             bake_anim_simplify_factor=0, axis_forward="Y", axis_up="Z")

    # 可编辑的 DCC 参考 Rig；此曲线不作为引擎曲线资产导出。
    curve_data = bpy.data.curves.new("CTRL_Fiber_Path", "CURVE")
    curve_data.dimensions = "3D"
    curve_data.resolution_u = 24
    spline = curve_data.splines.new("BEZIER")
    spline.bezier_points.add(4)
    for point in spline.bezier_points:
        point.handle_left_type = point.handle_right_type = "AUTO"
    curve = bpy.data.objects.new("CTRL_Fiber_Path", curve_data)
    scene.collection.objects.link(curve)
    constraint = rig.pose.bones["DEF_Fiber_24"].constraints.new("SPLINE_IK")
    constraint.target = curve
    constraint.chain_count = 25
    constraint.y_scale_mode = "NONE"
    scene.frame_end = 360
    for frame in (1, 60, 120, 180, 240, 300, 360):
        progress = min(1.0, max(0.0, (frame - 1) / 119)) if frame <= 240 else (360 - frame) / 120
        hidden = [(0,0,0), (0,0,.27), (.40,0,.30), (1.5,0,.27), (4,0,.27)]
        extended = [(0,0,0), (0,0,.27), (.1,0,.85), (-.18,0,1.6), (.1,0,3.15)]
        for i, point in enumerate(spline.bezier_points):
            point.co = Vector(hidden[i]).lerp(Vector(extended[i]), progress)
            point.keyframe_insert(data_path="co", frame=frame)
    scene.frame_set(180)
    rig.show_in_front = True
    bpy.ops.wm.save_as_mainfile(filepath=str(output / "Fiber_A_Source.blend"))
    manifest = {"blender_version": bpy.app.version_string, "status": "Blender-created source and export; engine import not yet validated",
                "mesh": mesh.name, "vertices": len(vertices), "faces": len(faces), "joints": 25,
                "effective_segments": 24, "bind_length_m": length, "root_up_local": [1,0,0],
                "max_vertex_influences": max(sum(g.weight > 0 for g in vertex.groups) for vertex in mesh.data.vertices),
                "terminal_weighted_vertices": sum(any(g.group == 24 and g.weight > 0 for g in v.groups) for v in mesh.data.vertices),
                "neutral_fbx": "SK_Fiber_A.fbx", "source": "Fiber_A_Source.blend",
                "growth_method": "fixed total length, previously hidden portion emerges through an occluding outlet",
                "dcc_curve": "reference only; ForestEngine uses its own animation node and target inputs"}
    (output / "asset_manifest.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2), encoding="utf-8")
    print("FIBER_BLENDER_ASSET_PASS", json.dumps(manifest, ensure_ascii=False))


if __name__ == "__main__":
    main()
