"""Independent clearance audit over every recorded actor triangle at display samples.

Minimize the distance from an interpolated sphere center to the triangle minus
the affine radius. Convexity allows a monotone derivative search independent
of the runtime's feature decomposition. This is not a temporal CCD certificate.
"""
import argparse
from pathlib import Path

import numpy as np

from CheckClothBaseline import require
from PrepareClothInputs import read, save


def dot(a, b):
    return np.einsum("...i,...i->...", a, b)


def project(center, triangle):
    a, b, c = triangle.transpose(1, 0, 2)
    e, f = b - a, c - a
    normal = np.cross(e, f)
    n2 = dot(normal, normal)
    h = dot(center - a, normal) / np.maximum(n2, 1e-40)
    closest = center - h[:, None] * normal
    inside = n2 > 1e-30
    edges = ((a, b), (b, c), (c, a))
    for x, y in edges:
        inside &= dot(np.cross(y - x, center - x), normal) >= 0
    d2 = np.where(inside, h * h * n2, np.inf)
    for x, y in edges:
        delta = y - x
        t = dot(center - x, delta) / np.maximum(dot(delta, delta), 1e-40)
        point = x + np.clip(t, 0, 1)[:, None] * delta
        square = dot(center - point, center - point)
        use = square < d2
        closest[use] = point[use]
        d2[use] = square[use]
    return center - closest


def gap(triangle, a, b, thickness):
    axis = b[:, :3] - a[:, :3]
    dr = b[:, 3] - a[:, 3]
    start = np.zeros(len(a))
    end = np.ones(len(a))
    for _ in range(30 if np.any(axis) or np.any(dr) else 0):
        t = (start + end) * .5
        v = project(a[:, :3] + t[:, None] * axis, triangle)
        negative = dot(v, axis) < dr * np.sqrt(dot(v, v))
        start[negative] = t[negative]
        end[~negative] = t[~negative]
    t = (start + end) * .5
    v = project(a[:, :3] + t[:, None] * axis, triangle)
    return np.sqrt(dot(v, v)) - (a[:, 3] + t * dr) - thickness


def scan(points, spheres, meta):
    indices = np.asarray(meta["indices"]).reshape(-1, 3)
    thickness = meta["thickness"]
    pairs = meta["capsules"]
    attached = set(np.asarray(pairs).flatten())
    shapes = pairs + [[i, i] for i in range(meta["spheres"]) if i not in attached]
    nf = len(points)
    # Censored above 5 mm. The moving ball hull lies inside the endpoint AABB.
    band = .005
    frame_min = np.full((nf, len(indices)), band)
    checked = 0
    for low in range(0, nf, 32):
        high = min(nf, low + 32)
        tri = points[low:high, indices]
        lo, hi = tri.min(axis=2), tri.max(axis=2)
        for i, j in shapes:
            a, b = spheres[low:high, i], spheres[low:high, j]
            r = a[:, 3:] + thickness + band
            s = b[:, 3:] + thickness + band
            mn = np.minimum(a[:, :3] - r, b[:, :3] - s)
            mx = np.maximum(a[:, :3] + r, b[:, :3] + s)
            u, v = np.where(np.all((hi >= mn[:, None]) & (lo <= mx[:, None]), axis=2))
            if not len(u):
                continue
            # A second, independent lower bound using the triangle bounding ball.
            z = tri[u, v]
            center = z.mean(axis=1)
            radius = np.sqrt(dot(z-center[:, None], z-center[:, None]).max(axis=1))
            axis = b[u, :3] - a[u, :3]
            t = dot(center - a[u, :3], axis) / np.maximum(dot(axis, axis), 1e-40)
            d = center - a[u, :3] - np.clip(t, 0, 1)[:, None] * axis
            keep = dot(d, d) <= (radius + np.maximum(r[u, 0], s[u, 0]))**2
            u, v = u[keep], v[keep]
            checked += len(u)
            g = gap(tri[u, v], a[u], b[u], thickness)
            require(np.isfinite(g).all(), "Nonfinite clearance")
            frame_min[low+u, v] = np.minimum(frame_min[low+u, v], g)
    worst, face = map(int, np.unravel_index(np.argmin(frame_min), frame_min.shape))
    f, t = np.where(frame_min < 0)
    a, b, c = points[f[:, None], indices[t]].transpose(1, 0, 2)
    areas = np.linalg.norm(np.cross(b-a, c-a), axis=1)*.5
    present = np.unique(f)
    spans = np.split(present, np.where(np.diff(present) > 1)[0]+1)
    return dict(faceSamples=int(frame_min.size), tested=checked, bandMm=band*1000,
                minGapMm=float(frame_min.min()*1000), frame=worst, face=face,
                vertices=indices[face].tolist(), intersectingFaceSamples=len(f),
                p99DepthMm=float(max(0., -np.percentile(frame_min, 1))*1000),
                affectedFrames=len(present), longestFrames=max(map(len, spans)),
                affectedAreaTimeUpperMm2S=float(areas.sum()*1e6/60),
                events=[dict(frame=int(i), face=int(j), gapMm=float(frame_min[i,j]*1000))
                        for i,j in zip(f,t)])


def main():
    args = argparse.ArgumentParser()
    args.add_argument("capture", type=Path)
    args.add_argument("output", type=Path)
    options = args.parse_args()
    report = {}
    for path in sorted(options.capture.glob("contact-*.json")):
        meta = read(path)
        nv, ns = meta["vertices"], meta["spheres"]
        f = np.fromfile(path.with_suffix(".f32"), dtype="<f4").astype(float)
        data = f.reshape(meta["frames"], 4*ns + 6*nv)
        require(np.isfinite(data).all() and meta["entity"] not in report, "Invalid actor trace")
        spheres = data[:, :4*ns].reshape(-1, ns, 4)
        both = data[:, 4*ns:].reshape(-1, 2, nv, 3)
        entry = report[meta["entity"]] = {"name": meta["name"]}
        for k, name in enumerate(("raw", "packed")):
            entry[name] = result = scan(both[:, k], spheres, meta)
            print(meta["name"], name, result["minGapMm"], result["frame"], result["face"],
                  result["intersectingFaceSamples"])
    workload = read(options.capture/"workload.json")
    require(len(report) == 2*workload["options"]["actors"] > 0, "Missing Cloth panels")
    options.output.mkdir(parents=True)
    save(options.output, "contact.json", report)
    require(all(r[k]["minGapMm"] >= -1 for r in report.values() for k in ("raw", "packed")),
            "Actor triangle penetrated the contact shell by more than 1 mm")


if __name__ == "__main__":
    main()
