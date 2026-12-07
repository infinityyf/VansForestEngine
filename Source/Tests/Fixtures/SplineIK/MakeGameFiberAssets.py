"""为小说效果样例制作灰白多股束和预制断口，复用已验证的骨架。"""
import argparse
import json
import math
import sys
from pathlib import Path
import bpy


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--source", required=True)
    parser.add_argument("--output", required=True)
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])
    bpy.ops.wm.open_mainfile(filepath=str(Path(args.source).resolve()))
    output = Path(args.output).resolve()
    output.mkdir(parents=True, exist_ok=True)
    bpy.context.preferences.filepaths.file_preview_type = "NONE"
    rig = bpy.data.objects["Fiber_A_Armature"]
    for bone in rig.pose.bones:
        for constraint in list(bone.constraints):
            bone.constraints.remove(constraint)
        bone.location = (0, 0, 0)
        bone.rotation_quaternion = (1, 0, 0, 0)
        bone.scale = (1, 1, 1)
    for obj in list(bpy.data.objects):
        if obj != rig:
            bpy.data.objects.remove(obj, do_unlink=True)
    scene = bpy.context.scene
    scene.frame_start, scene.frame_end = 1, 2
    scene.frame_set(1)
    skin = bpy.data.materials.new("WetAshFiber")
    skin.diffuse_color = (.64, .67, .61, 1)
    skin.use_nodes = True
    bsdf = skin.node_tree.nodes.get("Principled BSDF")
    bsdf.inputs["Base Color"].default_value = (.64, .67, .61, 1)
    bsdf.inputs["Roughness"].default_value = .24
    cut = bpy.data.materials.new("DarkRedCut")
    cut.diffuse_color = (.19, .018, .012, 1)
    cut.use_nodes = True
    cut.node_tree.nodes.get("Principled BSDF").inputs["Base Color"].default_value = cut.diffuse_color
    cut.node_tree.nodes.get("Principled BSDF").inputs["Roughness"].default_value = .19
    variants = [("SK_GameFiber", 0, 2.4), ("SK_GameFiber_Root", 0, .64),
                ("SK_GameFiber_Distal", .71, 2.4)]
    metrics = []
    for name, start, end in variants:
        vertices, faces, cap_faces = [], [], []
        # 五股可辨认的小束共用一条骨链；不是逐股新增骨骼/求解器。
        rings, sides = math.ceil((end - start) / (1 / 30)) + 1, 10
        for strand in range(5):
            offset = len(vertices)
            for ring in range(rings):
                z = start + (end - start) * ring / (rings - 1)
                phase = strand * 2 * math.pi / 5 + z * 1.7
                taper = 1 - .72 * (z / 2.4) ** 5
                center_x, center_y = .027 * math.cos(phase) * taper, .027 * math.sin(phase) * taper
                radius = .019 * taper
                for side in range(sides):
                    angle = side * 2 * math.pi / sides
                    vertices.append((center_x + radius * math.cos(angle), center_y + radius * math.sin(angle), z))
            for ring in range(rings - 1):
                for side in range(sides):
                    a = offset + ring * sides + side
                    b = offset + ring * sides + (side + 1) % sides
                    faces.append((a, b, b + sides, a + sides))
            for ring, reverse in [(0, True), (rings - 1, False)]:
                indices = list(range(offset + ring * sides, offset + (ring + 1) * sides))
                if reverse:
                    indices.reverse()
                cap_faces.append(len(faces))
                faces.append(indices)
        data = bpy.data.meshes.new(name)
        data.from_pydata(vertices, [], faces)
        data.update()
        mesh = bpy.data.objects.new(name, data)
        scene.collection.objects.link(mesh)
        data.materials.append(skin)
        data.materials.append(cut)
        for polygon in data.polygons:
            polygon.use_smooth = polygon.loop_total == 4
            if polygon.index in cap_faces and ((start > 0 and polygon.index % (2 + (rings - 1) * sides) == (rings - 1) * sides)
                                                or end < 2.4):
                polygon.material_index = 1
        groups = [mesh.vertex_groups.new(name=f"DEF_Fiber_{i:02d}") for i in range(25)]
        for vertex in data.vertices:
            coordinate = min(24, max(0, vertex.co.z * 10))
            low, high = int(coordinate), min(24, int(coordinate) + 1)
            weight = coordinate - low
            groups[low].add([vertex.index], 1 - weight, "REPLACE")
            if weight and high != low:
                groups[high].add([vertex.index], weight, "REPLACE")
        mesh.parent = rig
        modifier = mesh.modifiers.new("LinearSkin", "ARMATURE")
        modifier.object = rig
        bpy.ops.object.select_all(action="DESELECT")
        rig.select_set(True)
        mesh.select_set(True)
        bpy.context.view_layer.objects.active = rig
        bpy.ops.export_scene.fbx(filepath=str(output / (name + ".fbx")), use_selection=True,
            object_types={"ARMATURE", "MESH"}, add_leaf_bones=False, apply_scale_options="FBX_SCALE_ALL",
            use_armature_deform_only=True, bake_anim=True, bake_anim_use_all_actions=False,
            bake_anim_use_nla_strips=False, bake_anim_simplify_factor=0, axis_forward="Y", axis_up="Z")
        metrics.append({"name": name, "rangeMeters": [start, end], "strands": 5,
                        "vertices": len(vertices), "faces": len(faces), "caps": len(cap_faces)})
        mesh.hide_set(name != "SK_GameFiber")
    bpy.ops.object.select_all(action="DESELECT")
    bpy.ops.mesh.primitive_cylinder_add(vertices=24, radius=.105, depth=.7)
    arm = bpy.context.object
    arm.name = "SM_ForearmProxy"
    bpy.ops.export_scene.fbx(filepath=str(output / "SM_ForearmProxy.fbx"), use_selection=True,
        object_types={"MESH"}, apply_scale_options="FBX_SCALE_ALL", bake_anim=False,
        axis_forward="Y", axis_up="Z")
    arm.hide_set(True)
    bpy.ops.wm.save_as_mainfile(filepath=str(output / "GameFiber_Source.blend"))
    (output / "asset_manifest.json").write_text(json.dumps({"blender": bpy.app.version_string,
        "skeleton": "same unit-scale 25-joint DEF_Fiber chain as base asset", "meshes": metrics,
        "break": "prebuilt gap .64-.71m with physical end faces; no runtime topology editing"}, indent=2), encoding="utf-8")
    print("GAME_FIBER_BLENDER_PASS", metrics)


if __name__ == "__main__":
    main()
