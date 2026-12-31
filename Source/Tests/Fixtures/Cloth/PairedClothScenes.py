"""Compare full Vulkan cloth scenes. Keep per-frame evidence and alternate run order."""
import argparse
import os
from pathlib import Path
import subprocess

from PairedClothTiming import fingerprint, hash_file, statistics_ms, summarize
from CheckClothBaseline import require
from PrepareClothInputs import read, save


def migrated(scene):
    for entity in scene["entities"]:
        for component in entity["components"]:
            if component["type"] == "Cloth":
                data = component["data"]
                data["simulation"].pop("convergenceFrequencyHz")
                data["collision"].pop("selfCollisionStiffness")
    return scene


def measure(exe, root, name, destination, options):
    command = [exe, "--cloth-workload", root / "Project", root / (name + ".json"),
               destination, root / (name + "-options.json")]
    log = destination.with_suffix(".log")
    with log.open("xb") as stream:
        subprocess.run(command, stdout=stream, stderr=subprocess.STDOUT, check=True,
                       env=dict(os.environ, VK_INSTANCE_LAYERS="VK_LAYER_KHRONOS_validation"))
    require(b"Validation Error" not in log.read_bytes(), f"Validation error in {log}")
    report = read(destination / "workload.json")
    require(report["accepted"] and report["options"] == options, f"Rejected workload {destination}")
    require(len(report["surfaces"]) == options["actors"] * 2 + options["hanging"],
            "Unexpected surface count")
    require([t["frame"] for t in report["times"]] == list(range(options["frames"])),
            "Incomplete wall times")
    times = {key: statistics_ms(dict(advanceMs=[t[key] for t in report["times"]]))
             for key in ("frameMs", "beginMs", "submitWaitMs")}
    roots = sorted((s["frame"], s["id"], s["root"]) for s in report["samples"])
    return times, roots


def main():
    parser = argparse.ArgumentParser()
    for key in ("reference", "candidate", "reference-inputs", "candidate-inputs", "output"):
        parser.add_argument("--"+key, type=Path, required=True)
    parser.add_argument("--rounds", type=int, default=2)
    parser.add_argument("--cases", nargs="+", default=["Hero", "Crowd", "Mixed", "Stress"])
    args = parser.parse_args()
    require(args.rounds >= 2 and args.rounds % 2 == 0, "Use balanced pairs")
    binaries = dict(reference=args.reference.resolve(), candidate=args.candidate.resolve())
    roots = dict(reference=args.reference_inputs, candidate=args.candidate_inputs)
    options, files = {}, {}
    for name in args.cases:
        scenes, settings = [], []
        for root in roots.values():
            scene, settings_file = root / (name+".json"), root / (name+"-options.json")
            scenes.append(read(scene))
            settings.append(read(settings_file))
            for path in (scene, settings_file, root/"Project/ProjectSettings/PhysicsSettings.json"):
                files[str(path)] = hash_file(path)
        require(migrated(scenes[0]) == scenes[1], f"Different scenes in {name}")
        require(settings[0] == settings[1] and not settings[0].get("recordActorContacts"),
                "Mismatched settings or detail recording enabled")
        options[name] = settings[0]
    clocks = [read(root/"Project/ProjectSettings/PhysicsSettings.json")["simulation"] for root in roots.values()]
    require(clocks[0] == clocks[1], "Different clocks")
    hashes = {k: fingerprint(p) for k, p in binaries.items()}
    require(hash_file(args.reference) != hash_file(args.candidate), "Identical executables")
    args.output.mkdir(parents=True, exist_ok=False)
    save(args.output, "inputs.json", dict(binaries=hashes, files=files, rounds=args.rounds,
                                         cases=args.cases, validation=True))
    pairs = {name: [] for name in args.cases}
    result = {}
    for number in range(args.rounds):
        for name in args.cases:
            order = list(binaries)
            if number % 2:
                order.reverse()
            pair, motion = dict(order=order, number=number), {}
            for key in order:
                destination = args.output / f"{number:02}-{key}-{name}"
                pair[key], motion[key] = measure(binaries[key], roots[key], name, destination, options[name])
                print(number, name, key, pair[key]["frameMs"]["p95"], flush=True)
            require(motion["reference"] and motion["reference"] == motion["candidate"], "Root motion changed")
            pairs[name].append(pair)
            save(args.output, "pairs.json", pairs)
            result[name] = {metric: summarize([{key: p[key][metric] for key in order} for p in pairs[name]])
                            for metric in pair["reference"]}
            save(args.output, "progress.json", result)
    require(all(hash_file(Path(p)) == value for p, value in files.items()), "Inputs changed")
    require(hashes == {k: fingerprint(p) for k, p in binaries.items()}, "Binaries changed")
    passed = all(case["frameMs"]["p95"]["upper95"] <= 1.05 for case in result.values())
    save(args.output, "summary.json", dict(timing=result, frameTimingPass=passed,
                                         scope="Whole frame through queue wait. Excludes offline readback checks."))
    require(passed, "Scene timing needs investigation or additional pairs")


if __name__ == "__main__":
    main()
