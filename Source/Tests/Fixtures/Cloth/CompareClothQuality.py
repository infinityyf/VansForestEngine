"""Compare each placed panel with the frozen NvCloth capture. Geometric events are diagnostic."""
import argparse
import math
from collections import defaultdict
from pathlib import Path

from CheckClothBaseline import require
from PrepareClothInputs import read, save


def compare(args):
    base, new = (read(d / "cloth-source-physics.json") for d in (args.reference, args.candidate))
    require(all(base[k] == new[k] for k in ("layout", "weatherSamples", "fixedTimeStep", "recordFrames")),
            "Capture inputs differ")
    require(base["recordFrames"] == list(range(1200)) and len(base["layout"]) == 45,
            "Expected the complete 45-piece replay")
    depths = [read(d / "intersections.json") for d in (args.reference_audit, args.candidate_audit)]
    motion, edges = read(args.motion), read(args.edges)
    names = {row["name"] for row in base["layout"]}
    require(len(names) == 45 and all(set(table) == names for table in (*depths, motion, edges)),
            "Incomplete or mismatched quality reports")
    by_name = []
    for run in (base, new):
        index = defaultdict(list)
        for row in run["samples"]:
            index[row["name"]].append(row)
        require(set(index) == names and all([s["frame"] for s in rows] == list(range(1200))
                                           for rows in index.values()), "Invalid panel timeline")
        by_name.append(index)
    pieces = {}
    failures = []
    if not new["accepted"] or new["diagnosticFrames"]:
        failures.append("source replay contract")
    for name in sorted(names):
        sides = []
        for i, label in enumerate(("reference", "candidate")):
            audit = depths[i][name]
            require(audit["samples"] == 1200 and not audit["microsteps"], "Need frame-end audits")
            m = motion[name][label]
            samples = by_name[i][name]
            metrics = {key: audit[key] for key in (
                "samplesWithNewIntersections", "peakNewPairs", "maximumSumMm", "summedMmSamples",
                "peakPairDepthMm", "p99FrameDepthMm", "summedFrameDepthMm", "longestPairRun",
                "existingPairPeakDepthMm", "deepestPair", "deepestSample", "longestPair", "longestRunEnd")}
            metrics.update(visibleStretch=max(s["renderStretch"] for s in samples),
                           proxyStretch=max(s["stretch"] for s in samples),
                           reversalMm=m["reversalMm"], halfResponseFrames=m["halfResponseFrames"],
                           jitterP95Mm=m["frames840-1199"]["secondDifferenceMm"]["p95"],
                           strainP95=m["strain"]["p95"], shearP95=m["shear"]["p95"])
            require(all(math.isfinite(v) for v in metrics.values() if isinstance(v, float)), "Nonfinite metric")
            sides.append(metrics)
        x, y = sides
        require(edges[name]["samples"] == 1200, "Missing edge samples")
        if edges[name]["maxRatio"] > 1.5 or edges[name]["maxExcessM"] > 0:
            failures.append(name + " visible stretch")
        if y["proxyStretch"] >= 1.25 or y["reversalMm"] <= 2:
            failures.append(name + " proxy stretch or wind response")
        review = [key for key in ("peakPairDepthMm", "p99FrameDepthMm", "summedFrameDepthMm",
                     "longestPairRun", "existingPairPeakDepthMm", "summedMmSamples", "maximumSumMm",
                     "visibleStretch", "jitterP95Mm", "strainP95", "shearP95") if y[key] > x[key]]
        pieces[name] = dict(reference=x, candidate=y, reviewIncreases=review,
                            windRatio=motion[name]["windRatio"], edge=edges[name])
    result = dict(absoluteFailures=failures, absolutePass=not failures,
                  scope="Frame-end depth is the minimum separation of a triangle pair in mm. "
                        "Counts, depth and duration locate differences for per-piece review. "
                        "Visual, layer order, motion and actor acceptance are separate.",
                  pieces=pieces)
    save(args.output.parent, args.output.name, result)
    print("Panels", len(pieces), "absolute failures", len(failures),
          "peak depth increases", sum("peakPairDepthMm" in x["reviewIncreases"] for x in pieces.values()))
    require(not failures, "Absolute cloth contract failed: " + str(failures))


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    for key in ("reference", "candidate", "reference_audit", "candidate_audit", "motion", "edges", "output"):
        parser.add_argument(key, type=Path)
    compare(parser.parse_args())
