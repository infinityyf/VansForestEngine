"""Verify the DemoHall2 leave-and-return route against native residency snapshots."""

import argparse
import hashlib
import json
import math
from collections import Counter
from pathlib import Path

from GI.CheckGIPlayRoute import fingerprint


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def check(run, scene_path, route_path):
    validation = read(run / "profile-validation.json")
    assert validation["passed"] and validation["normal_shutdown"] and validation["allocations_zero"]
    project = Path(validation["project"])
    assert (project / read(project / "ForestProject.json")["defaultScene"]).resolve() == scene_path.resolve()
    report = read(run / "data/route_cadence.json")
    assert report["complete"] and report["detailedProfilerFrames"] == 0
    metadata = report["metadata"]
    route = read(route_path)["keys"]
    assert Path(metadata["cameraRoute"]["source"]).resolve() == route_path.resolve()
    assert metadata["cameraRoute"]["sourceFnv1a64"] == fingerprint(route_path.read_bytes())
    assert metadata["cameraRoute"]["durationSeconds"] == route[-1]["seconds"]
    assert metadata["renderedCamera"]["poseMismatchFrames"] == 0

    config = read(scene_path)["settings"]["reflectionProbes"]
    partition_ids = {partition["name"]: partition["id"] for partition in config["partitions"]}
    probe_partitions = [partition["id"] for partition in config["partitions"] for _ in partition["probes"]]
    byte_limit = config["streaming"]["gpuBudgetMiB"] * 1024 * 1024
    trace = metadata["reflectionResidencyTrace"]
    samples = [s for s in trace["samples"] if s["phase"] == "measuring"]
    assert samples and all(
        a["hostNs"] < b["hostNs"] and a["acceptedPacket"] < b["acceptedPacket"]
        for a, b in zip(samples, samples[1:])
    )
    for sample in samples:
        state = sample["residency"]
        assert state["available"] and state["logicalProbes"] == len(probe_partitions)
        resident = state["residentProbeIndices"]
        assert resident == sorted(set(resident)) and all(0 <= i < len(probe_partitions) for i in resident)
        assert Counter(probe_partitions[i] for i in resident) == state["residentByPartition"]
        assert 0 <= state["physicalPageBytes"] <= byte_limit
        assert 0 <= state["publishedPages"] <= len(resident)
        assert not resident or state["physicalPageBytes"] > 0

    def at(position, start=0, end=len(samples)):
        return [i for i in range(start, end) if math.dist(samples[i]["position"], position) < 0.05]

    def published_at(position, room, start=0, end=len(samples)):
        partition = partition_ids[room]
        visits = at(position, start, end)
        first = next(i for i in visits if samples[i]["residency"]["residentByPartition"].get(partition, 0))
        return {"firstSample": first, "sampleDelaySeconds": (samples[first]["hostNs"] - samples[visits[0]]["hostNs"]) / 1e9}

    outside = at(route[5]["position"])
    assert outside and outside == list(range(outside[0], outside[-1] + 1))
    assert (samples[outside[-1]]["hostNs"] - samples[outside[0]]["hostNs"]) / 1e9 > config["streaming"]["idleReleaseSeconds"]
    zero = next(i for i in outside if samples[i]["residency"]["physicalPageBytes"] == 0)
    assert all(samples[i]["residency"]["publishedPages"] == 0 and
               samples[i]["residency"]["physicalPageBytes"] == 0 for i in range(zero, outside[-1] + 1))
    k03_first = published_at(route[0]["position"], "TownInteriorK03", end=outside[0])
    g01 = published_at(route[7]["position"], "TownInteriorG01", outside[-1] + 1)
    h01 = published_at(route[9]["position"], "TownInteriorH01", g01["firstSample"] + 1)
    k03_return = published_at(route[11]["position"], "TownInteriorK03", h01["firstSample"] + 1)

    return {
        "passed": True,
        "scope": "Sampled render-thread publication and physical page residency, independent of timing acceptance",
        "sceneSha256": hashlib.sha256(scene_path.read_bytes()).hexdigest(),
        "routeSha256": hashlib.sha256(route_path.read_bytes()).hexdigest(),
        "samples": len(samples),
        "minimumSampleSpacingMs": trace["minimumSampleSpacingMs"],
        "maxObservedPhysicalPageBytes": max(s["residency"]["physicalPageBytes"] for s in samples),
        "outsideFirstZeroAfterSeconds": (samples[zero]["hostNs"] - samples[outside[0]]["hostNs"]) / 1e9,
        "k03FirstVisit": k03_first,
        "g01Visit": g01,
        "h01Visit": h01,
        "k03Return": k03_return,
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--run", type=Path, required=True)
    parser.add_argument("--scene", type=Path, required=True)
    parser.add_argument("--route", type=Path, required=True)
    parser.add_argument("--report", type=Path, required=True)
    args = parser.parse_args()
    result = check(args.run, args.scene, args.route)
    args.report.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(result))
