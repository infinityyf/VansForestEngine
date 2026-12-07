"""正式作者项目的双Play/Stop验收；默认只预检，--execute启动兼容Editor。"""
import argparse,hashlib,json,os,re,subprocess,sys
from datetime import datetime,timezone,timedelta
from pathlib import Path
sys.dont_write_bytecode=True
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'Shadow308'))
from guard308 import require_idle,inventory
def read(p):return json.loads(p.read_text('utf-8-sig'))
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def save(p,d):p.write_text(json.dumps(d,ensure_ascii=False,indent=2)+'\n','utf8')
def main():
 a=argparse.ArgumentParser(description=__doc__)
 a.add_argument('--project',required=True,type=Path);a.add_argument('--manifest',required=True,type=Path);a.add_argument('--output',required=True,type=Path);a.add_argument('--execute',action='store_true')
 a.add_argument('--engine-root',required=True,type=Path);a.add_argument('--editor-sha',required=True)
 a=a.parse_args();project=a.project.resolve(strict=True);m=read(a.manifest);out=a.output.resolve()
 engine=a.engine_root.resolve(strict=True);editor=engine/'Release/ForestEditor.exe'
 expected={x['path']:x['sha256'] for x in m['files']};expected.update(m['protected']);expected.update(m.get('candidate',{}));expected['Scenes/LightGoesOn.json']=m['sceneSHA256']
 assert all(sha(project/k)==h for k,h in expected.items())
 assert sha(editor)==a.editor_sha
 assert m.get('editorSHA256',a.editor_sha)==a.editor_sha
 assert Path(m.get('engineRoot',str(engine))).resolve()==engine
 evidence=Path('D:/WorkSpace/ForestEngine/EngineDoc/07_Evidence').resolve()
 assert evidence in out.parents and not out.exists()
 print(json.dumps({'ready':True,'sceneSHA256':m['sceneSHA256'],'protectedFiles':len(expected),'execute':a.execute}))
 if not a.execute:return
 require_idle();out.mkdir(parents=True)
 options={'FORESTENGINE_AUTOPEN_PROJECT':str(project),'FORESTENGINE_AUTOPLAY_SECONDS':'3','FORESTENGINE_AUTOPLAY_PREVIEW_FRAMES':'120','FORESTENGINE_AUTOPLAY_CYCLES':'2','FORESTENGINE_AUTOCLOSE_SECONDS':'180','FORESTENGINE_EDITOR_PREVIEW_CAMERA_POSE':'26.716864 1.814972 -11.161741 -7.936721 -0.987650 0'}
 env={k:v for k,v in os.environ.items() if not k.startswith('FORESTENGINE_')};env.update(options);env['VK_LOADER_LAYERS_DISABLE']='VK_LAYER_KHRONOS_validation'
 (out/'runner.py.txt').write_bytes(Path(__file__).read_bytes())
 with (out/'stdout.log').open('wb') as stdout,(out/'stderr.log').open('wb') as stderr:
  require_idle()
  proc=subprocess.Popen([str(editor)],cwd=engine,env=env,stdin=subprocess.DEVNULL,stdout=stdout,stderr=stderr,creationflags=subprocess.CREATE_NO_WINDOW)
  save(out/'launch.json',{'pid':proc.pid,'options':options,'editorSHA256':sha(editor),'before':expected})
  try:code=proc.wait(220)
  except subprocess.TimeoutExpired:proc.terminate();proc.wait(20);raise
 log=(out/'stdout.log').read_text('utf-8-sig',errors='replace')
 plays=re.findall(r'.*Automation Play confirmed:.*',log);observed=re.findall(r'.*Automation Play observation completed.*',log);stops=re.findall(r'.*Automation Stop requested.*',log)
 errors=[x for x in log.splitlines() if '[ERROR]' in x];same=all(sha(project/k)==h for k,h in expected.items())
 report={'date':datetime.now(timezone(timedelta(hours=8))).date().isoformat(),'type':'Formal project lifecycle','engineRoot':str(engine),'editorSHA256':sha(editor),'sceneSHA256':m['sceneSHA256'],'protectedFiles':len(expected),'exitCode':code,'playConfirmed':plays,'playObserved':observed,'stopReopen':stops,'errors':errors,'sourceUnchanged':same,'normalShutdown':'Engine shutdown complete!' in log,'vmaZero':'allocations=0 allocBytes=0' in log,'scope':'Two real Play cycles with Stop/reload, three-second observations and exact published source preservation. No injected gameplay. Not full visual/performance/Cook acceptance.','afterProcesses':inventory()}
 report['passed']=code==0 and len(plays)==2 and len(observed)==2 and len(stops)==1 and not errors and same and report['normalShutdown'] and report['vmaZero']
 save(out/'lifecycle.json',report);print(json.dumps(report,ensure_ascii=False));assert report['passed']
if __name__=='__main__':main()
