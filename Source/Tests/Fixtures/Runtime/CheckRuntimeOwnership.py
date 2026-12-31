"""Windows GPU regression. Pass an isolated package root with the current Runtime DLL."""
import argparse
import ctypes as c
import filecmp
import os
import sys
from pathlib import Path
import subprocess
import tempfile
import time

parser = argparse.ArgumentParser()
parser.add_argument("package", type=Path)
parser.add_argument("--acceptance", action="store_true")
parser.add_argument("--cycles", type=int, default=0)
args = parser.parse_args()
root = args.package.resolve(strict=True)
binary = root / "Binaries/Windows"
if args.cycles < 0:
    parser.error("Expected non-negative resize cycles")
if args.cycles:
    host = Path(sys.executable).parent / "ForestRuntime.dll"
    if not host.is_file() or not filecmp.cmp(host, binary / host.name, shallow=False):
        parser.error("For scene plugins run Python beside a private copy of the matching Binaries/Windows files")
if args.acceptance:
    for key in tuple(os.environ):
        if key.startswith(("FORESTENGINE_", "VK_")):
            del os.environ[key]
    scratch = tempfile.TemporaryDirectory()
    home = Path(scratch.name)
    for key in ("LOCALAPPDATA", "APPDATA", "USERPROFILE", "TEMP", "TMP"):
        os.environ[key] = str(home)
    os.environ["PATH"] = str(Path(os.environ["SystemRoot"]) / "System32")
    launchers = list(root.glob("*.exe"))
    nested = binary / "ForestGameLauncher.exe"
    if nested.is_file():
        launchers.append(nested)
    if len(launchers) != 1:
        raise RuntimeError(f"Expected one packaged launcher, found {launchers}")
    launcher = launchers[0]
    with launcher.open("rb") as pe:
        pe.seek(60)
        pe.seek(int.from_bytes(pe.read(4), "little") + 92)
        subsystem = int.from_bytes(pe.read(2), "little")
    if (subsystem == 2 and launcher.parent != root) or (subsystem == 3 and launcher != nested):
        raise RuntimeError(f"Unexpected package layout for launcher subsystem {subsystem}")
    # Launch from outside the package. Driver helpers may inherit the working
    # directory past shutdown, so keep it separate from the disposable profile.
    work_dir = root.parent
    check = subprocess.run([launcher, "--no-window"], cwd=work_dir, capture_output=True, timeout=60)
    print((check.stdout + check.stderr).decode("utf8", errors="replace"), flush=True)
    expected = {2: (2, b"Automation disabled in Shipping"), 3: (0, b"packaged-project stage")}
    code, marker = expected[subsystem]
    if check.returncode != code or marker not in check.stdout + check.stderr:
        raise RuntimeError(check.returncode, check.stdout[-600:], check.stderr[-600:])
    print("Launcher subsystem", subsystem, marker.decode(), flush=True)
    user = c.windll.user32
    @c.WINFUNCTYPE(c.c_int, c.c_void_p, c.c_ssize_t)
    def find_window(hwnd, pid):
        global handle
        actual = c.c_ulong()
        candidate = c.c_void_p(hwnd)
        user.GetWindowThreadProcessId(candidate, c.byref(actual))
        if actual.value == pid and user.IsWindowVisible(candidate):
            name = c.create_unicode_buffer(64)
            user.GetClassNameW(candidate, name, 64)
            if name.value == "GLFW30":
                handle = candidate
                return 0
        return 1

    log = home / "launcher.log"
    with log.open("wb") as output, subprocess.Popen([launcher, "--width", "960", "--height", "540"],
            cwd=work_dir, stdout=output, stderr=subprocess.STDOUT) as process:
        try:
            deadline = time.monotonic() + 180
            handle = None
            while process.poll() is None and time.monotonic() < deadline:
                time.sleep(.25)
                if b"Submitted GPU frames not retired" not in log.read_bytes():
                    continue
                user.EnumWindows(find_window, process.pid)
                if handle:
                    break
            if not handle:
                raise RuntimeError("Launcher did not submit a frame in its own window")
            for command, minimized in ((0xF020, True), (0xF120, False)):
                if not user.PostMessageW(handle, 0x112, command, 0):
                    raise RuntimeError("Window command failed", command)
                while bool(user.IsIconic(handle)) != minimized:
                    if process.poll() is not None or time.monotonic() >= deadline:
                        raise RuntimeError("Window transition failed", command)
                    time.sleep(.05)
                print("Minimized", minimized, flush=True)
                time.sleep(2)
            if process.poll() is not None or not user.PostMessageW(handle, 16, 0, 0):
                raise RuntimeError("Window closed before WM_CLOSE")
            print("WM_CLOSE sent", process.pid, flush=True)
            process.wait(45)
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()
            text = log.read_text("utf8", errors="replace")
            print(text, flush=True)
    required = ("Runtime handoff reached render-loop stage.", "OnWindowResize: display=", "allocations=0 allocBytes=0")
    if process.returncode or not all(mark in text for mark in required):
        raise RuntimeError("Launcher startup or shutdown failed", process.returncode)
manifest = str(root / "Content/ForestPackage.json").encode("mbcs", "strict")
api = c.CDLL(str(binary / "ForestRuntime.dll"))


def bind(name, result, *args):
    function = getattr(api, "ForestRuntime_" + name)
    function.argtypes = args
    function.restype = result
    return function


if bind("GetAbiVersion", c.c_int)() != 2:
    raise RuntimeError("Expected Runtime ABI 2")
create = bind("Create", c.c_void_p)
destroy = bind("Destroy", None, c.c_void_p)
shutdown = bind("Shutdown", None, c.c_void_p)
load = bind("LoadPackage", c.c_int, c.c_void_p, c.c_char_p)
window = bind("CreateWindow", c.c_int, c.c_void_p, c.c_int, c.c_int, c.c_char_p)
error = bind("GetLastError", c.c_char_p, c.c_void_p)
owner = create()
try:
    if not owner or not load(owner, manifest):
        raise RuntimeError(error(owner))
    other = create()
    try:
        if not other or load(other, manifest) or not error(other):
            raise RuntimeError("Second handle was not rejected with a diagnostic")
        shutdown(other)
        shutdown(other)
    finally:
        destroy(other)
    # Window creation reads cooked shaders. Project-loaded status alone missed the bug.
    size = (960, 540) if args.cycles else (1024, 640)
    if not window(owner, *size, b"Runtime ownership"):
        raise RuntimeError(error(owner))
    if args.cycles:
        frame = [bind(name, c.c_int, c.c_void_p) for name in ("Tick", "RenderFrame")]
        graphics = bind("SetGraphics", c.c_int, c.c_void_p, c.c_char_p, c.c_char_p,
                        c.c_int, c.c_int, c.c_char_p, c.c_int, c.c_int)
        if not bind("LoadCurrentScene", c.c_int, c.c_void_p)(owner):
            raise RuntimeError(error(owner))

        def render(label):
            for _ in range(20):
                if not all(call(owner) for call in frame):
                    raise RuntimeError(error(owner))
            print("Frame sample", label, time.time(), flush=True)

        render("initial")
        for i in range(args.cycles):
            for label, width, height in (("large", 1280, 720), ("restore", 0, 0)):
                if not graphics(owner, None, None, width, height, None, -1, -1):
                    raise RuntimeError(error(owner))
                render(label + str(i))
        if graphics(owner, None, None, 1280, -1, None, -1, -1) or not error(owner):
            raise RuntimeError("Incomplete resolution accepted or missing diagnostic")
        render("final")
finally:
    destroy(owner)
    if args.acceptance:
        scratch.cleanup()
