"""复用已有只读原生观察器；新的证据目标，不附加玩法输入。"""
from pathlib import Path
import importlib.util
F=Path(__file__).resolve().parent
spec=importlib.util.spec_from_file_location('crash_native',F.parent/'CrashReplacement/RunNative.py');module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
module.E=module.W/'EngineDoc/07_Evidence/AssetsBuild/LightGoesOnCrashedSedan50k_20261208'
module.main()
