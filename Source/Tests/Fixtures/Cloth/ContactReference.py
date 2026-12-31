"""Independent continuous VF, EE and tapered sphere-hull checks on linear segments (metres)."""
import argparse
import copy
import json
from decimal import Decimal as D, getcontext
from pathlib import Path

getcontext().prec = 48
ZERO, ONE = D(0), D(1)


def vector(points):
    return tuple(D(str(x)) for x in points)


def sub(a, b):
    return tuple(x-y for x, y in zip(a, b))


def add(a, v, s):
    return tuple(x+s*y for x, y in zip(a, v))


def dot(a, b):
    return sum(x*y for x, y in zip(a, b))


def norm(a):
    return dot(a, a).sqrt()


def segment(p, a, b):
    ab = sub(b, a)
    denom = dot(ab, ab)
    t = max(ZERO, min(ONE, dot(sub(p, a), ab)/denom)) if denom else ZERO
    return sub(p, add(a, ab, t))


def closest(offset, u, v):
    # 求 offset + s*u + t*v 的无界最小长度。边界另行枚举。
    aa, ab, bb = dot(u, u), dot(u, v), dot(v, v)
    det = aa*bb-ab*ab
    if det <= 0:
        return None
    x, y = dot(offset, u), dot(offset, v)
    return (ab*y-bb*x)/det, (ab*x-aa*y)/det


def point_face(p, a, b, c):
    w, u, v = sub(p, a), sub(a, b), sub(a, c)
    xy = closest(w, u, v)
    if xy and min(xy) >= 0 and sum(xy) <= 1:
        return add(add(w, u, xy[0]), v, xy[1])
    return min((segment(p, a, b), segment(p, a, c), segment(p, b, c)), key=norm)


def edge_edge(a, b, c, d):
    w, u, v = sub(a, c), sub(b, a), sub(c, d)
    xy = closest(w, u, v)
    if xy and min(xy) >= 0 and max(xy) <= 1:
        return add(add(w, u, xy[0]), v, xy[1])
    return min((segment(a, c, d), segment(b, c, d),
                tuple(-x for x in segment(c, a, b)), tuple(-x for x in segment(d, a, b))), key=norm)


def gap_and_normal(kind, q, target):
    radius = ZERO
    if kind == "VF":
        delta = point_face(*q)
    elif kind == "EE":
        delta = edge_edge(*q)
    elif kind == "capsule":
        p, a, b = q
        ab = sub(b, a)

        def gap(s):
            center = add(a, ab, s)
            return norm(sub(p, center[:3])) - center[3]

        lo, hi = ZERO, ONE
        for _ in range(84):
            u, v = (2*lo+hi)/3, (lo+2*hi)/3
            if gap(u) < gap(v):
                hi = v
            else:
                lo = u
        center = add(a, ab, min((ZERO, ONE, (lo+hi)/2), key=gap))
        delta, radius = sub(p, center[:3]), center[3]
    else:
        raise ValueError(kind)
    d = norm(delta)
    return d-radius-target, [float(x/d) for x in delta] if d else None


def contact(case):
    start = [vector(x) for x in case["start"]]
    dv = [sub(vector(p), x) for p, x in zip(case["end"], start)]
    boundary = 2 if case["kind"] == "EE" else 1
    speed = [norm(v[:3]) + abs(v[3] if len(v) == 4 else ZERO) for v in dv]
    limit = max(speed[:boundary])+max(speed[boundary:])
    target = D(str(case["distance"]))
    t = ZERO
    for _ in range(256):
        pose = [add(x, v, t) for x, v in zip(start, dv)]
        gap, normal = gap_and_normal(case["kind"], pose, target)
        if gap <= D("1e-13"):
            return dict(toi=float(t), normal=normal)
        if not limit or gap > (ONE-t)*limit:
            return None
        t += gap/limit
    raise ArithmeticError("Unresolved sweep must not be called clear")


