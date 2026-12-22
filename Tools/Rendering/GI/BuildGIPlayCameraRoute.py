"""Build a closed camera observation route from verified static swept-box edges.

The generated fixture contains poses only. This does not accept navigation,
character collisions, dynamic obstructions, image quality or performance.
"""
import argparse
from collections import deque
import hashlib
import json
import math
from pathlib import Path


def build(inspection, pose, speed, turn_seconds, minimum_seconds):
    assert len(pose) == 6 and all(math.isfinite(v) for v in pose)
    assert .5 <= speed <= 3 and .5 <= turn_seconds <= 5 and 60 <= minimum_seconds <= 600
    ground = {tuple(p['grid']): p['position'] for p in inspection['ground'] if p['bodyClear']}
    edges = inspection['clearSweptEdges']
    assert edges and (0, 0) in ground, 'Inspection must include swept clearance and the start floor'
    graph = {p: [] for p in ground}
    for a, b in edges:
        a, b = tuple(a), tuple(b)
        assert a in ground and b in ground and abs(a[0]-b[0]) + abs(a[1]-b[1]) == 1
        graph[a].append(b)
        graph[b].append(a)
    distance, parent, queue = {(0, 0): 0}, {}, deque([(0, 0)])
    while queue:
        a = queue.popleft()
        for b in sorted(graph[a]):
            if b not in distance:
                distance[b], parent[b] = distance[a] + 1, a
                queue.append(b)
    goal = max(distance, key=lambda p: (distance[p], p))
    assert distance[goal] >= 10, 'No useful continuous camera path from this start'
    path, point = [goal], goal
    while point != (0, 0):
        point = parent[point]
        path.append(point)
    path.reverse()
    floor = ground[(0, 0)]
    assert math.hypot(pose[0]-floor[0], pose[2]-floor[2]) < .001
    eye_height = pose[1] - floor[1]
    assert .8 <= eye_height <= 1.8, 'Camera height is outside the inspected body clearance'
    seconds, yaw, current = 0., pose[4], list(pose[:3])
    keys = [dict(seconds=0., position=current.copy(), rotation=pose[3:].copy())]

    def append(position, new_yaw, duration):
        nonlocal seconds, yaw, current
        seconds += duration
        yaw, current = new_yaw, list(position)
        keys.append(dict(seconds=seconds, position=current.copy(), rotation=[pose[3], yaw, pose[5]]))

    def turn(target):
        change = math.remainder(target-yaw, 360.)
        if abs(change) > 1e-5:
            append(current, yaw+change, max(.2, abs(change)/90*turn_seconds))

    for traversal in (path[1:], list(reversed(path[:-1]))):
        for cell in traversal:
            p = ground[cell]
            target = [p[0], p[1]+eye_height, p[2]]
            dx, dz = target[0]-current[0], target[2]-current[2]
            turn(math.degrees(math.atan2(dz, dx)))
            length = math.dist(current, target)
            append(target, yaw, length/speed)
        if current != list(pose[:3]):
            append(current, yaw, 1.)
    turn(pose[4])
    if seconds < minimum_seconds:
        append(current, yaw, minimum_seconds-seconds)
    assert len(keys) <= 256 and math.dist(keys[0]['position'], keys[-1]['position']) < .001
    assert abs(math.remainder(keys[-1]['rotation'][1]-pose[4], 360)) < .001
    return dict(warmupCycles=1, keys=keys), dict(scope=__doc__, reachableCells=len(distance),
        oneWayGridMeters=distance[goal], goal=list(goal), seconds=seconds, keyCount=len(keys), path=[list(p) for p in path])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--engine', type=Path, required=True)
    parser.add_argument('--inspection', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--report', type=Path, required=True)
    parser.add_argument('--pose', nargs=6, type=float, required=True)
    parser.add_argument('--speed', type=float, default=1.4)
    parser.add_argument('--turn-seconds', type=float, default=1.2)
    parser.add_argument('--minimum-seconds', type=float, default=60.)
    args = parser.parse_args()
    engine = args.engine.resolve(strict=True)
    target = args.output.resolve()
    assert engine/'Source/Tests/Fixtures' in target.parents and not target.exists(), 'Use a fresh source fixture'
    raw = args.inspection.read_bytes()
    fixture, report = build(json.loads(raw.decode('utf-8-sig')), args.pose, args.speed, args.turn_seconds, args.minimum_seconds)
    target.write_text(json.dumps(fixture, indent=2)+'\n', encoding='utf-8')
    report.update(inspectionSha256=hashlib.sha256(raw).hexdigest(), routeSha256=hashlib.sha256(target.read_bytes()).hexdigest(),
                  route=str(target))
    args.report.parent.mkdir(parents=True, exist_ok=True)
    args.report.write_text(json.dumps(report, indent=2)+'\n', encoding='utf-8')
    print(json.dumps({k: v for k, v in report.items() if k != 'path'}))


if __name__ == '__main__':
    main()
