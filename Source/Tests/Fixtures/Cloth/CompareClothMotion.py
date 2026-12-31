"""Compare per-piece motion on matched, full-position captures. No timing from these runs is eligible."""
import argparse
from pathlib import Path

import numpy as np

from CheckClothBaseline import require
from PrepareClothInputs import read, save


def distribution(values):
    a = np.asarray(values, dtype=np.float64).ravel()
    require(a.size and np.isfinite(a).all(), "Empty or nonfinite motion metric")
    values = np.percentile(a, [5, 50, 95, 99, 100])
    return dict(zip(("p05","p50","p95","p99","max"),values.tolist()))


def material(points, rest, faces, hinges):
    # 在每个单元自己的静止切面上求形变梯度，法向和曲率使用同一组有向面。
    a,b,c = (rest[col] for col in faces.T)
    e,f = b-a,c-a
    norm = lambda x: np.linalg.norm(x,axis=-1)
    dot = lambda x,y: np.sum(x*y,axis=-1)
    base,area2 = norm(e),norm(np.cross(e,f))
    require(np.all(area2>0),"Degenerate rest triangle")
    inv = 1/base
    skew,alt = -dot(e,f)*inv/area2,base/area2
    stretch,shear,bend = [],[],[]
    for begin in range(0,len(points),60):
        x = points[begin:begin+60]
        e = x[:,faces[:,1]]-x[:,faces[:,0]]
        f = x[:,faces[:,2]]-x[:,faces[:,0]]
        u = e*inv[:,None]
        v = e*skew[:,None]+f*alt[:,None]
        stretch.append(np.maximum(np.abs(norm(u)-1),np.abs(norm(v)-1)))
        shear.append(np.abs(dot(u,v)))
        if len(hinges):
            n = np.cross(e,f)
            lengths=norm(n)
            require(np.all(lengths>0),"Collapsed material triangle")
            n /= lengths[:,:,None]
            cos_angle=dot(n[:,hinges[:,0]],n[:,hinges[:,1]])
            bend.append(np.arccos(np.clip(cos_angle,-1,1)))
    return dict(strain=distribution(np.concatenate(stretch)),shear=distribution(np.concatenate(shear)),
                absoluteDihedralRad=distribution(np.concatenate(bend)) if bend else None)


def motion(points, rest, free, windows):
    offsets=(points[:,free]-rest[free])*1000
    mean=np.mean(offsets,axis=1)
    mid=len(points)//2
    z=mean[:,2]
    direction=np.sign(z[-20:].mean()-z[mid-20:mid].mean())
    half=.5*(z[mid-20:mid].mean()+z[-20:].mean())
    switch=np.flatnonzero((z[mid:]-half)*direction>=0)
    result=dict(halfResponseFrames=int(switch[0]) if switch.size else None,
                reversalMm=float(abs(z[mid-20:mid].mean()-z[-20:].mean())))
    for lo,hi in windows:
        r=offsets[lo:hi]
        result[f"frames{lo}-{hi-1}"]=dict(verticalMm=distribution(mean[lo:hi,1]),
            windZmm=distribution(mean[lo:hi,2]),
            amplitudeMm=distribution(np.linalg.norm(r,axis=-1)),
            secondDifferenceMm=distribution(np.linalg.norm(np.diff(r,n=2,axis=0),axis=-1)))
    return result


def topology(tris):
    edges={}
    for fi,face in enumerate(tris):
        for i in range(3):
            a,b,c=face[i],face[(i+1)%3],face[(i+2)%3]
            edges.setdefault((min(a,b),max(a,b)),[]).append((fi,a,c))
    return np.array([(a[0][0],a[1][0]) for a in edges.values()
                     if len(a)==2 and a[0][1]!=a[1][1] and a[0][2]!=a[1][2]],dtype=int)


def main():
    parser=argparse.ArgumentParser()
    for name in ("project","imports","audit","reference","candidate","output"):
        parser.add_argument(name,type=Path)
    args=parser.parse_args()
    dirs=[args.reference,args.candidate]
    a,b=(read(d/"cloth-source-physics.json") for d in dirs)
    require(a["layout"]==b["layout"] and a["weatherSamples"]==b["weatherSamples"] and
            a["fixedTimeStep"]==b["fixedTimeStep"] and a["recordFrames"]==b["recordFrames"]==list(range(1200)),
            "Requires complete matched long recordings")
    prefab=read(args.project/"Assets/ClothesLine/ClothesLine.vprefab")
    meshes={e["name"]:c["data"]["meshBinding"] for e in prefab["entities"]
            for c in e["components"] if c["type"]=="Cloth"}
    stride=sum(i["vertices"]+i["particles"] for i in a["layout"])
    raw=[np.memmap(d/"positions.f32",mode="r",dtype="<f4").reshape(1200,stride,3) for d in dirs]
    offset=0
    report={}
    for item in a["layout"]:
        name=item["name"]
        key=name.split(" / ")[-1]
        meta=read(args.audit/(key+".json"))
        ids=meta["particle"]
        rest=np.empty((len(ids),3))
        source=read(args.imports/(key+".json"))
        for vertex,p in ids.items():
            rest[p]=source["vertices"][int(vertex)]["position"]
        require(meta["fingerprint"]==item["source"] and meta["pins"]==item["pins"] and
                len(rest)==item["particles"], "Cooked correspondence changed")
        free=np.setdiff1d(np.arange(len(ids)),item["pins"])
        tri=meshes[key]["simulationMesh"]["triangles"]
        tri=np.array([ids[str(k)] for k in tri]).reshape(-1,3)
        # 整面固定的三角形没有运动信息，不能用它们稀释动态材料统计。
        tri=tri[np.any(np.isin(tri,free),axis=1)]
        hinges=topology(tri)
        surfaces={}
        for label,buf in zip(("reference","candidate"),raw):
            p=buf[:,offset:offset+len(ids)].astype(np.float64)-item["origin"]
            surfaces[label]=motion(p,rest,free,[(0,1200),(570,721),(840,1200)])
            surfaces[label].update(material(p,rest,tri,hinges))
        x,y=surfaces["reference"],surfaces["candidate"]
        surfaces["windRatio"]=y["reversalMm"]/x["reversalMm"]
        surfaces["tailCheck"]={k:y[k]["p95"]-x[k]["p95"] for k in ("strain","shear")}
        report[name]=surfaces
        offset+=item["particles"]+item["vertices"]
    require(len(report)==45 and offset==stride,"Incomplete trajectory")
    save(args.output.parent,args.output.name,report)
    for key in meshes:
        ratios=[v["windRatio"] for k,v in report.items() if k.endswith(" / "+key)]
        print(key,"reversal ratio",min(ratios),max(ratios))


if __name__=="__main__":
    main()
