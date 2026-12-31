"""Offline matched garment and vertex history comparison. NumPy is only used for the offline scan."""
import argparse
from pathlib import Path
import numpy as np

from CheckClothBaseline import compare_motion, require, read_run
from PrepareClothInputs import save


def describe(a, b, frames):
    distance = np.linalg.norm(a-b, axis=2)*1000
    require(np.isfinite(distance).all(), "Invalid sampled distance")
    fi, vi = (int(i) for i in np.unravel_index(distance.argmax(), distance.shape))
    history = [dict(frame=frames[f], referenceM=a[f,vi].tolist(), candidateM=b[f,vi].tolist())
               for f in range(max(0,fi-1),min(fi+2,len(frames)))]
    return dict(maxMm=float(distance[fi,vi]), frame=frames[fi], vertex=vi, history=history,
                p95Mm=float(np.percentile(distance,95)), p99Mm=float(np.percentile(distance,99)),
                rmsMm=float(np.mean(distance**2,dtype=np.float64)**.5))


def scan(reference, candidate):
    reports = [read_run(directory,1200) for directory in (reference,candidate)]
    a,b = reports
    require(a["layout"]==b["layout"] and a["weatherSamples"]==b["weatherSamples"] and
            a["recordFrames"]==b["recordFrames"]==list(range(1200)), "Different input timeline")
    layout = a["layout"]
    stride = sum(item["particles"]+item["vertices"] for item in layout)
    x,y = (np.memmap(directory/"positions.f32",dtype="<f4",mode="r").reshape(1200,stride,3)
           for directory in (reference,candidate))
    result = compare_motion(a,b)
    start = 0
    for item in layout:
        motion = result[item["name"]]
        for field in ("particles","vertices"):
            end = start+item[field]
            motion[field] = describe(x[:,start:end],y[:,start:end],a["recordFrames"])
            start = end
    return result


if __name__=="__main__":
    parser=argparse.ArgumentParser()
    for name in ("reference","candidate","output"):
        parser.add_argument(name,type=Path)
    args=parser.parse_args()
    result=scan(args.reference,args.candidate)
    save(args.output.parent,args.output.name,result)
    largest=max(result,key=lambda key:result[key]["maximumMm"])
    print(largest,result[largest]["frame"],result[largest]["maximumMm"],result[largest]["vertices"])