def fixtures():
    tri = [[-1, -1, 0], [1, -1, 0], [0, 1, 0]]
    edge = [[-1, 0, 0], [1, 0, 0]]
    axis = [[0, -1, 0, .1], [0, 1, 0, .3]]
    rows = []

    def put(name, kind, a, b, toi, distance=.001):
        rows.append((dict(id=name, kind=kind, start=a, end=b, distance=distance), toi))

    put("face-center", "VF", [[0, 0, 1], *tri], [[0, 0, -1], *tri], .4995)
    put("moving-pinned-face", "VF", [[0, 0, 0]]+[[x,y,-1] for x,y,z in tri],
        [[0, 0, 0]]+[[x,y,1] for x,y,z in tri], .4995)
    put("miss-face", "VF", [[3, 0, 1], *tri], [[3, 0, -1], *tri], None)
    put("side-by-side", "VF", [[0, 0, .0011], *tri], [[0, 0, .0011], *tri], None)
    put("edge-crossing", "EE", [*edge, [0,-1,1],[0,1,1]], [*edge,[0,-1,-1],[0,1,-1]], .4995)
    put("two-sided-correction", "EE", [[-1,0,-1],[1,0,-1],[0,-1,1],[0,1,1]],
        [[-1,0,1],[1,0,1],[0,-1,-1],[0,1,-1]], .49975)
    put("parallel", "EE", [*edge, [-1,0,1],[1,0,1]], [*edge,[-1,0,-1],[1,0,-1]], .4995)
    put("near-parallel-miss", "EE", [*edge, [-1,.1,1],[1,.100001,1]],
        [*edge, [-1,.1,-1],[1,.100001,-1]], None)
    put("tapered", "capsule", [[1,0,0],*axis], [[-1,0,0],*axis],
        (1-.201/(.99**.5))/2)
    put("contained", "capsule", [[1,0,0],[0,0,0,.5],[.1,0,0,.1]],
        [[-1,0,0],[0,0,0,.5],[.1,0,0,.1]], .2495)
    put("moving-sphere", "capsule", [[0,0,0],[-1,0,0,.1],[-1,0,0,.1]],
        [[0,0,0],[1,0,0,.1],[1,0,0,.1]], .4495)
    return rows


def compare(truth, samples):
    if truth.keys() != samples.keys():
        raise ValueError("Incomplete observation set")
    errors = {}
    for key, ref in truth.items():
        got = samples[key]
        if (got is None) != (ref is None):
            errors[key] = "unreported hit" if ref else "false contact"
        elif ref:
            if not got["normal"] or len(got["normal"]) != 3:
                errors[key] = "missing normal"
            elif not abs(got["toi"]-ref["toi"]) <= 1e-5:
                errors[key] = "wrong impact time"
            elif not sum((x-y)**2 for x,y in zip(got["normal"],ref["normal"])) <= 1e-6:
                errors[key] = "wrong normal"
    return errors


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("result", type=Path)
    parser.add_argument("--observed", type=Path)
    args = parser.parse_args()
    cases, truth = [], {}
    for case, expected in fixtures():
        hit = contact(case)
        if ((expected is None) != (hit is None) or
                (hit and abs(hit["toi"]-expected) > 1e-10)):
            raise ValueError((case["id"], hit, expected))
        cases.append(case)
        truth[case["id"]] = hit
    incorrect = copy.deepcopy(truth)
    incorrect["face-center"] = None
    incorrect["edge-crossing"]["normal"] = [0, 0, 1]
    detected = compare(truth, incorrect)
    if detected != {"face-center":"unreported hit", "edge-crossing":"wrong normal"}:
        raise ValueError(detected)
    report = dict(cases=cases, expected=truth, negativeControl=detected)
    if args.observed:
        report["candidateErrors"] = compare(truth, json.loads(args.observed.read_text("utf-8-sig")))
    args.result.write_text(json.dumps(report, indent=2, allow_nan=False) + "\n", encoding="utf-8")
    if report.get("candidateErrors"):
        raise ValueError(report["candidateErrors"])
    print("Checked", len(cases), "analytic sweeps. Caught", detected)


if __name__ == "__main__":
    main()
