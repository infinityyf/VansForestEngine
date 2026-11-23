"""Measure native Release Editor load/Play transitions without changing project files."""

import argparse
import datetime
import hashlib
import json
import os
from pathlib import Path
import subprocess
import threading
import time


def fingerprint(path):
    with path.open("rb") as stream:
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
    stat = path.stat()
    return {"path": str(path), "size": stat.st_size,
            "mtime_ns": stat.st_mtime_ns, "sha256": digest}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--editor", type=Path, required=True)
    parser.add_argument("--project", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--play-seconds", type=float, default=8)
    parser.add_argument("--preview-frames", type=int, default=0)
    parser.add_argument("--cycles", type=int, default=1)
    parser.add_argument("--timeout", type=float, default=900)
    parser.add_argument("--validation", action="store_true")
    parser.add_argument("--ui-action", default="")
    parser.add_argument("--capture-display", action="store_true",
                        help="Capture one native fixed profile window and display after normal 30s warmup")
    parser.add_argument("--expect-cache-hits", type=int, default=0)
    parser.add_argument("--preview-only", action="store_true")
    parser.add_argument("--preview-seconds", type=float, default=160)
    args = parser.parse_args()
    if (args.play_seconds <= 0 or args.cycles < 1 or args.preview_frames < 0
            or args.expect_cache_hits < 0 or args.preview_seconds <= 0):
        parser.error("Observation seconds/cycles must be positive; preview frames nonnegative")
    if args.preview_only and (args.cycles != 1 or args.preview_frames or args.ui_action):
        parser.error("Preview-only runs do not accept Play cycles, preview frame gates or UI actions")
    editor, project, output = (p.resolve() for p in
                               (args.editor, args.project, args.output))
    output.mkdir(parents=True, exist_ok=False)
    config = json.loads((project / "ForestProject.json").read_text(encoding="utf-8-sig"))
    guards = [editor, project / "ForestProject.json", project / config["defaultScene"],
              project / "ProjectSettings/RenderSettings.json",
              project / "Scripts/forest_lua_behaviors.lua"]
    guards = [p for p in guards if p.is_file()]
    manifest = {
        "started_at": datetime.datetime.now().astimezone().isoformat(),
        "scope": "Native Editor only; original project files; existing caches retained",
        "preview_frames": args.preview_frames, "cycles": args.cycles,
        "play_seconds": args.play_seconds, "validation": args.validation,
        "capture_display": args.capture_display,
        "expected_cache_hits": args.expect_cache_hits,
        "preview_only": args.preview_only,
        "before": [fingerprint(p) for p in guards],
    }
    env = {k: v for k, v in os.environ.items() if not k.startswith("FORESTENGINE_")}
    env.update(FORESTENGINE_AUTOPEN_PROJECT=str(project),
               FORESTENGINE_AUTOCLOSE_SECONDS=str(args.preview_seconds if args.preview_only else args.timeout + 30))
    if not args.preview_only:
        env.update(FORESTENGINE_AUTOPLAY_SECONDS=str(args.play_seconds),
                   FORESTENGINE_AUTOPLAY_PREVIEW_FRAMES=str(args.preview_frames),
                   FORESTENGINE_AUTOPLAY_CYCLES=str(args.cycles))
    if args.ui_action:
        env["FORESTENGINE_AUTOPLAY_UI_ACTION"] = args.ui_action
    if args.capture_display:
        env.update(FORESTENGINE_GPU_PROFILE_DUMP_DIR=str(output / "profile"),
                   FORESTENGINE_GPU_PROFILE_FIXED_WINDOW="1",
                   FORESTENGINE_GPU_PROFILE_MEASUREMENT_FRAMES="32",
                   FORESTENGINE_GPU_PROFILE_CAPTURE_DISPLAY="1",
                   FORESTENGINE_GPU_PROFILE_EXIT_AFTER_DUMP="0")
    if args.validation:
        env["VK_INSTANCE_LAYERS"] = "VK_LAYER_KHRONOS_validation"
        env.pop("VK_LOADER_LAYERS_DISABLE", None)
    else:
        env.pop("VK_INSTANCE_LAYERS", None)
        env["VK_LOADER_LAYERS_DISABLE"] = "VK_LAYER_KHRONOS_validation"
    manifest["overrides"] = {k: v for k, v in env.items()
                             if k.startswith(("FORESTENGINE_", "VK_"))}
    manifest_path = output / "run.json"

    def save():
        manifest_path.write_text(json.dumps(manifest, indent=2, ensure_ascii=False),
                                 encoding="utf-8")

    save()
    start = time.perf_counter_ns()
    process = subprocess.Popen([str(editor)], cwd=output, env=env,
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                               creationflags=subprocess.CREATE_NO_WINDOW)
    manifest["pid"] = process.pid
    save()
    print(json.dumps({"pid": process.pid, "output": str(output)}), flush=True)
    events, errors = [], []
    selected = ("[SceneLoadProfile]", "[GILayout]", "[EditorLoadProfile]",
                "[AssetObjectRepository] Published", "Project load completed",
                "Scene ready for rendering", "Automation triggering Play",
                "Automation Play confirmed", "Automation Play first completed Editor frame",
                "Automation dispatched Play UI action", "Automation Play observation completed",
                "[GILayoutCache]", "Play: reloading", "Stop: reloading",
                "[GILayoutCacheMemory]",
                "Loading deferred scene", "First GUI-owned present", "[ERROR]",
                "VUID-", "=== ForestEngine Exited")

    def consume(stream, name):
        with (output / (name + ".log")).open("w", encoding="utf-8", buffering=1) as raw:
            with (output / (name + "_timed.jsonl")).open(
                    "w", encoding="utf-8", buffering=1) as timed:
                for content in iter(stream.readline, b""):
                    line = content.decode("utf-8", errors="replace").rstrip("\r\n")
                    row = {"t_ms": (time.perf_counter_ns() - start) / 1e6, "line": line}
                    raw.write(line + "\n")
                    timed.write(json.dumps(row, ensure_ascii=False) + "\n")
                    if "[ERROR]" in line or "VUID-" in line:
                        errors.append(row)
                    if any(token in line for token in selected):
                        events.append(row)
                        print(f"{row['t_ms'] / 1000:.3f}s {line}", flush=True)

    threads = [threading.Thread(target=consume, args=(process.stdout, "stdout")),
               threading.Thread(target=consume, args=(process.stderr, "stderr"))]
    for thread in threads:
        thread.start()
    memory_stop = threading.Event()
    memory_samples = []

    def sample_memory():
        try:
            import ctypes
            from ctypes import wintypes

            class MemoryCounters(ctypes.Structure):
                _fields_ = [("cb", wintypes.DWORD), ("PageFaultCount", wintypes.DWORD)] + [
                    (name, ctypes.c_size_t) for name in
                    ("PeakWorkingSetSize", "WorkingSetSize", "QuotaPeakPagedPoolUsage",
                     "QuotaPagedPoolUsage", "QuotaPeakNonPagedPoolUsage",
                     "QuotaNonPagedPoolUsage", "PagefileUsage", "PeakPagefileUsage", "PrivateUsage")]

            query = ctypes.WinDLL("psapi", use_last_error=True).GetProcessMemoryInfo
            query.argtypes = [wintypes.HANDLE, ctypes.POINTER(MemoryCounters), wintypes.DWORD]
            query.restype = wintypes.BOOL
            with (output / "process_memory.jsonl").open("w", encoding="utf-8", buffering=1) as log:
                while not memory_stop.wait(1.0):
                    counters = MemoryCounters()
                    counters.cb = ctypes.sizeof(counters)
                    if query(wintypes.HANDLE(int(process._handle)), ctypes.byref(counters), counters.cb):
                        row = {"t_ms": (time.perf_counter_ns() - start) / 1e6,
                               "working_set_bytes": counters.WorkingSetSize,
                               "private_bytes": counters.PrivateUsage,
                               "peak_working_set_bytes": counters.PeakWorkingSetSize,
                               "peak_commit_bytes": counters.PeakPagefileUsage}
                        memory_samples.append(row)
                        log.write(json.dumps(row) + "\n")
        except Exception as error:
            manifest["memory_sampling_error"] = str(error)

    memory_thread = threading.Thread(target=sample_memory)
    memory_thread.start()
    try:
        process.wait(timeout=args.timeout)
    except subprocess.TimeoutExpired:
        manifest["timed_out"] = True
        # 只结束本 fixture 自己启动并持有句柄的进程。
        process.terminate()
        process.wait(timeout=30)
    memory_stop.set()
    memory_thread.join(timeout=10)
    for thread in threads:
        thread.join(timeout=20)
    manifest.update(exit_code=process.returncode,
                    wall_ms=(time.perf_counter_ns() - start) / 1e6,
                    after=[fingerprint(p) for p in guards], errors=errors, events=events)
    if memory_samples:
        manifest["memory_observation"] = {key: max(row[key] for row in memory_samples)
            for key in ("working_set_bytes", "private_bytes", "peak_working_set_bytes", "peak_commit_bytes")}
    manifest["guards_unchanged"] = all(a["sha256"] == b["sha256"]
                                        for a, b in zip(manifest["before"], manifest["after"]))
    manifest["play_confirmations"] = sum("Automation Play confirmed" in e["line"]
                                         for e in events)
    manifest["stop_requests"] = sum("Stop: reloading" in e["line"] for e in events)
    manifest["first_play_completions"] = sum("Automation Play first completed Editor frame" in e["line"]
                                              for e in events)
    manifest["ui_actions_dispatched"] = sum("Automation dispatched Play UI action" in e["line"]
                                             for e in events)
    manifest["cache_hits"] = sum("[GILayoutCache] cache=hit " in e["line"] for e in events)
    manifest["display_capture_saved"] = (output / "profile/final_display.png").is_file()
    manifest["sequence_complete"] = (manifest["play_confirmations"] == args.cycles
        and manifest["stop_requests"] == args.cycles - 1
        and (not args.ui_action or manifest["ui_actions_dispatched"] == args.cycles)
        and (args.preview_frames == 0 and args.cycles == 1
             or manifest["first_play_completions"] == args.cycles))
    if args.preview_only:
        manifest["sequence_complete"] = (manifest["play_confirmations"] == 0
            and any("Scene ready for rendering" in e["line"] for e in events)
            and any("First GUI-owned present" in e["line"] for e in events))
    manifest["accepted"] = (process.returncode == 0 and not errors
                             and manifest["guards_unchanged"]
                             and manifest["sequence_complete"]
                             and manifest["cache_hits"] >= args.expect_cache_hits
                             and (not args.capture_display or manifest["display_capture_saved"]))
    save()
    print(json.dumps({key: manifest[key] for key in
                      ("exit_code", "wall_ms", "guards_unchanged",
                       "play_confirmations", "accepted")}), flush=True)
    return 0 if manifest["accepted"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
