"""复用现有只读原生观察器；本专项仅核对链网正反面和院内带子移除。"""
from pathlib import Path
import importlib.util
F=Path(__file__).resolve().parent
spec=importlib.util.spec_from_file_location('crash_native_review',F.parent/'CrashReplacement/RunNative.py')
module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
module.E=module.W/'EngineDoc/07_Evidence/AssetsBuild/LightGoesOnCrashNetGrid_20261208'
if __name__=='__main__':module.main()
