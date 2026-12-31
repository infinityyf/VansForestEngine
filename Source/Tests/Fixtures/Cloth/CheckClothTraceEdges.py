"""Independently enforce both visible-edge limits on every captured frame."""
import argparse
import csv
from pathlib import Path
import numpy as np

from CheckClothBaseline import read_run, require
from PrepareClothInputs import read, save


def scan(directory, imports, output, micro=False, diagnose_failure=False):
    # An ablation can fail motion or edge quality. Still verify every part of its input history.
    run = read_run(directory, 1200, expected_pass=not diagnose_failure)
    damage = []
    require(run["recordFrames"] == list(range(1200)), "Incomplete raw capture")
    stride = sum(m["particles"] + m["vertices"] for m in run["layout"])
    x = np.memmap(directory/"positions.f32", mode="r", dtype="<f4").reshape(1200, stride, 3)
    data = {}
    cursor = 0
    prefix = output.with_suffix(".csv")
    with prefix.open("x", newline="", encoding="utf-8") as stream:
        writer = csv.writer(stream)
        writer.writerow(["name","step" if micro else "frame","edgeA","edgeB","maxRatio","limitEdgeA","limitEdgeB","maxExcessM"])
        for idx,m in enumerate(run["layout"]):
            name = m["name"]
            asset = name.split(" / ")[-1]
            src = read(imports / (asset+".json"))
            require(m["source"] == src["geometryFingerprint"] and m["vertices"] == len(src["vertices"]),
                    "Mesh changed during capture")
            rest = np.array([v["position"] for v in src["vertices"]])
            t = np.asarray(src["indices"]).reshape(-1,3)
            edges = np.unique(np.sort(np.vstack([t[:,[i,i-1]] for i in range(3)]),axis=1),axis=0)
            length = np.linalg.norm(rest[edges[:,0]]-rest[edges[:,1]],axis=-1)
            mask = length > 1e-7
            edges,length = edges[mask],length[mask]
            cursor += m["particles"]
            if micro:
                require(run.get("recordMicrosteps"), "Missing microstep capture")
                meta = read(directory/f"steps-{idx}.json")
                require(meta["name"]==name and len(meta["times"])==len(meta["frames"])+1,
                        "Unexpected microstep data")
                rows = np.memmap(directory/f"steps-{idx}.f32",mode="r",dtype="<f4")
                y = rows.reshape(len(meta["times"]),m["particles"]+m["vertices"],3)[:,m["particles"]:]
            else:
                y = x[:,cursor:cursor+m["vertices"]]
            cursor += m["vertices"]
            ratios,excess = [],[]
            for start in range(0,len(y),40):
                p = y[start:start+40].astype(float)
                require(np.isfinite(p).all(), "Invalid visible position")
                d = np.linalg.norm(p[:,edges[:,0]]-p[:,edges[:,1]],axis=-1)
                r = d/length
                e = d-1.25*length-.01
                for frame,(i,j) in enumerate(zip(r.argmax(axis=1),e.argmax(axis=1))):
                    writer.writerow([name,start+frame,*edges[i],r[frame,i],*edges[j],e[frame,j]])
                    ratios.append(float(r[frame,i]))
                    excess.append(float(e[frame,j]))
            item = dict(edgeCount=len(edges),maxRatio=max(ratios),frame=ratios.index(max(ratios)),
                        maxExcessM=max(excess),tightestFrame=excess.index(max(excess)))
            item["samples"]=len(y)
            data[name] = item
            if asset.endswith("_PinkCloth"):
                track = np.linalg.norm(y[:,1358].astype(float)-y[:,997].astype(float),axis=1)
                item["pink1358_997"] = dict(lengthM=float(track.max()),frame=int(track.argmax()),
                                            restM=float(np.linalg.norm(rest[1358]-rest[997])))
            if micro:
                item["step"]=item.pop("frame")
                item["tightestStep"]=item.pop("tightestFrame")
                if "pink1358_997" in item:
                    pink=item["pink1358_997"]
                    pink["step"]=pink.pop("frame")
            if item["maxRatio"] > 1.5 or item["maxExcessM"] > 0:
                damage.append(name)
    require(len(data)==45 and cursor==stride, "Invalid mesh layout")
    save(output.parent,output.name,data)
    print("Edges checked",sum(i["edgeCount"]*i["samples"] for i in data.values()),
          "peak ratio",max(i["maxRatio"] for i in data.values()),
          "smallest remaining allowance mm",-1000*max(i["maxExcessM"] for i in data.values()))
    require(not damage, f"Visible damage on {len(damage)} items: {damage}")
    require(run["accepted"], "Source run failed. Saved diagnostic edge measurements only.")


if __name__=="__main__":
    parser = argparse.ArgumentParser()
    for key in ("capture","imports","output"):
        parser.add_argument(key,type=Path)
    parser.add_argument("--microsteps",action="store_true")
    parser.add_argument("--diagnose-failure",action="store_true",
                        help="Inspect a rejected run. Save measurements and still return failure.")
    args = parser.parse_args()
    scan(args.capture,args.imports,args.output,args.microsteps,args.diagnose_failure)
