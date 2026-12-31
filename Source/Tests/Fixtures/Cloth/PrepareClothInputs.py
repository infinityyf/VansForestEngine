"""Derive cloth test inputs from the selected project without changing authored files."""
import argparse
import copy
import hashlib
import json
import re
import shutil
import math
from pathlib import Path
import uuid


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def save(output, name, payload):
    (output / name).write_text(json.dumps(payload, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def component(entity, kind):
    value, = [c for c in entity["components"] if c["type"] == kind]
    return value


def translation(transform):
    if transform.get("rotation") != [0, 0, 0, 1] or transform.get("scale", [1, 1, 1]) != [1, 1, 1]:
        raise ValueError("The source-physics fixture needs pure translation")
    return transform["position"]


def prepare(project, output):
    prefab = project / "Assets/ClothesLine/ClothesLine.vprefab"
    meta = Path(str(prefab) + ".meta")
    scene = project / "Scenes/DemoHall2.json"
    document = read(scene)
    source = read(prefab)
    guid = read(meta)["guid"]
    entities = {e["id"]: e for e in document["entities"]}
    root, = [e for e in source["entities"] if e["id"] == source["rootEntity"]]
    if translation(component(root, "Transform")["data"]) != [0, 0, 0]:
        raise ValueError("Unexpected root offset")
    rows = []
    for instance in document["prefabInstances"]:
        if instance["asset"] != guid:
            continue
        p = instance["placement"]
        parent = entities[p["parent"]["entityGuid"]]
        if parent["parent"] or any(o["path"] != "/name" for o in instance["overrides"]):
            raise ValueError("Unexpected hierarchy or per-instance settings")
        offset = translation(component(parent, "Transform")["data"])
        name, = [o["value"] for o in instance["overrides"] if o["entity"] == root["id"]]
        rows.append(dict(name=name, worldPosition=[x + y for x, y in zip(offset, translation(p))]))
    if len(rows) != 5:
        raise ValueError("Expected five clothesline instances")
    save(output, "placement.json", dict(rows=rows))
    saved_frames = sorted({0, 1, 59, 90, 180, 239, *range(8, 15), *range(68, 71), *range(115, 146)})
    save(output, "trace-placement.json", dict(rows=rows, recordFrames=saved_frames))
    save(output, "long-placement.json", dict(rows=rows, recordFrames=list(range(1200))))
    garments = []
    files = [scene, prefab, meta, project / "ProjectSettings/PhysicsSettings.json"]
    for entity in source["entities"]:
        if not any(c["type"] == "Cloth" for c in entity["components"]):
            continue
        translation(component(entity, "Transform")["data"])
        c = component(entity, "Cloth")
        if not c["enabled"] or c["data"]["collision"]["selfCollisionDistance"] <= 0:
            raise ValueError("All original self-collisions must be enabled")
        garments.append(entity["name"])
        files.append(prefab.parent / "Meshes" / (entity["name"] + ".obj"))
    if len(garments) != 9:
        raise ValueError("Expected nine garments")
    save(output, "source-inputs.json", {
        "assets": garments,
        "sha256": {p.relative_to(project).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest() for p in files},
        "wind": document["settings"]["weather"]["wind"],
        "clock": read(project / "ProjectSettings/PhysicsSettings.json")["simulation"]
    })
    # 仅用于检查器负例和运动偏差对照，绝不覆盖源资产。
    for mode in ("no-self", "pink-only"):
        alternative = copy.deepcopy(source)
        for entity in alternative["entities"]:
            if entity["name"] in garments and (mode == "no-self" or entity["name"] != "Garment04_PinkCloth"):
                component(entity, "Cloth")["data"]["collision"]["selfCollisionDistance"] = 0
        save(output, mode + ".vprefab", alternative)


def guid(key):
    return str(uuid.uuid5(uuid.NAMESPACE_URL, "forest-acceptance/cloth/" + key))


def clone_group(entities, label, offset):
    # 场景内实体和组件重新编号，外部网格、动画及骨骼 GUID 保持原值。
    remap = {}
    for entity in entities:
        for record in [entity, *entity["components"]]:
            remap[record["id"]] = guid(label + "/" + record["id"])

    def clone(value):
        if isinstance(value, list):
            return [clone(x) for x in value]
        if isinstance(value, dict):
            return {k: clone(v) for k, v in value.items()}
        return remap.get(value, value)

    group = clone(entities)
    for entity in group:
        entity["name"] = label + "_" + entity["name"]
        if entity["parent"] is None:
            transform = component(entity, "Transform")["data"]
            transform["position"] = [a + b for a, b in zip(offset, transform["position"])]
    return group


def workload_scenes(output, base, camera, sun, floor, character, yard):
    cases = {"Hero": (1, 0), "Crowd": (8, 0), "Mixed": (4, 45), "Stress": (0, 100)}
    for name, (actors, hanging) in cases.items():
        group = [camera, sun, floor]
        for i in range(actors):
            group += clone_group(character, f"Actor{i}", [3*(i-(actors-1)/2), 0.025, 0])
        for i in range(math.ceil(hanging / 9)):
            # 在相机前横纵铺开，避免纵深重复布片互相遮挡而使可见性合约失效。
            row = clone_group(yard, f"Row{i}", [8*((i%3)-1), .3+3*(i//3), -4 if actors else 0])
            # 最后一组只保留达到目标数量需要的布片；绳子和夹子不参与计数。
            left = hanging - i * 9
            for e in row:
                if any(c["type"] == "Cloth" for c in e["components"]):
                    left -= 1
                    if left < 0:
                        continue
                group.append(e)
        save(output, name + ".json", dict(base, sceneGuid=guid(name), name="Cloth " + name, entities=group))
        options = dict(actors=actors, hanging=hanging, frames=600 if actors else 240)
        if actors > 1:
            save(output, name + "-abrupt-options.json", options)
            options["brakeBeforeTurn"] = True
        save(output, name + "-options.json", options)
        if name == "Hero":
            save(output, "Exercise-options.json", dict(options, exerciseActions=True))


def make_scenes(project, actor_project, output):
    source = read(actor_project / "Scenes/LeonInteractionsTest.json")
    prefab = read(actor_project / "Assets/ClothAcceptance/ClothCharacterAcceptance.vprefab")
    hero = next(e for e in source["entities"] if e["name"] == "SurvivalCharacter")
    camera = next(e for e in source["entities"] if e["name"] == "MainCamera")
    camera["components"] = [c for c in camera["components"] if c["type"] in ("Transform", "Camera")]
    component(camera, "Transform")["data"]["position"] = [0, 1, 4.5]
    box = next(c for e in source["entities"] for c in e["components"]
               if c["type"] == "Physics" and c["data"].get("colliderType") == "box"
               and c["data"]["bodyType"] == "static")
    floor = dict(id=guid("floor"), name="Floor", parent=None, components=[
        dict(id=guid("floorTransform"), type="Transform", enabled=True, version=1,
             data=dict(position=[0, -0.25, 0], rotation=[0, 0, 0, 1], scale=[1, 1, 1])),
        copy.deepcopy(box)])
    ground = component(floor, "Physics")
    ground.update(id=guid("floorPhysics"), enabled=True)
    ground["data"].update(name="Floor", layer="Environment", boxExtents=[100, 0.25, 100],
                          shapeOffset=[0, 0, 0])
    current = read(project / "Scenes/DemoHall2.json")
    common = {name: current["settings"][name] for name in
              ("postProcess", "environment", "weather", "globalIllumination")}
    sun = next(e for e in current["entities"] if e["name"] == "MainDirectionalLight")
    sun["components"] = [c for c in sun["components"] if c["type"] in ("Transform", "DirectionalLight")]
    common["environment"]["skyLighting"]["capture"]["referencePosition"] = [0, 1.5, 0]
    common["globalIllumination"]["world"]["enabled"] = False
    empty = dict(schemaVersion=current["schemaVersion"], settings=common, prefabInstances=[])
    entities = prefab["entities"]
    actor = next(e for e in entities if e["id"] == prefab["rootEntity"])
    actor["components"].append(copy.deepcopy(component(hero, "CharacterController")))
    actor["name"] = "ClothActor"
    panel = next(e for e in entities if e["name"] == "ClothRolePanel")
    second = copy.deepcopy(panel)
    second.update(name="ClothFrontPanel", id=guid("second"))
    for c in second["components"]:
        c["id"] = guid("second." + c["type"])
    # 原 Editor / Play 合约还需独立的未绑定布片，用来测风向响应和瞬移。
    free = copy.deepcopy(second)
    free.update(name="FreePanel", parent=None)
    component(free, "Transform")["data"] = dict(position=[1.5, 0, 0], rotation=[0, 0, 0, 1], scale=[1, 1, 1])
    cloth = component(free, "Cloth")["data"]
    cloth["attachment"]["animationSource"] = None
    cloth["collision"].update(spheres=[], capsules=[])
    for pin in cloth["meshBinding"]["pins"]:
        pin["influences"] = []
    save(output, "Character.json", dict(empty, sceneGuid=guid("character"), name="Cloth Character",
                                        entities=[camera, sun, floor, *entities, free]))
    # 单组九件用于图形回归，性能对照仍用五组的真实世界坐标。
    yard = read(project / "Assets/ClothesLine/ClothesLine.vprefab")
    save(output, "Hanging.json", dict(empty, sceneGuid=guid("hanging"), name="Cloth Hanging",
                                      entities=[camera, sun, *yard["entities"]]))
    save(output, "hanging-options.json", dict(expectedInstances=9))
    # 保留原背片和完整边长，第二片用同一具骨骼与碰撞体，挂在躯干前方。
    pose = component(second, "Transform")["data"]
    x, y, z, w = pose["rotation"]
    axis = [2*(x*z + y*w), 2*(y*z - x*w), 1 - 2*(x*x + y*y)]
    pose["position"] = [p - 85 * dx for p, dx in zip(pose["position"], axis)]
    workload_scenes(output, empty, camera, sun, floor, [*entities, second], yard["entities"])


def isolate(project, output):
    """Keep the original actor assets and IDs, without scanning unrelated project scenes on every run."""
    target = output / "Project"
    (target / "Scenes").mkdir(parents=True)
    (target / "Scripts").mkdir()
    shutil.copytree(project / "ProjectSettings", target / "ProjectSettings")
    settings = read(project / "ForestProject.json")
    settings.update(projectName="ClothAcceptance", defaultScene="Scenes/Character.json")
    save(target, "ForestProject.json", settings)
    for scene in ("Character.json", "Hanging.json", "Hero.json", "Crowd.json", "Mixed.json", "Stress.json"):
        shutil.copy2(output / scene, target / "Scenes" / scene)
    assets = {}
    for meta in (project / "Assets").rglob("*.meta"):
        path = meta.with_suffix("")
        if path.is_file():
            uid = read(meta)["guid"]
            if uid in assets:
                raise ValueError(f"Ambiguous asset GUID {uid}")
            assets[uid] = path
    pending = [project / "Assets/ClothAcceptance/ClothCharacterAcceptance.vprefab",
               project / "ForestProject.json", output / "Character.json", output / "Hanging.json"]
    guid_pattern = re.compile(rb"[a-f0-9]{8}(?:-[a-f0-9]{4}){3}-[a-f0-9]{12}")
    known = set()
    manifest = {}
    while pending:
        source = pending.pop()
        if source in known:
            continue
        known.add(source)
        content = source.read_bytes()
        if project / "Assets" in source.parents:
            relative = source.relative_to(project)
            dest = target / relative
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(source, dest)
            shutil.copy2(str(source) + ".meta", str(dest) + ".meta")
            manifest[relative.as_posix()] = hashlib.sha256(content).hexdigest()
        if source.suffix.lower() in (".png", ".jpg", ".jpeg", ".tga", ".dds", ".fbx", ".obj", ".hdr"):
            continue
        for raw_id in set(guid_pattern.findall(content)):
            ref = raw_id.decode("ascii")
            if ref in assets:
                pending.append(assets[ref])
    save(output, "isolated-inputs.json", dict(sorted(manifest.items())))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("project", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--actor-project", type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    prepare(args.project, args.output)
    if args.actor_project:
        make_scenes(args.project, args.actor_project, args.output)
        isolate(args.actor_project, args.output)


if __name__ == "__main__":
    main()
