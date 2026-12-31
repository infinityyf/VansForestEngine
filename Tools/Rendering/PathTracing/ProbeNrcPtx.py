"""Test the pinned NRC NVRTC output against the Windows CUDA JIT.

Run on Windows after FetchNrcRuntime.py. The exit code reports the driver's
result for the actual compiler output. Control kernels are diagnostic only.
"""
import argparse
import ctypes as c
import hashlib
import json
from pathlib import Path


def check(result):
    if result:
        raise RuntimeError(f"CUDA/NVRTC call failed with code {result}")


def compile_ptx(rtc, arch):
    program = c.c_void_p()
    source = b'extern "C" __global__ void noop() {}'
    check(rtc.nvrtcCreateProgram(c.byref(program), source, b"noop.cu", 0, None, None))
    try:
        options = (c.c_char_p * 1)(b"--gpu-architecture=compute_" + arch)
        result = rtc.nvrtcCompileProgram(program, 1, options)
        if result:
            rtc.nvrtcGetErrorString.restype = c.c_char_p
            raise RuntimeError(f"NVRTC compile failed: {rtc.nvrtcGetErrorString(result).decode()}")
        size = c.c_size_t()
        check(rtc.nvrtcGetPTXSize(program, c.byref(size)))
        data = c.create_string_buffer(size.value)
        check(rtc.nvrtcGetPTX(program, data))
        return data.value
    finally:
        check(rtc.nvrtcDestroyProgram(c.byref(program)))


def load_ptx(cu, label, ptx):
    module = c.c_void_p()
    log = c.create_string_buffer(4096)
    # CU_JIT_ERROR_LOG_BUFFER and CU_JIT_ERROR_LOG_BUFFER_SIZE_BYTES
    keys = (c.c_int * 2)(5, 6)
    values = (c.c_void_p * 2)(c.addressof(log), len(log))
    result = cu.cuModuleLoadDataEx(c.byref(module), ptx, 2, keys, values)
    if not result:
        check(cu.cuModuleUnload(module))
    name = c.c_char_p()
    check(cu.cuGetErrorName(result, c.byref(name)))
    print(label, result, name.value.decode(), log.value.decode(errors="replace").strip())
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--device", type=int, default=0, help="CUDA device ordinal")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[3] / "External/NRC"
    manifest = json.loads((root / "ForestDependency.json").read_text(encoding="utf-8"))

    def pinned_dll(prefix):
        entries = [item for item in manifest["files"] if item["path"].startswith("Bin/x64/" + prefix)]
        if len(entries) != 1:
            parser.error(f"Expected one {prefix} DLL in the NRC manifest")
        item = entries[0]
        path = root / item["path"]
        if not path.is_file():
            parser.error(f"Missing {path}. Run FetchNrcRuntime.py --engine-root {root.parents[1]}")
        with path.open("rb") as dll:
            if hashlib.file_digest(dll, "sha256").hexdigest() != item["sha256"]:
                parser.error(f"Dependency mismatch: {path}")
        return path

    # NVRTC loads its builtins by name at compile time. Preload the verified
    # sibling explicitly so the probe works outside the SDK directory.
    _builtins = c.WinDLL(str(pinned_dll("nvrtc-builtins64_")))
    rtc = c.WinDLL(str(pinned_dll("nvrtc64_")))
    cu = c.WinDLL("nvcuda.dll", winmode=0x800)  # System32
    major, minor, driver, dev = (c.c_int() for _ in range(4))
    check(cu.cuInit(0))
    check(cu.cuDriverGetVersion(c.byref(driver)))
    check(rtc.nvrtcVersion(c.byref(major), c.byref(minor)))
    print("CUDA driver API", driver.value, "NVRTC", major.value, minor.value)
    check(cu.cuDeviceGet(c.byref(dev), args.device))
    name = c.create_string_buffer(256)
    check(cu.cuDeviceGetName(name, len(name), dev))
    check(cu.cuDeviceGetAttribute(c.byref(major), 75, dev))  # compute capability
    check(cu.cuDeviceGetAttribute(c.byref(minor), 76, dev))
    arch = f"{major.value}{minor.value}".encode()
    ptx = compile_ptx(rtc, arch)
    print(name.value.decode(), *[x.decode() for x in ptx.splitlines() if x.startswith(b".")][:3])
    ctx = c.c_void_p()
    check(cu.cuDevicePrimaryCtxRetain(c.byref(ctx), dev))
    try:
        check(cu.cuCtxSetCurrent(ctx))
        result = load_ptx(cu, "NVRTC", ptx)
        for version in (b"9.3", b"9.4"):
            control = (b".version " + version + b"\n.target sm_" + arch +
                       b"\n.address_size 64\n.visible .entry noop() {ret;}\n")
            load_ptx(cu, "control " + version.decode(), control)
        return result
    finally:
        check(cu.cuCtxSetCurrent(None))
        check(cu.cuDevicePrimaryCtxRelease_v2(dev))


if __name__ == "__main__":
    raise SystemExit(main())
