"""Verify native before/after CCT evidence and the single-asset publication scope."""
from pathlib import Path
import hashlib
import json
import sys

project, evidence = map(Path, sys.argv[1:3])
read = lambda name: json.loads((evidence / name).read_bytes())
publication, before, after = read("publication.json"), read("before.json"), read("after.json")
digest = lambda path: hashlib.sha256(path.read_bytes()).hexdigest()
assert publication["applied"] and publication["protectedFilesExact"]
assert digest(project / publication["target"]) == publication["afterSha256"]
assert digest(project / publication["source"]) == publication["sourceSha256"]
assert digest(project / "Scenes/LightGoesOn.json") == publication["sceneSha256"]
for name, expected in publication["protectedFiles"].items():
    assert digest(project / name) == expected, name
assert publication["sourceGeometryMaxErrorMetres"] == 0
assert publication["afterTriangles"] < publication["beforeTriangles"]
assert before["capsule"] == after["capsule"]
old_actors = {a["entity"]: a for a in before["actors"]}
new_actors = {a["entity"]: a for a in after["actors"]}
assert old_actors.keys() == new_actors.keys()
assert old_actors.keys() >= {publication["entity"]}
for entity, old in old_actors.items():
    new = new_actors[entity]
    if entity == publication["entity"]:
        geometry_fields = {"triangles", "minimum", "maximum"}
        assert {k: v for k, v in old.items() if k not in geometry_fields} == {k: v for k, v in new.items() if k not in geometry_fields}
        assert old["triangles"] == publication["beforeTriangles"]
        assert new["triangles"] == publication["afterTriangles"]
    else:
        assert old == new
old_paths = {(p["state"], p["name"]): p for p in before["paths"]}
new_paths = {(p["state"], p["name"]): p for p in after["paths"]}
checks = []
for name in ("FactoryToOffice", "OfficeFormerDesk", "OfficeFormerDeskReverse", "OfficeFrontSpace"):
    state = "DoorBodiesExcluded_DiagnosticOnly"
    old, new = old_paths[state, name], new_paths[state, name]
    assert new["remainingMetres"] < .01
    if name != "OfficeFrontSpace":
        assert old["remainingMetres"] > 1
        assert any(c["name"] == "Mat_Workshop_Wood" for c in old["contacts"])
    checks.append(dict(state=state, path=name, beforeRemaining=old["remainingMetres"], afterRemaining=new["remainingMetres"]))
for name in ("OfficeFormerDesk", "OfficeFormerDeskReverse"):
    assert new_paths["AuthoredDoorBodies", name]["remainingMetres"] < .01
old, new = old_paths["AuthoredDoorBodies", "FactoryToOffice"], new_paths["AuthoredDoorBodies", "FactoryToOffice"]
assert old == new and any(c["name"] == "连接门_默认锁定碰撞" for c in new["contacts"])
for name in ("FrontDoorToOffice", "YardToOffice"):
    for state in ("AuthoredDoorBodies", "DoorBodiesExcluded_DiagnosticOnly"):
        assert old_paths[state, name] == new_paths[state, name]
scene = json.loads((project / "Scenes/LightGoesOn.json").read_bytes())
assert scene == read("scene_before.json")
result = dict(date="2026-12-12", passed=True, nativeActorCount=len(new_actors), protectedFiles=len(publication["protectedFiles"]),
              checks=checks, defaultDoorLockPreserved=True, sceneBytesExact=True, otherActorDefinitionsExact=True,
              limitations="Independent authored-pose CPU world. Open-door case excludes door bodies only inside this fixture. No live Editor session or script-driven hinge/visual acceptance.")
(evidence / "verification.json").write_text(json.dumps(result, ensure_ascii=False, indent=2)+"\n", encoding="utf-8")
print(json.dumps(result, ensure_ascii=False))
