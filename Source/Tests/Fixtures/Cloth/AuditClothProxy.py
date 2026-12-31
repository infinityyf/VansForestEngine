"""Offline, double precision audit of the source to proxy transfer and the pink edge regression."""
from collections import defaultdict
from pathlib import Path
import argparse
import math
import struct

from PrepareClothInputs import read, save
from CheckClothBaseline import require


def sub(p, q):
    return tuple(x-y for x,y in zip(p,q))


def cross(a,b):
    x,y,z = a
    u,v,w = b
    return (y*w-z*v,z*u-x*w,x*v-y*u)


def area_vector(p,q,r):
    return cross(sub(q,p),sub(r,p))


def blend(ids, weights, get):
    return tuple(sum(get(i)[k]*w for i,w in zip(ids,weights)) for k in range(3))


def audit(component, imported):
    b = component["meshBinding"]
    require(b["geometryFingerprint"] == imported["geometryFingerprint"], "Wrong mesh")
    mesh = b["simulationMesh"]
    ids = mesh["triangles"]
    faces = [ids[i:i+3] for i in range(0,len(ids),3)]
    representatives = {v:g[0] for g in b["weldGroups"] for v in g}
    retained = set(ids)
    particle = {}
    vertices = [v["position"] for v in imported["vertices"]]
    for i in range(len(vertices)):
        j = representatives.get(i,i)
        if j in retained:
            particle.setdefault(j,len(particle))
    require(len(particle)==len(retained), "Proxy indexed a nonrepresentative")
    pins = [representatives.get(p["vertex"],p["vertex"]) for p in b["pins"]]
    require(len(set(pins))==len(pins) and set(pins)<=retained, "Lost or merged pins")

    edges, groups = defaultdict(list), defaultdict(list)
    for fi,face in enumerate(faces):
        groups[tuple(sorted(face))].append(fi)
        for k in range(3):
            a,c,d = face[k], face[(k+1)%3], face[(k+2)%3]
            edges[min(a,c),max(a,c)].append((fi,1 if a<c else -1,d))
    island = list(range(len(faces)))

    def find(i):
        while island[i]!=i:
            island[i] = island[island[i]]
            i = island[i]
        return i

    uncommon = []
    ordinary = 0
    for edge,fan in sorted(edges.items()):
        if len(fan)==1:
            continue
        if len(fan)==2 and fan[0][1]!=fan[1][1] and fan[0][2]!=fan[1][2]:
            a,bid = (find(f[0]) for f in fan)
            island[max(a,bid)] = min(a,bid)
            ordinary += 1
        else:
            uncommon.append(dict(edge=edge, fan=fan))
    for e in uncommon:
        e["regularPatches"] = [find(f[0]) for f in e["fan"]]
    # Keep the full source area, including the share of zero inverse mass pins.
    source_area = [0.]*len(vertices)
    index = imported["indices"]
    for k in range(0,len(index),3):
        tri = index[k:k+3]
        area = math.hypot(*area_vector(*(vertices[i] for i in tri)))/2
        if area>1e-12:
            for v in tri:
                source_area[v] += area/3
    areas = [0.]*len(particle)
    require(len(mesh["surfaceBindings"])==len(vertices),"Binding count mismatch")
    for i,bind in enumerate(mesh["surfaceBindings"]):
        rep = representatives.get(i,i)
        weights = bind["weights"]
        require(min(weights)>=0 and abs(sum(weights)-1)<1e-4,"Invalid weights")
        face = faces[bind["triangle"]]
        if rep in particle:
            require(rep in face and weights[face.index(rep)]>=.99998, "Retained vertex drift")
            areas[particle[rep]] += source_area[i]
        else:
            for v,w in zip(face,weights):
                areas[particle[v]] += w*source_area[i]/sum(weights)
    require(abs(sum(source_area)-sum(areas))<1e-9 and min(areas)>0, "Area lost")
    return dict(fingerprint=imported["geometryFingerprint"],particle=particle,pins=[particle[i] for i in pins],
                areaM2=sum(areas),particleAreaM2=areas,massKg=sum(areas)*component["simulation"]["massPerArea"],
                faces=len(faces),edges=len(edges),regular=ordinary,abnormal=uncommon,
                coincident=[g for g in groups.values() if len(g)>1],regularPatch=[find(i) for i in range(len(faces))])


