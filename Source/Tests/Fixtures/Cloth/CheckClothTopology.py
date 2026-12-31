"""Independent comparison of native cook output against the original mesh audit."""
import argparse
import heapq
import math
from pathlib import Path

from CheckClothBaseline import require
from PrepareClothInputs import read, save


def attachment_distances(data, imported, mapping):
    # Use the original vertex correspondence, not the runtime edge list.
    coords = [v["position"] for v in imported["vertices"]]
    graph = [dict() for _ in mapping]
    faces = data["meshBinding"]["simulationMesh"]["triangles"]
    for i in range(0,len(faces),3):
        for j in range(3):
            a,b = faces[i+j],faces[i+(j+1)%3]
            graph[mapping[a]][mapping[b]]=graph[mapping[b]][mapping[a]]=math.dist(coords[a],coords[b])
    return graph


def verify(data, imported, expected, observed):
    area = expected["particleAreaM2"]
    pins = set(expected["pins"])
    count = len(area)
    require(count==len(observed["particleAreaM2"])==len(observed["inverseKg"]), "Particle count mismatch")
    density = data["simulation"]["massPerArea"]
    require(math.isclose(density,observed["massPerArea"],rel_tol=1e-6), "Density drift")
    for i,(a,b,w) in enumerate(zip(area,observed["particleAreaM2"],observed["inverseKg"])):
        require(math.isclose(a,b,abs_tol=1e-11,rel_tol=2e-5), f"Particle {i} area mismatch: {a} vs {b}")
        if i in pins:
            require(w==0, "Pin moved to the free set")
        else:
            require(math.isclose(w*a*density,1.,rel_tol=2e-5),"Inverse mass mismatch")
    mapping = {int(k):v for k,v in expected["particle"].items()}
    graph = attachment_distances(data,imported,mapping)
    require(expected["edges"]*2==sum(map(len,graph)), "Rest edge count mismatch")
    distance = [math.inf]*count
    queue = [(0,i) for i in pins]
    heapq.heapify(queue)
    while queue:
        length,i = heapq.heappop(queue)
        if distance[i]<=length:
            continue
        distance[i] = length
        for j,d in graph[i].items():
            if length+d < distance[j]:
                heapq.heappush(queue,(length+d,j))
    linked=set()
    for point,pin,length in observed["tethers"]:
        require(pin in pins and point not in linked and point not in pins,"Invalid tether identity")
        require(math.isclose(length,distance[point],abs_tol=1e-6,rel_tol=1e-5), "Tether path mismatch")
        linked.add(point)
    require(linked=={i for i,d in enumerate(distance) if i not in pins and math.isfinite(d)},"Attachment missing")
    patches=observed["facePatch"]
    require(len(patches)==expected["faces"],"Face lost")
    allowed=set()
    directed={}
    source=imported["indices"]
    weld={v:g[0] for g in data["meshBinding"]["weldGroups"] for v in g}
    for idx in range(0,len(source),3):
        a,b,c=[weld.get(v,v) for v in source[idx:idx+3]]
        for u,v,w in ((a,b,c),(b,c,a),(c,a,b)):
            directed.setdefault((u,v),[]).append(w)
    paired=set()
    for row in expected["abnormal"]:
        a,b=sorted(mapping[v] for v in row["edge"])
        u,v=row["edge"]
        pair=[]
        for sign,key in ((1,(u,v)),(-1,(v,u))):
            supporting=directed.get(key,[])
            if len(supporting)==1:
                matches=[(face,other) for face,order,other in row["fan"]
                         if order==sign and other==supporting[0]]
                if len(matches)==1:
                    pair+=matches
        if len(pair)==2 and pair[0][1]!=pair[1][1]:
            require(patches[pair[0][0]]==patches[pair[1][0]],"Original manifold split")
            paired.update((a,b,face) for face,_ in pair)
        for face,order,other in row["fan"]:
            allowed.add((a,b,face))
    seams={tuple(row) for row in observed["seams"]}
    require(seams==allowed-paired, "Inconsistent reconstruction of nonmanifold adjacency")
    require((len(allowed)-len(seams))%2==0,"Partial hinge")
    return dict(areaM2=sum(area),massKg=density*sum(area),pins=len(pins),free=count-len(pins),
                tethers=len(linked),unattached=count-len(pins)-len(linked),
                sheets=len(set(patches)),seamSides=len(seams),sourcePairs=(len(allowed)-len(seams))//2,
                envelopeMm=1000*observed["envelope"])


def check(args):
    report=read(args.replay)
    prefab=read(args.project/"Assets/ClothesLine/ClothesLine.vprefab")
    results={}
    for e in prefab["entities"]:
        for c in e["components"]:
            if c["type"]!="Cloth":
                continue
            label=e["name"]
            rows=[v for name,v in report["garments"].items() if name.endswith(" / "+label)]
            require(len(rows)==5 and all(r==rows[0] for r in rows), "Non-reproducible shared topology")
            results[label]=verify(c["data"],read(args.imports/(label+".json")),
                                   read(args.audit/(label+".json")),rows[0])
    require(len(results)==9 and len(report["garments"])==45, "Lost garment")
    require(report["summary"]["frames"]==1200 and report["summary"]["peakMeters"]<=1e-6,
            "Frozen surface reconstruction failed")
    save(args.replay.parent,"verified.json",results)
    print(report["summary"])
    print("verified",len(results),"assets,",sum(r["sourcePairs"] for r in results.values()),"source pairs")


if __name__=="__main__":
    parser=argparse.ArgumentParser()
    for key in ("project","imports","audit","replay"):
        parser.add_argument(key,type=Path)
    check(parser.parse_args())
