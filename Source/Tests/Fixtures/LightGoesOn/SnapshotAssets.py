"""Freeze runtime asset identities for visual evidence; scene hashes alone miss mesh edits."""
from pathlib import Path
import argparse,json,hashlib
p=argparse.ArgumentParser();p.add_argument('--project',type=Path,required=True);p.add_argument('--output',type=Path,required=True);a=p.parse_args()
root=a.project.resolve();files=[root/'ForestProject.json']
for directory in ['Assets','Scripts','Scenes','ProjectSettings']:
 files.extend(f for f in (root/directory).rglob('*')if f.is_file()and '__pycache__'not in f.parts)
rows=[]
for f in sorted(files):
 h=hashlib.sha256()
 with f.open('rb')as stream:
  for chunk in iter(lambda:stream.read(1024*1024),b''):h.update(chunk)
 rows.append(dict(path=f.relative_to(root).as_posix(),bytes=f.stat().st_size,sha256=h.hexdigest()))
value=dict(date='2026-12-03',type='RuntimeAuthoringAssetSnapshot',scope='Assets, Scripts, Scenes, ProjectSettings and ForestProject; no derived Library/Builds or DCC acceptance',
           files=rows,count=len(rows),bytes=sum(r['bytes']for r in rows))
a.output.parent.mkdir(parents=True,exist_ok=True);a.output.write_text(json.dumps(value,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
print(json.dumps({k:v for k,v in value.items()if k!='files'}))
