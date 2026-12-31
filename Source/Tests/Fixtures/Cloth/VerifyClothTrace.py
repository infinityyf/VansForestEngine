"""Cross-check the optional raw position stream against the per-frame report."""
import argparse
from array import array
import json
import math
from pathlib import Path
import sys

from CheckClothBaseline import require


def analyze(directory, control, adverse):
    trace = json.loads((directory/"cloth-source-physics.json").read_text(encoding="utf-8"))
    other = json.loads((control/"cloth-source-physics.json").read_text(encoding="utf-8"))
    require(trace["samples"] == other["samples"] and trace["surfaces"] == other["surfaces"],
            "Observation changed motion, or the control was not derived from the same inputs")
    require(trace["accepted"] is not adverse, "Unexpected control state")
    layout = trace["layout"]
    order = [m["name"] for m in layout]
    require(len(set(order)) == 45 and sum(m["particles"] for m in layout) == 14400, "Trace layout mismatch")
    require([w["frame"] for w in trace["weatherSamples"]] == trace["recordFrames"],
            "Incomplete wind history")
    require({w["direction"][2] > 0 for w in trace["weatherSamples"]} == {True, False},
            "Missing reversal")
    samples = {(v["frame"], v["name"]): v for v in trace["samples"]}
    peak_z_error = 0.0
    pink = []
    with (directory / "positions.f32").open("rb") as stream:
        for frame in trace["recordFrames"]:
            for row in layout:
                count, vertices = row["particles"], row["vertices"]
                values = array("f")
                values.fromfile(stream, 3 * (count + vertices))
                if sys.byteorder != "little":
                    values.byteswap()
                require(all(map(math.isfinite, values)), "Nonfinite position in trace")
                s = samples[frame, row["name"]]
                pins = set(row["pins"])
                z = sum(values[3*i+2] for i in range(count) if i not in pins)/(count-len(pins))
                peak_z_error = max(peak_z_error, abs(z-s["meanZ"]))
                if "PinkCloth" in row["name"]:
                    def vertex(i):
                        offset = 3*(count+i)
                        return values[offset:offset+3]
                    length = math.dist(vertex(1358), vertex(997))
                    pink.append(dict(frame=frame, instance=row["name"], length=length, proxy=s["stretch"]))
    expected_bytes = 12*sum(m["particles"]+m["vertices"] for m in layout)*len(trace["recordFrames"])
    require((directory/"positions.f32").stat().st_size == expected_bytes, "Incorrect trace byte count")
    require(peak_z_error < 1e-6, "Raw proxy motion does not reproduce reported Z")
    if adverse:
        failed = [s for s in trace["surfaces"] if not s["visualEdgeLimitsPassed"]]
        require(len(failed) == 5, "Expected five damaged panels")
        for surface in failed:
            edge = surface["worstRenderEdge"]
            peak = max((p for p in pink if p["instance"] == surface["name"]), key=lambda p: p["length"])
            require(set(edge["vertices"]) == {1358, 997} and peak["frame"] == edge["frame"]
                    and peak["length"] > edge["restLength"] * 5
                    and abs(peak["length"] - edge["displayLength"]) < 1e-6,
                    f"Missed torn edge: {surface['name']} {peak}")
    return dict(recordedFrames=len(trace["recordFrames"]), bytes=expected_bytes, adverse=adverse,
                maxMeanZDelta=peak_z_error, peak=max(pink, key=lambda p: p["length"]), pink=pink)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("directory", type=Path)
    parser.add_argument("control", type=Path)
    parser.add_argument("--adverse", action="store_true")
    args = parser.parse_args()
    report = analyze(args.directory, args.control, args.adverse)
    (args.directory/"trace-check.json").write_text(json.dumps(report, indent=2)+"\n", encoding="utf-8")
    print("Verified", report["recordedFrames"], "frames and", report["bytes"], "bytes", report["peak"])
