"""测量结束后的自有 Editor 只读转储；严格核对 run_report/PID/路径/sha。

不 attach debugger，不显式暂停线程，不申请写内存或终止权限。
MiniDumpWriteDump 可能短暂采样线程状态，因此严禁在性能窗口执行。
"""
import argparse
import ctypes
from ctypes import wintypes as w
import datetime
import hashlib
import json
import msvcrt
from pathlib import Path
import struct
import time


EVIDENCE = Path("D:/WorkSpace/ForestEngine/EngineDoc/07_Evidence").resolve()
DUMP_FLAGS = 0x1820  # 普通栈 + unloaded modules + memory-region metadata + thread info；无 full memory。
INVALID_HANDLE = ctypes.c_void_p(-1).value


class ModuleEntry(ctypes.Structure):
    _fields_ = [("dwSize", w.DWORD), ("th32ModuleID", w.DWORD), ("th32ProcessID", w.DWORD),
                ("GlblcntUsage", w.DWORD), ("ProccntUsage", w.DWORD), ("modBaseAddr", ctypes.c_void_p),
                ("modBaseSize", w.DWORD), ("hModule", w.HMODULE), ("szModule", w.WCHAR * 256),
                ("szExePath", w.WCHAR * 260)]


class ThreadEntry(ctypes.Structure):
    _fields_ = [("dwSize", w.DWORD), ("cntUsage", w.DWORD), ("th32ThreadID", w.DWORD),
                ("th32OwnerProcessID", w.DWORD), ("tpBasePri", w.LONG),
                ("tpDeltaPri", w.LONG), ("dwFlags", w.DWORD)]


def digest(path):
    result = hashlib.sha256()
    with path.open("rb") as file:
        for block in iter(lambda: file.read(1024 * 1024), b""):
            result.update(block)
    return result.hexdigest()


def bind(library, name, restype, argtypes):
    function = getattr(library, name)
    function.restype, function.argtypes = restype, argtypes
    return function


def check(result):
    if not result:
        raise ctypes.WinError(ctypes.get_last_error())
    return result


