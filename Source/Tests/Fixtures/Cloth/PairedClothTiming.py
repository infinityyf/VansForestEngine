"""Run paired uninstrumented A/B timing on an immutable cloth corpus, keeping every result."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import random
import statistics
import subprocess

from CheckClothBaseline import compare_motion, read_run, require, statistics_ms
from PrepareClothInputs import read, save


def hash_file(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def fingerprint(exe):
    return {p.name: hash_file(p) for p in [exe, *sorted(exe.parent.glob("*.dll"))]}


def upper95(ratios):
    # 单位是同轮配对而非单帧；固定种子使复核不依赖运行顺序。
    rng = random.Random(20261228)
    samples = sorted(statistics.median(rng.choices(ratios, k=len(ratios))) for _ in range(10000))
    return samples[9499]


def summarize(runs):
    summary = {}
    for key in ("p50", "p95", "p99"):
        ratios = [m["candidate"][key] / m["reference"][key] for m in runs]
        summary[key] = dict(medianRatio=statistics.median(ratios), upper95=upper95(ratios),
                            referenceMs=statistics.median(r["reference"][key] for r in runs),
                            candidateMs=statistics.median(r["candidate"][key] for r in runs))
    return summary


def measure(exe, project, native, placement, directory):
    command = [exe, "--cloth-source-physics", project, native, placement, directory, "1200", "0"]
    with directory.with_suffix(".log").open("xb") as stream:
        subprocess.run(command, stdout=stream, stderr=subprocess.STDOUT, check=True)
    report = read_run(directory, 1200)
    require(not report.get("recordFrames"), "Trace collection must be off")
    return report


def main():
    parser = argparse.ArgumentParser()
    for key in ("reference", "candidate", "project", "imports", "inputs", "output"):
        parser.add_argument("--" + key, type=Path, required=True)
    parser.add_argument("--rounds", type=int, default=10)
    parser.add_argument("--candidate-project", type=Path)
    parser.add_argument("--calibrate", action="store_true")
    args = parser.parse_args()
    require(args.rounds >= 2 and args.rounds % 2 == 0, "Use an even number of pairs")
    directory = args.output
    directory.mkdir(parents=True, exist_ok=False)
    binaries = {"reference": args.reference.resolve(), "candidate": args.candidate.resolve()}
    fingerprints = {key: fingerprint(p) for key, p in binaries.items()}
    if not args.calibrate:
        require(hash_file(args.reference) != hash_file(args.candidate), "Identical binaries")
    projects = {"reference": args.project, "candidate": args.candidate_project or args.project}
    placement = args.inputs / "placement.json"
    source = read(args.inputs / "source-inputs.json")
    files = [placement] + [args.imports / (name+".json") for name in source["assets"]]
    for rel, expected in source["sha256"].items():
        require(hash_file(args.project / rel) == expected, f"Baseline input changed: {rel}")
        files.extend(root / rel for root in projects.values())
    prefab = "Assets/ClothesLine/ClothesLine.vprefab"
    controls = [read(root / prefab) for root in projects.values()]
    # 对照只排除已废弃的调参项。面密度、刚度、固定点、拓扑和风场等都要逐项相等。
    for control in controls:
        for e in control["entities"]:
            for comp in e["components"]:
                if comp["type"] != "Cloth":
                    continue
                data = comp["data"]
                require(comp["enabled"] and data["collision"]["selfCollisionDistance"] > 0, "Missing self-collision")
                simulation, collision = data["simulation"], data["collision"]
                if "convergenceFrequencyHz" in simulation:
                    require(simulation.pop("convergenceFrequencyHz") in (480, 960), "Changed convergence")
                    require(collision.pop("selfCollisionStiffness") == .8, "Changed self-collision stiffness")
    require(controls[0] == controls[1], "Changes outside the material settings in benchmark A")
    require(read(projects["reference"]/"ProjectSettings/PhysicsSettings.json")["simulation"] ==
            read(projects["candidate"]/"ProjectSettings/PhysicsSettings.json")["simulation"], "Clock changed")
    require(hash_file(projects["reference"]/"Scenes/DemoHall2.json") ==
            hash_file(projects["candidate"]/"Scenes/DemoHall2.json"), "Scene changed")
    for rel in source["sha256"]:
        if rel != prefab:
            require(hash_file(projects["reference"]/rel)==hash_file(projects["candidate"]/rel),
                    f"Project input changed: {rel}")
    digest = {str(p):hash_file(p) for p in files}
    save(directory,"inputs.json", dict(binaries=fingerprints, inputs=digest, cpu=os.environ.get("PROCESSOR_IDENTIFIER"),
                                       workers=os.cpu_count(), calibration=args.calibrate, rounds=args.rounds))
    pairs = []
    for index in range(args.rounds):
        order = list(binaries)
        if index % 2:
            order.reverse()
        measurements = dict(order=order, number=index)
        reports = {}
        for key in order:
            reports[key] = measure(binaries[key], projects[key], args.imports, placement, directory / f"{index:02}-{key}")
            measurements[key] = statistics_ms(reports[key])
            measurements.setdefault("warm", {})[key] = statistics_ms(
                dict(advanceMs=reports[key]["advanceMs"][120:]))
        motion = compare_motion(reports["reference"], reports["candidate"])
        measurements["maxMeanZChangeMm"] = max(v["maximumMm"] for v in motion.values())
        if args.calibrate:
            require(reports["reference"]["samples"] == reports["candidate"]["samples"],
                    "Reference drift in repeated replay")
        save(directory, f"motion-{index:02}.json", motion)
        pairs.append(measurements)
        save(directory,"pairs.json",pairs)
        print(index, order, measurements["reference"]["p95"], measurements["candidate"]["p95"], flush=True)
    require(all(hash_file(Path(p)) == value for p, value in digest.items()), "Input mutated during run")
    require(fingerprints == {k:fingerprint(p) for k,p in binaries.items()}, "Binary mutated during run")
    summary = summarize(pairs)
    eligible = not args.calibrate and args.rounds >= 10
    passed = eligible and summary["p95"]["upper95"] <= .5 and all(
        summary[key]["medianRatio"] <= 1 for key in ("p50","p99"))
    save(directory, "summary.json", dict(timing=summary, after120=summarize([p["warm"] for p in pairs]),
                                         eligible=eligible, primaryTimingPass=passed,
                                         scope="CPU wall clock only. Independent quality and platform checks required."))
    print(summary)
    if eligible and not passed:
        raise SystemExit("Primary CPU timing gate not met")


if __name__ == "__main__":
    main()
