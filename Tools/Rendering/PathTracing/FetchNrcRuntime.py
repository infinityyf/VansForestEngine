"""Fetch the pinned optional NRC runtime; verify official LFS content before publishing."""
import argparse
import concurrent.futures
import hashlib
import json
from pathlib import Path
import urllib.request


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--engine-root", required=True, type=Path)
    parser.add_argument("--file", action="append", default=[], help="Fetch selected exact manifest entries")
    args = parser.parse_args()
    root = (args.engine_root / "External/NRC").resolve()
    manifest = json.loads((root / "ForestDependency.json").read_text(encoding="utf-8"))
    if args.file:
        if set(args.file) - {item["path"] for item in manifest["files"]}:
            raise ValueError("Unknown NRC manifest entry")
        manifest["files"] = [item for item in manifest["files"] if item["path"] in args.file]
    chunk_bytes = 64 * 1024
    pending = []
    for item in manifest["files"]:
        target = (root / item["path"]).resolve()
        if not target.is_relative_to(root):
            raise ValueError("NRC manifest target escapes dependency root")
        if target.is_file() and hashlib.sha256(target.read_bytes()).hexdigest() == item["sha256"]:
            print(json.dumps({"path": item["path"], "status": "verified"}), flush=True)
            continue
        target.parent.mkdir(parents=True, exist_ok=True)
        for begin in range(0, item["bytes"], chunk_bytes):
            pending.append((item, target, begin, min(item["bytes"], begin + chunk_bytes)))

    def fetch(part):
        item, target, begin, end = part
        temporary = target.with_name(target.name + "." + str(begin) + ".download")
        if temporary.is_file() and temporary.stat().st_size == end - begin:
            return item["path"]
        url = ("https://media.githubusercontent.com/media/NVIDIA-RTX/NRC/"
               + manifest["revision"] + "/" + item["path"])
        for attempt in range(3):
            try:
                request = urllib.request.Request(
                    url + "?forest-offset=" + str(begin) + "&size=" + str(end - begin) + "&attempt=" + str(attempt),
                    headers={"Range": "bytes=" + str(begin) + "-" + str(end - 1)})
                with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(request, timeout=25) as response:
                    if response.status != 206:
                        raise RuntimeError("NRC range request was not honored")
                    data = response.read()
                if len(data) != end - begin:
                    raise RuntimeError("NRC chunk length mismatch")
                temporary.write_bytes(data)
                return item["path"]
            except Exception:
                if attempt == 2:
                    raise

    failed = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=6) as executor:
        futures = [executor.submit(fetch, part) for part in pending]
        for index, future in enumerate(concurrent.futures.as_completed(futures), 1):
            try:
                future.result()
            except Exception as error:
                failed.append(str(error))
            if index % 16 == 0 or index == len(pending):
                print(json.dumps({"completedChunks": index, "totalChunks": len(pending),
                                  "failedChunks": len(failed)}), flush=True)
    if failed:
        raise RuntimeError("NRC download incomplete; rerun to resume verified-size chunks: " + failed[0])
    for item in manifest["files"]:
        target = root / item["path"]
        if target.is_file() and hashlib.sha256(target.read_bytes()).hexdigest() == item["sha256"]:
            continue
        chunks = [target.with_name(target.name + "." + str(begin) + ".download")
                  for begin in range(0, item["bytes"], chunk_bytes)]
        data = b"".join(path.read_bytes() for path in chunks)
        if len(data) != item["bytes"] or hashlib.sha256(data).hexdigest() != item["sha256"]:
            raise RuntimeError("NRC content verification failed: " + item["path"])
        target.write_bytes(data)
        for path in chunks:
            path.unlink()
        print(json.dumps({"path": item["path"], "bytes": len(data), "status": "downloaded_verified"}), flush=True)


if __name__ == "__main__":
    main()
