"""损坏轿车材质修复的同项目只读原生观察；不放置角色或修改作者相机。"""
from pathlib import Path
import importlib.util
F=Path(__file__).resolve().parent
spec=importlib.util.spec_from_file_location('car_material_native_review',F.parent/'CrashReplacement/RunNative.py');module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
module.E=module.W/'EngineDoc/07_Evidence/AssetsBuild/LightGoesOnCrashedCarMaterialRepair_20261208'
if __name__=='__main__':module.main()
