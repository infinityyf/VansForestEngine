"""Read-only world-space mesh components near office entrances; no visualization."""
from pathlib import Path
import hashlib
import json
import sys
import numpy as np

sys.stdout.reconfigure(encoding="utf-8")
project = Path(sys.argv[1])
destination = Path(sys.argv[2])
scene_bytes = (project / "Scenes/LightGoesOn.json").read_bytes()
scene = json.loads(scene_bytes)
entities = {e["id"]: e for e in scene["entities"]}
index = {}
for meta in (project / "Assets").rglob("*.meta"):
    value = json.loads(meta.read_bytes())
    index[value["guid"]] = (meta.with_suffix(""), value)

def rotation(q):
    x, y, z, w = np.asarray(q) / np.linalg.norm(q)
    return np.array([[1-2*(y*y+z*z), 2*(x*y-z*w), 2*(x*z+y*w)],
                     [2*(x*y+z*w), 1-2*(x*x+z*z), 2*(y*z-x*w)],
                     [2*(x*z-y*w), 2*(y*z+x*w), 1-2*(x*x+y*y)]])

def world(entity):
    data = next(c["data"] for c in entity["components"] if c["type"] == "Transform")
    result = np.eye(4)
    result[:3, :3] = rotation(data["rotation"]) @ np.diag(data["scale"])
    result[:3, 3] = data["position"]
    return world(entities[entity["parent"]["entityGuid"]]) @ result if entity.get("parent") else result

def triangles(guid, transform):
    path, meta = index[guid]
    assert path.suffix.lower() == ".obj", path
    vertices, faces = [], []
    for line in path.read_text("utf-8-sig").splitlines():
        parts = line.split()
        if not parts:
            continue
        if parts[0] == "v":
            vertices.append([float(p) for p in parts[1:4]])
        elif parts[0] == "f":
            ids = [int(p.split("/")[0]) for p in parts[1:]]
            ids = [p-1 if p > 0 else len(vertices)+p for p in ids]
            faces.extend([[ids[0], ids[i], ids[i+1]] for i in range(1, len(ids)-1)])
    points = np.array(vertices) * meta["settings"].get("scaleFactor", 1)
    return points[np.array(faces)] @ transform[:3, :3].T + transform[:3, 3]

def pieces(mesh):
    # Weld positions for OBJ files with independent vertices per triangle.
    _, inverse = np.unique(np.round(mesh.reshape(-1, 3), 5), axis=0, return_inverse=True)
    ids = inverse.reshape(-1, 3)
    parents = list(range(int(inverse.max())+1))
    def root(i):
        while parents[i] != i:
            parents[i] = parents[parents[i]]
            i = parents[i]
        return i
    for a, b, c in ids:
        parents[root(b)] = root(a)
        parents[root(c)] = root(a)
    groups = {}
    for i, row in enumerate(ids):
        groups.setdefault(root(row[0]), []).append(i)
    result = []
    for selected in groups.values():
        points = mesh[selected]
        low, high = points.min((0, 1)), points.max((0, 1))
        if high[0] < 8 or low[0] > 16.5 or high[2] < -10.5 or low[2] > -3:
            continue
        result.append(dict(triangles=len(selected), minimum=low.tolist(), maximum=high.tolist(), triangleIndices=selected))
    return result

report = dict(sceneSha256=hashlib.sha256(scene_bytes).hexdigest(), objects=[])
for entity in entities.values():
    if entity["name"] not in ("Mat_Workshop_Wood", "Mat_Workshop_Plaster", "连接门/原生绿色玻璃框与下横档") and not entity["name"].startswith("StorageDoor/"):
        continue
    for component in entity["components"]:
        kind, data = component["type"], component["data"]
        if kind not in ("Physics", "ModelRenderer"):
            continue
        guid = data["mesh"] if kind == "Physics" else data["model"]["guid"]
        mesh = triangles(guid, world(entity))
        row = dict(entity=entity["id"], name=entity["name"], type=kind, enabled=component.get("enabled", True),
                   mesh=guid, path=index[guid][0].relative_to(project).as_posix(), triangles=len(mesh), pieces=pieces(mesh))
        report["objects"].append(row)
        print(entity["name"], kind, len(mesh), "triangles", len(row["pieces"]), "office pieces")
        for piece in row["pieces"]:
            if piece["triangles"] > 4:
                print(" ", piece["triangles"], np.round(piece["minimum"], 4), np.round(piece["maximum"], 4))
destination.write_text(json.dumps(report, ensure_ascii=False, indent=2)+"\n", encoding="utf-8")
