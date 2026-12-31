"""组装独立 Spline IK 演示项目；只写指定测试项目，不改参考项目。"""
import argparse
import copy
import json
import math
import shutil
import uuid
from pathlib import Path


NAMESPACE = uuid.UUID("eca07743-19f8-40e0-91ea-d80b288c0ad2")


def guid(name):
    return str(uuid.uuid5(NAMESPACE, name))


def write(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def metadata(path, importer, identity, settings=None):
    meta_path = Path(str(path) + ".meta")
    if meta_path.exists():
        assert json.loads(meta_path.read_text(encoding="utf-8-sig"))["guid"] == identity
        return  # 保留正式 Import 产生的 subAssets 与当前导入配置。
    write(meta_path, {"guid": identity, "importer": importer,
                                       "version": 1, "settings": settings or {}, "subAssets": {}})


def goal(parameter):
    return {"id": "", "source": "parameters", "binding": "", "boneName": "", "poleBoneName": "",
            "poleOffsetLocal": [0, 0, 0], "positionParameter": parameter, "rotationParameter": "",
            "weightParameter": "", "weightCurve": "", "offsetWeightCurve": "",
            "fixedPositionModel": [0, 0, 0], "fixedRotationModel": [0, 0, 0, 1],
            "fixedPositionWeight": 1, "fixedRotationWeight": 0}


def node(identity, kind, properties, x):
    return {"id": identity, "name": kind, "type": kind, "posX": x, "posY": 100, "properties": properties}


def component(owner, kind, data):
    return {"id": guid(owner + "/" + kind), "type": kind, "version": 1, "enabled": True, "data": data}


def entity(name, position, components=(), scale=(1, 1, 1), rotation=(0, 0, 0, 1)):
    return {"id": guid(name), "name": name, "parent": None,
            "components": [component(name, "Transform", {"position": position, "rotation": rotation,
                                                         "scale": scale}), *components]}


def renderer(model, material, multi=False):
    value = {"model": {"guid": model}, "castShadows": True, "receiveShadows": True,
            "rayTracingMode": "off", "visibilityMask": 4294967295, "materialOverrides": {},
            "orphanOverrides": {}, "sourceNode": None, "renderType": "opaque"}
    if multi:
        value["submeshMaterialOverrides"] = {"0": {"guid": material}}
    else:
        value["materialOverrides"] = {"default": {"guid": material}}
    return value


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--project", required=True)
    parser.add_argument("--reference-project", required=True)
    args = parser.parse_args()
    project, reference = Path(args.project).resolve(), Path(args.reference_project).resolve()
    assert project != reference and (project / "Assets/Fiber/SK_Fiber_A.fbx").is_file()
    config = json.loads((reference / "ForestProject.json").read_text(encoding="utf-8-sig"))
    config["projectName"] = "SplineIKTestProject"
    config["defaultScene"] = "Scenes/SplineIK.json"
    config["scriptSearchPaths"] = ["Scripts"]
    write(project / "ForestProject.json", config)
    for source in (reference / "ProjectSettings").glob("*.json"):
        value = json.loads(source.read_text(encoding="utf-8-sig"))
        if source.name == "RenderSettings.json":
            value["projectRenderPasses"] = []
        write(project / "ProjectSettings" / source.name, value)
    # 当前 ProjectConfig 需要的三个标准模型引用，保留其正式来源 GUID。
    wanted = set(config["runtimeAssetBindings"].values())
    for path in (reference / "Assets/Models").rglob("*.meta"):
        value = json.loads(path.read_text(encoding="utf-8-sig"))
        if value.get("guid") in wanted:
            source = Path(str(path)[:-5])
            target = project / "Assets/Primitives" / source.name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, target)
            shutil.copyfile(path, Path(str(target) + ".meta"))
            wanted.remove(value["guid"])
    assert not wanted, wanted
    fiber = project / "Assets/Fiber"
    model_guid, rig_guid, animator_guid = guid("fiber-model"), guid("fiber-rig"), guid("fiber-animator")
    metadata(fiber / "SK_Fiber_A.fbx", "ModelImporter", model_guid,
             {"scaleFactor": 1, "sourceUpAxis": "auto", "sourceUnit": "auto", "generateNormals": "ifMissing",
              "generateTangents": True, "flipUV": True, "importMaterials": False, "importAnimations": True,
              "keepCpuMeshData": False, "buildRayTracingData": False, "collision": "none"})
    metadata(fiber / "Fiber_DebugStripe.png", "TextureImporter", guid("stripe-texture"),
             {"useCompress": False, "needMip": True, "scaleFactor": 1})
    rig = {"assetKind": "animationRig", "name": "Fiber Spline Rig", "skeletonGuid": model_guid,
           "modelAxes": {"forward": [0, 1, 0], "up": [0, 0, 1]}, "semanticBones": {}, "sockets": [],
           "attachmentProfiles": [], "goals": [], "chains": [], "jointLimits": [], "contacts": [],
           "rotationDistributions": [], "splineChains": [{"id": "fiber_main",
               "bones": [f"DEF_Fiber_{i:02d}" for i in range(25)], "rootUpAxisLocal": [1, 0, 0]}]}
    write(fiber / "Fiber_A.vanimrig", rig)
    metadata(fiber / "Fiber_A.vanimrig", "AnimationRigImporter", rig_guid)
    material = {"schemaVersion": 2, "guid": guid("fiber-material"), "shader": {"guid": "174db234-e121-565f-9639-c976e9427e87"},
                "parameters": {"albedo": [1, 1, 1], "roughness": .48, "metallic": 0, "ao": 1},
                "textures": {"BaseMap": {"guid": guid("stripe-texture")}}}
    write(fiber / "Fiber_A.mat", material)
    metadata(fiber / "Fiber_A.mat", "MaterialImporter", material["guid"])
    floor_material = copy.deepcopy(material)
    floor_material.update(guid=guid("floor-material"), textures={})
    floor_material["parameters"].update(albedo=[.20, .23, .25], roughness=.8)
    write(fiber / "Floor.mat", floor_material)
    metadata(fiber / "Floor.mat", "MaterialImporter", floor_material["guid"])

    animator = json.loads((reference / "Assets/Props/Bow/Bow.vanimator").read_text(encoding="utf-8-sig"))
    animator.update(name="Fiber Spline Demo", animationRigGuid=rig_guid, normalizeRootPose=False)
    animator["defaultGraphSetId"] = "fiber"
    animator["graphSets"] = [{"id": "fiber", "name": "Fiber", "bindings": [
        {"enabled": True, "graphId": "fiber-neutral", "layerId": "fiber-base"}]}]
    animator["layers"][0].update(id="fiber-base", name="Fiber Base")
    clips = sorted(fiber.rglob("*.vclip.meta"))
    clip_guid = json.loads(clips[0].read_text(encoding="utf-8-sig"))["guid"] if clips else guid("pending-neutral-clip")
    clip_hint = str(Path(str(clips[0])[:-5]).relative_to(project)).replace("\\", "/") if clips else ""
    animator["clips"] = [{"name": "Neutral", "asset": {"guid": clip_guid, "pathHint": clip_hint}}]
    animator["parameters"] = [{"name": "FiberWeight", "type": "float", "default": 1},
                              {"name": "FiberTwist", "type": "float", "default": 0}]
    points = [(0,0,.27), (.40,0,.30), (1.5,0,.27), (4,0,.27)]
    animator["parameters"] += [{"name": f"FiberPoint{i + 1}", "type": "vector3", "default": list(p)} for i, p in enumerate(points)]
    pose_graph = animator["graphs"][0]
    pose_graph.update(id="fiber-neutral", name="Neutral")
    pose_graph["graph"]["nodes"][0]["name"] = "Neutral"
    pose_graph["graph"]["nodes"][0]["properties"] = {"clipName": "Neutral", "loop": True, "rootMotion": False, "speed": 1}
    properties = {"profile": "fiber_main", "controlPoints": [goal(f"FiberPoint{i + 1}") for i in range(4)],
                  "weight": 1, "rollDegrees": 0, "startTwistDegrees": 0, "endTwistDegrees": 0,
                  "positionTolerance": .001, "weightParameter": "FiberWeight", "rollParameter": "",
                  "startTwistParameter": "", "endTwistParameter": "FiberTwist"}
    animator["graphs"].append({"id": "fiber-post", "name": "Fiber Spline", "role": "targetPostProcess",
                              "graph": {"nodes": [node(1, "TargetPoseInput", {}, 100), node(2, "SplineIK", properties, 400), node(3, "Output", {}, 700)],
                                        "links": [{"id": 1, "fromNode": 1, "fromPin": 0, "toNode": 2, "toPin": 0},
                                                  {"id": 2, "fromNode": 2, "fromPin": 0, "toNode": 3, "toPin": 0}]}})
    animator["editor"] = {"previewModel": {"guid": model_guid, "pathHint": "Assets/Fiber/SK_Fiber_A.fbx"}}
    write(fiber / "Fiber_A.vanimator", animator)
    metadata(fiber / "Fiber_A.vanimator", "AnimatorControllerImporter", animator_guid)
    animation = {"mesh_group": "SK_Fiber_A", "animator": {"guid": animator_guid}, "rig": {"guid": rig_guid},
                 "root_motion": False, "extract_graph_root_motion": False, "normalize_root_pose": False,
                 "targetBindings": []}
    entities = [entity("Fiber_A", [0,-.55,0], [component("Fiber_A", "ModelRenderer", renderer(model_guid, material["guid"], multi=True)),
                   component("Fiber_A", "Animation", animation), component("Fiber_A", "Script",
                       {"path": "Scripts/fiber_demo.lua", "entry": "FiberDemo", "language": "lua", "fields": {}})],
                       rotation=[-math.sqrt(.5),0,0,math.sqrt(.5)])]
    # 四块盖板留下出口，其余长度始终由真实几何遮挡；不裁剪/缩零骨骼。
    cube = config["runtimeAssetBindings"]["cube"]
    for name, position, scale in [("FloorLeft", [-2.7,-.12,0], [2.3,.1,4]),
                                  ("FloorRight", [2.7,-.12,0], [2.3,.1,4]),
                                  ("FloorBack", [0,-.12,2.2], [.4,.1,1.8]),
                                  ("FloorFront", [0,-.12,-2.2], [.4,.1,1.8])]:
        entities.append(entity(name, position, [component(name, "ModelRenderer", renderer(cube, floor_material["guid"]))], scale))
    entities.append(entity("Sun", [0,4,0], [component("Sun", "DirectionalLight", {"color": [1,.94,.84], "intensity": 3, "sceneDirectScale": 1})], rotation=[.35,-.2,0,.915]))
    pitch, yaw = math.radians(-16.5), math.atan2(4.5,3)
    camera_rotation = [math.sin(pitch/2)*math.cos(yaw/2), math.cos(pitch/2)*math.sin(yaw/2),
                       -math.sin(pitch/2)*math.sin(yaw/2), math.cos(pitch/2)*math.cos(yaw/2)]
    entities.append(entity("MainCamera", [-3,2.6,-4.5], [component("MainCamera", "Camera", {"fov": 40, "nearClip": .1, "farClip": 100})], rotation=camera_rotation))
    environment = copy.deepcopy(json.loads((reference / "Scenes/MainScene.json").read_text(encoding="utf-8-sig"))["settings"]["environment"])
    environment["heightFog"]["enabled"] = False
    environment["volumetricClouds"]["enabled"] = False
    for body in environment["physicalAtmosphere"]["celestialBodies"]:
        body["lightEntityId"] = guid("Sun")
    write(project / "Scenes/SplineIK.json", {"schemaVersion": 2, "sceneGuid": guid("scene"), "entities": entities,
          "settings": {"globalIllumination": {"regions": []}, "environment": environment}})
    write(project / "test_manifest.json", {"date": "2026-12-02", "model_guid": model_guid, "rig_guid": rig_guid,
          "animator_guid": animator_guid, "fiber_entity_guid": guid("Fiber_A"), "fiber_animation_component_guid": guid("Fiber_A/Animation"),
          "scene": "Scenes/SplineIK.json", "clip_ready": bool(clips), "growth_method": "emergence of a fixed-length chain from an occluded reserve"})
    script = Path(__file__).with_name("fiber_demo.lua")
    (project / "Scripts").mkdir(exist_ok=True)
    shutil.copyfile(script, project / "Scripts/fiber_demo.lua")
    print("SPLINE_TEST_PROJECT_CREATED", project, "clip_ready=", bool(clips))


if __name__ == "__main__":
    main()
