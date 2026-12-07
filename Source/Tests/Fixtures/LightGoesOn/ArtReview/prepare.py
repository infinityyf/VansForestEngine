"""复制正式运行作者资源到独立C盘项目，不复制Library或制作源、不启动GPU。"""
import argparse,hashlib,json,os,shutil,stat,sys,uuid
from pathlib import Path
sys.dont_write_bytecode=True
W=Path('D:/WorkSpace/ForestEngine');M=W/'LightGoesOnSliceDemoProject'
def read(p):return json.loads(p.read_text('utf-8-sig'))
def sha(p):
 h=hashlib.sha256()
 with p.open('rb') as f:
  for b in iter(lambda:f.read(4194304),b''):h.update(b)
 return h.hexdigest()
def save(p,d):p.write_text(json.dumps(d,ensure_ascii=False,indent=2)+'\n','utf8')
def main():
 p=argparse.ArgumentParser(description=__doc__);p.add_argument('--manifest',type=Path,required=True);p.add_argument('--output',type=Path,required=True);a=p.parse_args()
 out=a.output.resolve();assert W/'EngineDoc/07_Evidence' in out.parents and not out.exists()
 temp=Path.home()/'AppData/Local/Temp';assert temp.drive=='C:' and '#!sandbox' not in str(temp) and '#!sandbox' not in os.environ.get('TEMP','')
 assert shutil.disk_usage(temp).free>32*1024**3
 m=read(a.manifest);expected={**m['protected'],**{x['path']:x['sha256'] for x in m['files']}};expected['Scenes/LightGoesOn.json']=m['sceneSHA256']
 assert all(sha(M/k)==h for k,h in expected.items())
 token=uuid.uuid4().hex;spool=temp/('ForestArtReview_'+token);project=spool/'Project'
 assert not spool.exists();project.mkdir(parents=True);out.mkdir(parents=True)
 owner={'id':token,'date':'2026-12-04','sourceProject':str(M),'project':str(project),'output':str(out),'baselineManifest':str(a.manifest.resolve()),'baselineManifestSHA256':sha(a.manifest),'sceneSHA256':m['sceneSHA256']}
 save(spool/'owner.json',owner);save(out/'owner.json',owner)
 entries=[]
 for root in ('Assets','Scripts','Scenes','ProjectSettings'):
  for src in sorted((M/root).rglob('*')):
   assert not src.is_symlink() and not src.is_junction() and not src.stat().st_file_attributes&stat.FILE_ATTRIBUTE_REPARSE_POINT,str(src)
   if src.is_file():entries.append(src)
 entries.extend([M/'ForestProject.json',M/'Tools/lighting_profiles.json']);copied={}
 for src in entries:
  rel=src.relative_to(M).as_posix();dst=project/rel;h=sha(src);dst.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(src,dst);assert sha(src)==sha(dst)==h
  copied[rel]=h
 config=read(project/'ForestProject.json');config['projectName']='LightGoesOn_ArtReview_Verification';save(project/'ForestProject.json',config);copied['ForestProject.json']=sha(project/'ForestProject.json')
 # 验证输入只进入隔离项目，保留原控制器与单一输入所有者。
 inputs=Path(__file__).resolve().parent/'Inputs'
 for src in sorted(inputs.glob('*.lua')):
  dst=project/'Scripts'/src.name;assert not dst.exists();shutil.copy2(src,dst);copied[dst.relative_to(project).as_posix()]=sha(dst)
 assert all(sha(M/k)==h for k,h in expected.items())
 save(out/'clone.json',{'date':'2026-12-04','passed':True,'sourceUnchanged':True,'files':copied,'scope':'Independent runtime author clone, project-relative cache on C; only verification project display name changed and exact historical QA inputs added. No Main or engine changes.'})
 print(json.dumps({'prepared':True,'project':str(project),'files':len(copied),'sourceUnchanged':True}))
if __name__=='__main__':main()
