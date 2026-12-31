"""Check non-coplanar VF and EE crossings on recorded, linearly interpolated panels.

Input pairs come from the union of several independent full-surface audits.
This does not infer solver substeps or claim coverage outside those pairs.
Each polynomial is the determinant of three time-dependent relative vectors.
"""
import argparse
import csv
from collections import defaultdict
from pathlib import Path

import numpy as np

from CheckClothBaseline import require
from PrepareClothInputs import read, save


def det(a,b,c):
    return np.einsum("ij,ij->i",np.cross(a,b),c)


def events(samples,kind):
    # Bernstein sign exclusion, followed by cubic roots in the original basis.
    # Edge and vertex indices are fixed across all frames.
    ab=samples[:,1:]-samples[:,:1]
    a,b,c=ab[:-1].transpose(1,0,2)
    u,v,w=np.diff(ab,axis=0).transpose(1,0,2)
    p=det(a,b,c)
    q=det(u,b,c)+det(a,v,c)+det(a,b,w)
    r=det(u,v,c)+det(u,b,w)+det(a,v,w)
    s=det(u,v,w)
    bounds=np.array([p,p+q/3,p+(2*q+r)/3,p+q+r+s])
    live=(bounds.min(axis=0)<=0)&(bounds.max(axis=0)>=0)
    for f in np.flatnonzero(live):
        poly=np.array([s[f],r[f],q[f],p[f]])
        if np.max(np.abs(poly))<1e-19:
            continue  # Coplanar or unresolved by the orientation polynomial.
        for root in np.roots(poly):
            if abs(root.imag)>1e-8 or not 0<root.real<=1:
                continue
            t=float(root.real)
            if abs(np.polyval(poly,t))>1e-12 or abs(np.polyval(np.polyder(poly),t))<1e-16:
                continue
            x,y,z,h=(1-t)*samples[f]+t*samples[f+1]
            if kind=="VF":
                matrix=np.stack([z-y,h-y],axis=1)
                right=x-y
            else:
                matrix=np.stack([y-x,z-h],axis=1)
                right=z-x
            uv,_,rank,_=np.linalg.lstsq(matrix,right,rcond=None)
            if rank!=2 or np.linalg.norm(matrix@uv-right)>1e-8:
                continue
            if np.min(uv)<=1e-7 or np.max(uv)>=1-1e-7 or (kind=="VF" and sum(uv)>=1-1e-7):
                continue
            yield int(f),t


def features(a,b):
    for v in a:
        yield "VF",[v,*b]
    for v in b:
        yield "VF",[v,*a]
    for i in range(3):
        for j in range(3):
            yield "EE",[a[i-1],a[i],b[j-1],b[j]]


def main():
    parser=argparse.ArgumentParser()
    for name in ("imports","capture","output"):
        parser.add_argument(name,type=Path)
    parser.add_argument("audit",nargs="*",type=Path)
    parser.add_argument("--strict",action="store_true",
                        help="Negative controls only. Report a crossing as a test failure, independent of quality.")
    parser.add_argument("--microsteps",action="store_true")
    args=parser.parse_args()
    require(not args.output.exists(),"Use a new output directory")
    records=read(args.capture/"cloth-source-physics.json")
    layout=records["layout"]
    require(records["recordFrames"]==list(range(1200)),"Incomplete long trace")
    cases=defaultdict(set)
    for path in args.audit:
        with path.open(encoding="utf-8",newline="") as stream:
            for row in csv.DictReader(stream):
                if int(row["existed_at_rest"])==0:
                    cases[row["piece"].split(" / ")[1]].add((int(row["faceA"]),int(row["faceB"])))
    # Keep regressions independent of whether the tested version still has a frame-end intersection.
    # Bind the source triangle IDs to the imported geometry fingerprints, never to an asset name alone.
    known={
        "8389f0be9349c4e9": ((304,737),(163,737)),    # SmallRug 265 vs 987,856,855
        # PinkCloth. Include the isolated frame-387 crossing from the local support experiment.
        "46b7867e93bee6f4": ((116,1585),(108,1585),(53,242)),
    }
    for item in layout:
        if item.get("source") in known:
            cases[item["name"].split(" / ")[1]].update(known[item["source"]])
    require(any(cases.values()),"No audit pairs or known regression geometry")
    micro=args.microsteps
    if micro:
        require(records.get("recordMicrosteps"),"Missing accepted microsteps")
    data=np.memmap(args.capture/"positions.f32",mode="r",dtype="<f4").reshape(1200,-1,3)
    offset=0
    report={}
    tests=[]
    for item in layout:
        offset+=item["particles"]
        name=item["name"]
        asset=name.split(" / ")[1]
        src=read(args.imports/(asset+".json"))
        tri=np.array(src["indices"]).reshape(-1,3)
        end=offset+item["vertices"]
        results=[]
        count=0
        labels=set()
        if micro:
            index=len(report)
            timeline=read(args.capture/f"steps-{index}.json")
            times=np.array(timeline["times"])
            steps=np.array(timeline["frames"])
            require(timeline["name"]==name and len(times)==len(steps)+1 and np.all(np.diff(times)>0)
                    and len(steps)==sum(x["microsteps"] for x in records["samples"] if x["name"]==name),
                    "Non-contiguous or misidentified microstep history")
            local=np.memmap(args.capture/f"steps-{index}.f32",mode="r",dtype="<f4")
            visible=local.reshape(len(times),item["particles"]+item["vertices"],3)[:,item["particles"]:]
        else:
            visible=data[:,offset:end]
        intervals=len(visible)-1
        for i,j in sorted(cases[asset]):
            for kind,ids in features(tri[i],tri[j]):
                # 多对三角面可能共享同一个特征。按实体和无向边去重，保留其首次来源。
                label=(kind,ids[0],*sorted(ids[1:])) if kind=="VF" else (
                    kind,*sorted((tuple(sorted(ids[:2])),tuple(sorted(ids[2:])))))
                if label in labels:
                    continue
                labels.add(label)
                count+=1
                positions=visible[:,ids].astype(float)
                for f,t in events(positions,kind):
                    hit=dict(faceA=i,faceB=j,kind=kind,indices=list(map(int,ids)),frame=f,time=t)
                    if micro:
                        hit.update(frame=int(steps[f]),microstep=f,seconds=float(times[f]+t*(times[f+1]-times[f])))
                    results.append(hit)
                    # Input for the engine's swept-distance routine on the identical recorded segment.
                    tests.append(dict(id=f"trace-{len(tests)}",kind=kind,distance=1e-6,
                                      start=positions[f].tolist(),end=positions[f+1].tolist()))
        report[name]=dict(pairs=len(cases[asset]),features=count,intervals=intervals*count,crossings=results,
                          microsteps=micro,segments=intervals)
        offset=end
    require(offset==data.shape[1],"Layout mismatch")
    total=sum(item["intervals"] for item in report.values())
    require(total>0,"No applicable face pairs")
    args.output.mkdir(parents=True)
    save(args.output,"crossings.json",report)
    save(args.output,"replay.json",{"cases":tests})
    print("Feature intervals",total,"interior crossings",len(tests))
    if args.strict:
        require(not tests,"Interior cloth feature crossing detected")


if __name__=="__main__":
    main()
