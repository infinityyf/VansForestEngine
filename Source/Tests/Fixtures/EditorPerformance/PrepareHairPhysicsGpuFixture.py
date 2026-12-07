"""Extract the current DemoHall2 Survival subtree for real Hair GPU contracts.

This changes only the generated contract scene and its evidence manifest. The
full DemoHall2Project remains the resource owner; this is not a performance scene.
"""
from __future__ import annotations

import argparse
import copy
import hashlib
import json
from pathlib import Path
import uuid


ACTOR = "38dbe7af-653a-4aeb-bfa7-1ca72e2b972c"
HAIR = "841f946a-f3f7-53d9-8a58-cec880fb6ba1"
SUN = "3bb77148-c5d9-5514-b4dd-5450fbb91add"


def digest(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def parent_id(entity: dict) -> str | None:
    parent = entity.get("parent")
    return parent if isinstance(parent, str) else parent.get("entityGuid") if isinstance(parent, dict) else None


def component(entity: dict, kind: str) -> dict:
    return next(value for value in entity["components"] if value["type"] == kind)


def stable_id(label: str) -> str:
    return str(uuid.uuid5(uuid.NAMESPACE_URL, "ForestEngine/HairPhysicsGpuFixture/" + label))


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--project", type=Path, default=Path("D:/WorkSpace/ForestEngine/DemoHall2Project"))
    parser.add_argument("--output", type=Path, default=Path(__file__).with_name("HairLowFrequencyEnabled_20261123.json"))
    parser.add_argument("--evidence", type=Path, required=True)
    args = parser.parse_args()
    project = args.project.resolve()
    source = project / "Scenes/DemoHall2.json"
    source_bytes = source.read_bytes()
    original = json.loads(source_bytes)
    by_id = {entity["id"]: entity for entity in original["entities"]}
    assert ACTOR in by_id and HAIR in by_id and SUN in by_id
    retained = {ACTOR}
    # Include every bone/socket/entity child, not just the hair and three proxies.
    while True:
        expanded = retained | {entity["id"] for entity in original["entities"] if parent_id(entity) in retained}
        if expanded == retained:
            break
        retained = expanded
    actor_subtree = set(retained)
    retained.add(SUN)
    retained.update(entity["id"] for entity in original["entities"] if entity["name"] in ("MainCamera", "Postprocess"))
    # Preserve all required ancestors, including any future reparenting of the actor.
    while True:
        expanded = retained | {parent_id(by_id[key]) for key in retained if parent_id(by_id[key])}
        if expanded == retained:
            break
        assert expanded <= by_id.keys(), "Source has an unresolved entity parent"
        retained = expanded
    scene = copy.deepcopy(original)
    scene["name"] = "HairPhysicsGpuContract_CurrentDemoHall2"
    scene["sceneGuid"] = stable_id("scene")
    scene["prefabInstances"] = []
    scene["entities"] = [copy.deepcopy(entity) for entity in original["entities"] if entity["id"] in retained]
    selected = {entity["id"]: entity for entity in scene["entities"]}
    assert selected[ACTOR].get("parent") is None, "Rebase requires the current root-level Survival actor"
    component(selected[ACTOR], "Transform")["data"]["position"] = [0.0, 0.0, 0.0]
    removed_components = []
    for entity in scene["entities"]:
        # Tests use the real controller/animation/physics owners directly. Gameplay
        # scripts and ActionHosts would introduce references to removed town/UI.
        for value in entity["components"]:
            if value["type"] in ("Script", "ActionHost"):
                removed_components.append({"entity": entity["id"], "id": value["id"], "type": value["type"]})
        entity["components"] = [value for value in entity["components"] if value["type"] not in ("Script", "ActionHost")]
        if entity["name"] == "MainCamera":
            component(entity, "Transform")["data"]["position"] = [0.0, 1.55, 2.2]
    for kind in ("ModelRenderer", "HairPhysics"):
        component(selected[HAIR], kind)["enabled"] = True
    # A native static box supplies real CCT ground over the full 12-second route.
    # No copied terrain, vegetation, or synthetic rendering resources are needed.
    ground = {
        "id": stable_id("ground"), "name": "HairContractGround", "parent": None,
        "components": [
            {"id": stable_id("ground-transform"), "type": "Transform", "version": 1, "enabled": True,
             "data": {"position": [0.0, -.25, 0.0], "rotation": [0.0, 0.0, 0.0, 1.0], "scale": [1.0, 1.0, 1.0]}},
            {"id": stable_id("ground-physics"), "type": "Physics", "version": 1, "enabled": True,
             "data": {"name": "HairContractGround", "bodyType": "static", "colliderType": "box", "layer": "Environment",
                      "boxExtents": [120.0, .25, 120.0], "shapeOffset": [0.0, 0.0, 0.0],
                      "material": {"staticFriction": .8, "dynamicFriction": .7, "restitution": 0.0}}}
        ]
    }
    scene["entities"].append(ground)
    settings = scene["settings"]
    removed_settings = [key for key in ("crowd", "pcgSplines", "terrain", "water", "vegetation") if key in settings]
    for key in removed_settings:
        del settings[key]
    settings["reflectionProbes"]["partitions"] = []
    gi = settings["globalIllumination"]
    gi["mode"] = "clipmapDDGI"
    gi.pop("fixedWorld", None)
    gi["regions"] = []
    gi["world"]["enabled"] = False
    gi["ambientSkyCache"]["enabled"] = False
    environment = settings["environment"]
    environment["volumetricClouds"]["enabled"] = False
    environment["heightFog"]["enabled"] = False
    environment["skyLighting"]["capture"]["referencePosition"] = [0.0, 2.0, 0.0]
    # Current-schema DirectionalLight.sceneDirectScale is copied intact.
    assert component(selected[SUN], "DirectionalLight")["data"]["sceneDirectScale"] == 1.0
    hair = component(selected[HAIR], "HairPhysics")["data"]
    assert len(hair["guides"]) == 24 and hair["collideWithPhysics"]
    assert hair["simulation"]["maximumSteps"] == 4 and hair["simulation"]["iterations"] == 2
    collision_proxies = [entity for entity in scene["entities"] if any(
        value["type"] == "Physics" and value["data"].get("secondaryMotionProxy") for value in entity["components"])]
    assert len(collision_proxies) == 3
    for entity in scene["entities"]:
        assert parent_id(entity) is None or parent_id(entity) in selected
    assert source.read_bytes() == source_bytes, "Author scene changed during fixture generation"
    args.evidence.mkdir(parents=True, exist_ok=True)
    output = args.output.resolve()
    if output.exists():
        previous = output.read_bytes()
        previous_hash = digest(previous)
        (args.evidence / ("previous_fixture_" + previous_hash[:12] + ".json")).write_bytes(previous)
    else:
        previous_hash = None
    output.parent.mkdir(parents=True, exist_ok=True)
    generated = (json.dumps(scene, ensure_ascii=False, indent=2) + "\n").encode("utf-8")
    output.write_bytes(generated)
    manifest = {
        "date": "2026-11-23", "type": "ExecutableGpuContractFixture", "status": "prepared_runtime_validation_pending",
        "scope": "Hair editor/follow/movement/aerodynamics contracts; not Native mountain performance or visual acceptance",
        "project_resource_owner": str(project), "source_scene": str(source), "source_sha256": digest(source_bytes),
        "source_entities": len(original["entities"]), "source_prefab_instances": len(original["prefabInstances"]),
        "fixture": str(output), "fixture_sha256": digest(generated), "fixture_bytes": len(generated),
        "supersedes_fixture_sha256": previous_hash, "schema_version": scene["schemaVersion"],
        "retained_subtree_count": len(actor_subtree), "fixture_entity_count": len(scene["entities"]),
        "retained_entities": [{"id": entity["id"], "name": entity["name"], "components": [value["type"] for value in entity["components"]]}
                              for entity in scene["entities"]],
        "actor_guid": ACTOR, "hair_guid": HAIR,
        "collision_proxies": [{"id": entity["id"], "name": entity["name"]} for entity in collision_proxies],
        "hair_simulation": hair["simulation"], "removed_components": removed_components,
        "fixture_only_changes": ["Survival root translation rebased to origin; local bone/socket transforms unchanged",
            "Added native static Environment box at top Y=0, half extents120,.25,120",
            "Removed gameplay Script/ActionHost components; tests drive production Animation and CCT directly",
            "Removed all prefab instances and unrelated entity trees", "Removed settings: " + ",".join(removed_settings),
            "Clipmap GI with empty regions; world voxel GI and ambient sky cache disabled; reflection partitions empty",
            "Volumetric clouds/height fog disabled; current physical atmosphere/sun/post process preserved"],
        "validation": {"json_parse": "pass", "parent_closure": "pass", "three_native_hair_collision_proxies": "pass",
                       "current_sun_sceneDirectScale": "pass", "author_bytes_unchanged": "pass", "gpu_runtime": "pending"},
        "selectors": ["--hair-physics-editor", "--hair-physics-follow", "--hair-physics-movement", "--hair-physics-aerodynamics"]
    }
    (args.evidence / "generation_manifest.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({key: manifest[key] for key in ("fixture", "fixture_sha256", "fixture_bytes", "fixture_entity_count", "retained_subtree_count")}))


if __name__ == "__main__":
    main()
