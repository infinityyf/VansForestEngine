"""Reuse the default no-driver official Editor two-cycle lifecycle check."""
from pathlib import Path
import importlib.util,sys,json
sys.dont_write_bytecode=True
F=Path(__file__).parent
spec=importlib.util.spec_from_file_location("street_default_lifecycle",F.parent/"StreetDetail/clean_lifecycle.py")
base=importlib.util.module_from_spec(spec);spec.loader.exec_module(base)
base.E=base.W/"EngineDoc/07_Evidence/Projects/LightGoesOnStreetAccumulation_20261207"
if __name__=="__main__":
 parent_lease=base.W/"EngineDoc/07_Evidence/Animation/LightGoesOnEnemyKimodoAttacks_20261207/coordination.json"
 if parent_lease.exists():assert json.loads(parent_lease.read_text('utf-8-sig')).get('nativeLease',{}).get('released')is True,'Enemy animation owner holds native window'
 base.main()
