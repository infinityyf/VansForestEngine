"""Temporary hash-checked same-project contact trial. Restore only owned bytes on exit."""
from pathlib import Path
import sys,zipfile
sys.dont_write_bytecode=True
from run_native import main,process_inventory
from prepare_native import load,sha,check_lease,json_bytes
project=Path(sys.argv[sys.argv.index('--project')+1]).resolve()
out=Path(sys.argv[sys.argv.index('--output')+1]).resolve()
folder=project/'SourceAssets/WarehouseInteraction_20261205/LeftContactCandidate'
manifest=folder/'trial.json';rows=load(manifest)['files']
check_lease(project);assert not process_inventory()
pairs=[]
for r in rows:
 p=project/r['path'];assert p.resolve().is_relative_to(project)and not r['path'].startswith('Scenes/')
 a=p.read_bytes();b=(folder/'Candidate'/r['path']).read_bytes()
 assert sha(a)==r['baseSHA256']and sha(b)==r['sha256'],p
 pairs.append((p,a,b))
backup=folder/'active_restore.zip';assert not backup.exists()
with zipfile.ZipFile(backup,'x',zipfile.ZIP_DEFLATED)as z:
 for p,a,b in pairs:z.writestr(p.relative_to(project).as_posix(),a)
try:
 check_lease(project)
 for p,a,b in pairs:assert p.read_bytes()==a;p.write_bytes(b)
 sys.argv.extend(['--resource-manifest',str(manifest)])
 main()
finally:
 assert not process_inventory(),'Native still open. Retain recovery archive.'
 for p,a,b in pairs:
  if p.read_bytes()==b:p.write_bytes(a)
 assert all(p.read_bytes()==a for p,a,b in pairs),'Shared file drift. Retain recovery archive.'
 if out.exists():(out/'trial_restore.json').write_bytes(json_bytes(dict(restored=True,files=rows)))
 backup.unlink()
