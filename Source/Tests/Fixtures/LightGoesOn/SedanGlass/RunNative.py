"""玻璃及双面材质的只读原生观察；沿用现有窗口捕获入口。"""
from pathlib import Path
import importlib.util
F=Path(__file__).resolve().parent
spec=importlib.util.spec_from_file_location('crash_native',F.parent/'CrashReplacement/RunNative.py');module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
module.E=module.W/'EngineDoc/07_Evidence/AssetsBuild/LightGoesOnSedanGlassTwoSided_20261208'
module.main()