def pink_trace(directory,component,imported,topology):
    report = read(directory/"cloth-source-physics.json")
    mesh = component["meshBinding"]["simulationMesh"]
    faces = mesh["triangles"]
    handles = [1358,997]
    particle = topology["particle"]
    vertices = [v["position"] for v in imported["vertices"]]
    incident = {v:[faces[i:i+3] for i in range(0,len(faces),3) if v in faces[i:i+3]]
                for v in (159,564,602,754)}
    rows = []
    with (directory/"positions.f32").open("rb") as stream:
        for f in report["recordFrames"]:
            for layout in report["layout"]:
                n = layout["particles"]
                size = 12*(n+layout["vertices"])
                if "PinkCloth" not in layout["name"]:
                    stream.seek(size,1)
                    continue
                require(layout["source"] == topology["fingerprint"] and layout["pins"]==topology["pins"],
                        "Source or pin order changed")
                data = stream.read(size)
                def at(i):
                    return struct.unpack_from("<fff",data,i*12)
                def sample(v):
                    return at(particle[v])
                offsets,centers,visible = [],[],[]
                for v in handles:
                    binding = mesh["surfaceBindings"][v]
                    first = binding["triangle"]*3
                    tri = faces[first:first+3]
                    weights = [w/sum(binding["weights"]) for w in binding["weights"]]
                    offsets.append(math.dist(vertices[v],blend(tri,weights,vertices.__getitem__)))
                    centers.append(blend(tri,weights,sample))
                    visible.append(at(n+v))
                residual = [sub(v,c) for v,c in zip(visible,centers)]
                local = {}
                for v,fan in incident.items():
                    vectors = [area_vector(*map(sample,tri)) for tri in fan]
                    local[v] = dict(point=sample(v),areaM2=sum(math.hypot(*a) for a in vectors)/2,
                                    orientedSumM2=math.hypot(*map(sum,zip(*vectors)))/2)
                base,final = math.dist(*centers),math.dist(*visible)
                rows.append(dict(frame=f,instance=layout["name"],centers=centers,rendered=visible,
                                 residual=residual,staticOffsetM=offsets,baseMm=base*1e3,finalMm=final*1e3,
                                 evidence=local,excessMm=(abs(base-final)-sum(offsets))*1e3))
    return dict(vertices=handles,observations=rows,worst=max(rows,key=lambda row:row["finalMm"]),
                maxExcessMm=max(r["excessMm"] for r in rows))


def main():
    parser = argparse.ArgumentParser()
    for key in ("project","imports","output"):
        parser.add_argument(key,type=Path)
    parser.add_argument("--trace",type=Path,action="append",default=[])
    args = parser.parse_args()
    args.output.mkdir(exist_ok=False)
    prefab = read(args.project/"Assets/ClothesLine/ClothesLine.vprefab")
    totals = defaultdict(int)
    for e in prefab["entities"]:
        for c in e["components"]:
            if c["type"]!="Cloth":
                continue
            key=e["name"]
            imported=read(args.imports/(key+".json"))
            data=audit(c["data"],imported)
            save(args.output,key+".json",data)
            for name in ("faces","edges","regular"):
                totals[name]+=data[name]
            for name in ("particle","pins","coincident"):
                totals[name]+=len(data[name])
            totals["multi"]+=sum(len(f["fan"])>2 for f in data["abnormal"])
            totals["irregularPair"]+=sum(len(f["fan"])==2 for f in data["abnormal"])
            if "PinkCloth" in key:
                for directory in args.trace:
                    trace=pink_trace(directory,c["data"],imported,data)
                    save(args.output,directory.name+".json",trace)
                    print(directory.name, {k:trace["worst"][k] for k in ("frame","baseMm","finalMm","staticOffsetM")},
                          "maxExcessMm",trace["maxExcessMm"])
    full = {k:5*v for k,v in totals.items()}
    print(full)
    require(full==dict(faces=28630,edges=42920,regular=41700,particle=14400,pins=8700,coincident=65,
                       multi=430,irregularPair=75),"Original proxy graph changed")
    save(args.output,"totals.json",full)


if __name__ == "__main__":
    main()