def filetime(value):
    return ((value.dwHighDateTime << 32) | value.dwLowDateTime) / 10000000


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pid", type=int, required=True)
    parser.add_argument("--run-report", type=Path, required=True)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--count", type=int, default=2, choices=(1, 2))
    parser.add_argument("--interval", type=float, default=2)
    args = parser.parse_args()
    assert ctypes.sizeof(ctypes.c_void_p) == 8, "Use the existing x64 Python runtime"
    assert args.pid > 0 and 0 <= args.interval <= 10
    report_path = args.run_report.resolve(strict=True)
    assert report_path.is_relative_to(EVIDENCE), "Use the canonical evidence run_report.json"
    report = json.loads(report_path.read_text(encoding="utf-8"))
    assert any(row.get("pid") == args.pid for row in report["scenarios"]), "PID absent from this owned run report"
    expected_path = Path(report["editor"]).resolve(strict=True)
    assert expected_path.name.startswith("ForestEditor") and expected_path.suffix.lower() == ".exe"
    expected_sha = report["editor_sha256"].lower()
    assert digest(expected_path) == expected_sha, "Recorded executable bytes changed"
    output = (args.output or report_path.parent / "shutdown_diag").resolve()
    assert output == report_path.parent / "shutdown_diag", "Output must be this run's shutdown_diag directory"

    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    open_process = bind(kernel, "OpenProcess", w.HANDLE, [w.DWORD, w.BOOL, w.DWORD])
    close = bind(kernel, "CloseHandle", w.BOOL, [w.HANDLE])
    query_path = bind(kernel, "QueryFullProcessImageNameW", w.BOOL, [w.HANDLE, w.DWORD, w.LPWSTR, ctypes.POINTER(w.DWORD)])
    get_exit = bind(kernel, "GetExitCodeProcess", w.BOOL, [w.HANDLE, ctypes.POINTER(w.DWORD)])
    get_times = bind(kernel, "GetProcessTimes", w.BOOL, [w.HANDLE] + [ctypes.POINTER(w.FILETIME)] * 4)
    snapshot = bind(kernel, "CreateToolhelp32Snapshot", w.HANDLE, [w.DWORD, w.DWORD])
    first_module = bind(kernel, "Module32FirstW", w.BOOL, [w.HANDLE, ctypes.POINTER(ModuleEntry)])
    next_module = bind(kernel, "Module32NextW", w.BOOL, [w.HANDLE, ctypes.POINTER(ModuleEntry)])
    first_thread = bind(kernel, "Thread32First", w.BOOL, [w.HANDLE, ctypes.POINTER(ThreadEntry)])
    next_thread = bind(kernel, "Thread32Next", w.BOOL, [w.HANDLE, ctypes.POINTER(ThreadEntry)])
    open_thread = bind(kernel, "OpenThread", w.HANDLE, [w.DWORD, w.BOOL, w.DWORD])
    thread_times = bind(kernel, "GetThreadTimes", w.BOOL, [w.HANDLE] + [ctypes.POINTER(w.FILETIME)] * 4)

    process = check(open_process(0x410, False, args.pid))  # QUERY_INFORMATION | VM_READ only.
    metadata = {"pid": args.pid, "run_report": str(report_path), "expected_exe": str(expected_path),
                "expected_exe_sha256": expected_sha, "process_access": "0x410 QUERY_INFORMATION|VM_READ",
                "dump_flags": hex(DUMP_FLAGS), "full_process_memory_requested": False,
                "scope": "Post-measurement owned-process diagnostic; independent of performance acceptance",
                "captures": []}
    try:
        path_buffer = ctypes.create_unicode_buffer(32768)
        path_size = w.DWORD(len(path_buffer))
        check(query_path(process, 0, path_buffer, ctypes.byref(path_size)))
        assert Path(path_buffer.value).resolve(strict=True) == expected_path, "Live PID executable path differs"
        code = w.DWORD()
        check(get_exit(process, ctypes.byref(code)))
        assert code.value == 259, "Owned process already exited"
        times = [w.FILETIME() for _ in range(4)]
        check(get_times(process, *[ctypes.byref(value) for value in times]))
        created_unix = filetime(times[0]) - 11644473600
        report_created = getattr(report_path.stat(), "st_birthtime", report_path.stat().st_ctime)
        assert abs(created_unix - report_created) < 120, "PID creation time is not this run's launch (possible reuse)"
        metadata.update(actual_exe=path_buffer.value, actual_exe_sha256=digest(Path(path_buffer.value)),
                        created_unix_seconds=created_unix, report_created_unix_seconds=report_created)
        assert metadata["actual_exe_sha256"] == expected_sha

        modules = []
        module_snapshot = snapshot(0x18, args.pid)  # Native 64-bit plus any WOW64 modules.
        assert module_snapshot not in (None, INVALID_HANDLE), "Module snapshot failed"
        try:
            module = ModuleEntry(); module.dwSize = ctypes.sizeof(module)
            valid = first_module(module_snapshot, ctypes.byref(module))
            check(valid)
            while valid:
                modules.append({"name": module.szModule, "path": module.szExePath,
                                "base": hex(module.modBaseAddr or 0), "size_bytes": module.modBaseSize})
                valid = next_module(module_snapshot, ctypes.byref(module))
        finally:
            close(module_snapshot)
        metadata["modules"] = modules

        def read_thread_times():
            result = []
            thread_snapshot = snapshot(0x4, 0)
            assert thread_snapshot not in (None, INVALID_HANDLE)
            try:
                entry = ThreadEntry(); entry.dwSize = ctypes.sizeof(entry)
                valid = first_thread(thread_snapshot, ctypes.byref(entry))
                while valid:
                    if entry.th32OwnerProcessID == args.pid:
                        row = {"tid": entry.th32ThreadID, "base_priority": entry.tpBasePri}
                        thread = open_thread(0x40, False, entry.th32ThreadID)  # QUERY_INFORMATION only.
                        if thread:
                            try:
                                values = [w.FILETIME() for _ in range(4)]
                                if thread_times(thread, *[ctypes.byref(value) for value in values]):
                                    row.update(kernel_seconds=filetime(values[2]), user_seconds=filetime(values[3]))
                            finally:
                                close(thread)
                        result.append(row)
                    valid = next_thread(thread_snapshot, ctypes.byref(entry))
            finally:
                close(thread_snapshot)
            return result

        dbghelp_path = Path("C:/Program Files (x86)/Windows Kits/10/Debuggers/x64/dbghelp.dll")
        dbghelp = ctypes.WinDLL(str(dbghelp_path), use_last_error=True)
        write_dump = bind(dbghelp, "MiniDumpWriteDump", w.BOOL,
                          [w.HANDLE, w.DWORD, w.HANDLE, w.DWORD, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p])
        metadata["dbghelp"] = str(dbghelp_path)
        output.mkdir(parents=True, exist_ok=True)
        stamp = datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%dT%H%M%S%fZ")
        manifest = output / f"shutdown_{args.pid}_{stamp}.json"
        def save(): manifest.write_text(json.dumps(metadata, indent=2), encoding="utf-8")
        save()
        for index in range(args.count):
            check(get_exit(process, ctypes.byref(code)))
            assert code.value == 259, "Owned process exited before the requested snapshot"
            dump_path = output / f"shutdown_{args.pid}_{stamp}_{index}.dmp"
            item = {"path": str(dump_path), "utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
                    "thread_times_before": read_thread_times(), "complete": False}
            metadata["captures"].append(item); save()
            started = time.monotonic()
            with dump_path.open("xb") as file:
                check(write_dump(process, args.pid, msvcrt.get_osfhandle(file.fileno()), DUMP_FLAGS, None, None, None))
            item["elapsed_seconds"] = time.monotonic() - started
            item["thread_times_after"] = read_thread_times()
            with dump_path.open("rb") as file:
                header = file.read(32)
                signature, version, count, directory_rva, checksum, timestamp, flags = struct.unpack("<IIIIIIQ", header)
                assert signature == 0x504D444D, "Invalid minidump signature"
                # 当前 dbghelp 可自动补入 AVX/XState 寄存器上下文；它不包含完整进程内存。
                allowed_flags = DUMP_FLAGS | 0x200000
                assert flags & DUMP_FLAGS == DUMP_FLAGS and not flags & ~allowed_flags and not flags & 2, "Unexpected dump flag"
                file.seek(directory_rva)
                streams = [struct.unpack("<III", file.read(12)) for _ in range(count)]
                assert any(kind == 3 for kind, _, _ in streams), "Thread list stream absent"
                item.update(stream_types=[kind for kind, _, _ in streams], dump_flags=hex(flags))
            item.update(complete=True, size_bytes=dump_path.stat().st_size, sha256=digest(dump_path)); save()
            if index + 1 < args.count:
                time.sleep(args.interval)
        metadata["complete"] = True; save()
        print(json.dumps({"manifest": str(manifest), "pid": args.pid, "captures": len(metadata["captures"]), "complete": True}))
    finally:
        close(process)


if __name__ == "__main__":
    main()
