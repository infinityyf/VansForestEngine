"""Same-project reversible full asset transaction and official Editor capture."""
from pathlib import Path
import sys,argparse,json,hashlib,copy,subprocess,os,time,re,uuid
W=Path('D:/WorkSpace/ForestEngine');P=W/'LightGoesOnSliceDemoProject';S=P/'SourceAssets/UserModelReplacement_20261207';E=W/'EngineDoc/07_Evidence/Animation/LightGoesOnUserModelReplacement_20261207';F=Path(__file__).parent
ROOT=W/'ForestEngine/.build/cmake-win/ForestEngine';EXE=ROOT/'Release/ForestEditor.exe';FF=W/'ForestEngine/.build/spline-ik-20261202/pydeps/imageio_ffmpeg/binaries/ffmpeg-win-x86_64-v9.0.2.exe'
sys.path.insert(0,str(S));from asset_io import read,save,sha
def ps(s):return subprocess.run(['powershell','-NoProfile','-Command',s],capture_output=True,text=True,creationflags=subprocess.CREATE_NO_WINDOW)
def driver():
 text=(F.parents[1]/'LightGoesOnWarehouse/Cinematics/native_route.lua').read_text('utf-8')
 lifecycle="""
 if self.switchCase=='lifecycle'then
  local path=self.gatePath..'.cycle';local f=io.open(path,'rb');local number=f and tonumber(f:read('*a'))or 0;if f then f:close()end
  number=number+1;f=assert(io.open(path,'wb'));f:write(tostring(number));f:close()
  self.switchCase=({'empty','cancel_guard','asset_story'})[number]or'asset_story';self:log('ASSET_CYCLE '..number..' case='..self.switchCase)
 end
"""
 text=text.replace('function D:on_start()\n','function D:on_start()\n'+lifecycle)
 insert="""
 if require('street_opening').phase=='Menu'then self.key='ENTER';return end
 self.assetObserved=self.assetObserved or{}
 if S.phase=='attack'then self.assetLastHand=S.attackHand;self.assetLastTime=S.attackTime
 elseif self.assetLastHand then
  if(self.assetLastTime or 0)>(self.assetLastHand=='r'and 2.55 or 3.12)-.10 then
   self.assetObserved[self.assetLastHand]=true;self:log('ASSET_ATTACK_COMPLETE '..self.assetLastHand)
  end
  self.assetLastHand=nil
 end
 if self.stage=='entry'and(self.assetWay or 1)<=5 then
  local goals={{19.1,1},{19.1,-5.2},{23.5,-5.2},{23.5,-10.6},{29.85,-10.65}}
  self.assetWay=self.assetWay or 1
  if control.can_control_character()then
   local g=goals[self.assetWay];local p=position(self.player)
   self:look({x=g[1],y=p.y+1,z=g[2]})
   if self:walk({x=g[1],z=g[2]},false,.35)then self.assetWay=self.assetWay+1;self:log('ASSET_WAYPOINT '..(self.assetWay-1))end
  end
  return
 end
"""
 text=text.replace("local flow=r.flow\n if flow.closed",'local flow=r.flow\n'+insert+'\n if flow.closed')
 text=text.replace("local window=self.switchCase=='cycles'", "local window=self.switchCase=='asset_story'or self.switchCase=='cycles'")
 text=text.replace("if(self.attackCount or 0)>=2 and S.phase=='attack'then","if self.switchCase~='asset_story'and(self.attackCount or 0)>=2 and S.phase=='attack'then")
 text=text.replace("if (flow.hintSeen or (self.switchCase~='ordinary'and self.switchCase~='cancel_wait'))and flow.state=='Combat'then", "if (self.switchCase~='asset_story'or(self.assetObserved.l and self.assetObserved.r))and(flow.hintSeen or(self.switchCase~='ordinary'and self.switchCase~='cancel_wait'))and flow.state=='Combat'then")
 text=text.replace("elseif self.switchCase=='attack_recovery'then\n    self.stage='residue_retry'", "elseif self.switchCase=='attack_recovery'or self.switchCase=='asset_story'then\n    self.stage='residue_retry'")
 (F/'full_driver.lua').write_text(text,'utf-8');return text
def main():
 ap=argparse.ArgumentParser();ap.add_argument('--run',required=True);ap.add_argument('--case',choices=['asset_story','empty','cancel_guard','cancel_press','lifecycle'],default='asset_story');ap.add_argument('--seconds',type=int,default=110);ap.add_argument('--execute',action='store_true');a=ap.parse_args();assert a.execute;cycles=3 if a.case=='lifecycle'else 1
 inventory=ps('Get-Process ForestEditor,ForestRuntime,ForestGameLauncher,ForestContractTests,blender -ErrorAction SilentlyContinue | Select-Object Id,ProcessName | ConvertTo-Json -Compress');assert not inventory.stdout.strip(),inventory.stdout
 for relative in ['Projects/LightGoesOnStreetAccumulation_20261207','Animation/LightGoesOnEnemyKimodoAttacks_20261207']:
  assert read(W/'EngineDoc/07_Evidence'/relative/'coordination.json')['nativeLease']['released']
 out=E/a.run;out.mkdir();gate=out/'capture.gate';abort=out/'abort.gate';temp=P/'Scripts/_UserModelsNative.lua';assert not temp.exists();cid=str(uuid.uuid5(uuid.NAMESPACE_URL,'LightGoesOn/UserModels/FullNative'))
 source=driver();scene=P/'Scenes/LightGoesOn.json';originalScene=scene.read_bytes();doc=json.loads(originalScene.decode('utf-8-sig'));delta=read(S/'scene_delta.json')['entities'];byid={e['id']:e for e in doc['entities']}
 for change in delta:assert byid.get(change['id'])==change['before'],'Owned scene entity drift '+change['id']
 for i,e in enumerate(doc['entities']):
  change=next((x for x in delta if x['id']==e['id']),None)
  if change:doc['entities'][i]=copy.deepcopy(change['after'])
 doc['entities']=[e for e in doc['entities']if e is not None]
 doc['entities'].extend(copy.deepcopy(c['after'])for c in delta if c['before']is None and c['after']is not None)
 host=next(e for e in doc['entities']if e['name']=='WarehouseSequence_Runtime');host['components'].append(dict(id=cid,type='Script',version=1,enabled=True,data=dict(path='Scripts/_UserModelsNative.lua',language='lua',entry='Driver',fields=dict(switchCase=a.case,gatePath=gate.as_posix(),abortPath=abort.as_posix()))))
 temporary=(json.dumps(doc,ensure_ascii=False,indent=2)+'\n').encode();manifest=read(S/'runtime_manifest.json');original={};candidate=S/'candidate/Runtime';config=sha(P/'ForestProject.json')
 report=dict(date='2026-12-07',type='full candidate native asset review',case=a.case,editor=str(EXE),editorSha256=sha(EXE),sceneBefore=hashlib.sha256(originalScene).hexdigest(),computerUse=False,osInput=False,actorPlacement=False,hitInjection=False,errors=[],startUnix=time.time());lease=read(E/'coordination.json');lease.update(state='FULL_NATIVE_VALIDATION',nativeLease=dict(released=False,run=a.run),gpuLease=dict(released=False,mode='owned official Editor capture'),blenderLease=dict(released=True));save(E/'coordination.json',lease)
 proc=rec=None;handles=[]
 try:
  for item in manifest:
   rel=item['path'];target=P/rel;assert (sha(target)if target.exists()else None)==item['beforeSha256'],'Asset drift '+rel;original[rel]=target.read_bytes()if target.exists()else None;target.parent.mkdir(parents=True,exist_ok=True);target.write_bytes((candidate/rel).read_bytes())
  scene.write_bytes(temporary);temp.write_text(source,'utf-8');env={k:v for k,v in os.environ.items()if not k.startswith('FORESTENGINE_')};env.update(FORESTENGINE_AUTOPEN_PROJECT=str(P),FORESTENGINE_AUTOPLAY_SECONDS=str(a.seconds),FORESTENGINE_AUTOPLAY_PREVIEW_FRAMES='4',FORESTENGINE_AUTOPLAY_CYCLES=str(cycles),FORESTENGINE_AUTOCLOSE_SECONDS='0')
  stdout=(out/'stdout.log').open('wb');stderr=(out/'stderr.log').open('wb');handles.extend([stdout,stderr]);proc=subprocess.Popen([str(EXE)],cwd=ROOT,env=env,stdout=stdout,stderr=stderr,creationflags=subprocess.CREATE_NO_WINDOW);report.update(editorPid=proc.pid,cycles=cycles);save(out/'run.json',report);print('EDITOR_PID',proc.pid,flush=True);deadline=time.monotonic()+a.seconds*cycles+180
  while proc.poll()is None:
   text=(out/'stdout.log').read_text('utf-8',errors='replace')+'\n'+(out/'stderr.log').read_text('utf-8',errors='replace')
   if not rec and '[WarehouseSequenceRoute] START'in text:
    hwnd=int(ps(f'(Get-Process -Id {proc.pid}).MainWindowHandle').stdout.strip());assert hwnd>0;rh=(out/'recorder.log').open('wb');ph=(out/'progress.log').open('wb');handles.extend([rh,ph]);rec=subprocess.Popen([str(FF),'-hide_banner','-y','-f','lavfi','-i',f'gfxcapture=hwnd={hwnd}:max_framerate=30:capture_cursor=0','-vf','hwdownload,format=bgra,scale=1280:-2','-t',str(a.seconds*cycles+20),'-c:v','libx264','-preset','veryfast','-crf','24','-pix_fmt','yuv420p','-progress','pipe:1','-stats_period','0.2',str(out/'native_window.mp4')],stdin=subprocess.PIPE,stdout=ph,stderr=rh,creationflags=subprocess.CREATE_NO_WINDOW);report['hwnd']=hwnd;print('RECORDING',flush=True)
   if rec and not gate.exists():
    frames=re.findall(r'^frame=(\d+)\s*$',(out/'progress.log').read_text('utf-8',errors='replace'),re.M)
    if frames and max(map(int,frames))>=3:gate.write_text('WGC frames ready\n','utf-8');print('CAPTURE_GATE',flush=True)
    if rec.poll()is not None:raise RuntimeError('WGC failed before capture gate')
   report['errors']=list(dict.fromkeys(line for line in text.splitlines()if re.search(r'\[(ERROR|FATAL)\]|VUID-|Validation Error|Faulted Scripts/|\[WarehouseSequenceRoute\] FAIL|\[Mimic\] failed',line,re.I)))
   if report['errors']and not abort.exists():abort.write_text('diagnostic failed, release fixture inputs','utf-8');print('NATIVE_ERROR',report['errors'][-1],flush=True)
   if report['errors']and not rec:raise RuntimeError('Candidate scene initialization failed; inspect preserved errors')
   completed=len(re.findall(r'\[WarehouseSequenceRoute\] (?:CONTROLLED_ROUTE_FINISHED|SPECIAL_FINISHED)',text));done=completed>=cycles;report['completedRoutes']=completed
   if done:report['routeFinished']=True
   if rec and rec.poll()is None and done:rec.stdin.write(b'q\n');rec.stdin.flush();report['recorderExit']=rec.wait(timeout=20);print('ROUTE_DONE',flush=True)
   if(out/'native_window.mp4').exists()and(out/'native_window.mp4').stat().st_size>48*1048576:raise RuntimeError('48MiB native capture budget exceeded')
   if time.monotonic()>deadline:raise RuntimeError('Owned Editor deadline')
   time.sleep(.1)
  report['exitCode']=proc.wait()
 finally:
  if rec and rec.poll()is None:
   rec.stdin.write(b'q\n');rec.stdin.flush();report['recorderExit']=rec.wait(timeout=20)
  elif rec:report['recorderExit']=rec.returncode
  if proc and proc.poll()is None:proc.terminate();proc.wait(timeout=20);report['forcedTermination']=True
  for h in handles:h.close()
  if scene.read_bytes()==temporary:scene.write_bytes(originalScene)
  else:
   current=read(scene)
   for e in current['entities']:e['components']=[c for c in e['components']if c['id']!=cid]
   for change in delta:
    e=next((e for e in current['entities']if e['id']==change['id']),None)
    if change['before']is None:
     if e==change['after']:current['entities'].remove(e)
     elif e is not None:raise RuntimeError('Concurrent new entity edit preserved '+change['id'])
    elif e is None:current['entities'].append(change['before'])
    elif e==change['after']:current['entities'][current['entities'].index(e)]=change['before']
    else:raise RuntimeError('Concurrent owned entity edit preserved '+change['id'])
   save(scene,current);report['unrelatedSceneChangesPreserved']=True
  for rel,before in original.items():
   target=P/rel;assert sha(target)==sha(candidate/rel),'Concurrent asset edit preserved '+rel
   if before is None:target.unlink()
   else:target.write_bytes(before)
  for file in [temp,temp.with_suffix('.lua.meta'),gate,abort]:
   if file.exists():file.unlink()
  report.update(editorClosed=proc is None or proc.poll()is not None,sceneRestored=sha(scene)==hashlib.sha256(originalScene).hexdigest(),configUnchanged=sha(P/'ForestProject.json')==config,assetsRestored=True,endUnix=time.time());save(out/'run.json',report);lease.update(state='FULL_NATIVE_REVIEW',nativeLease=dict(released=True),gpuLease=dict(released=True),lastRun=a.run);save(E/'coordination.json',lease)
 print(json.dumps(report,ensure_ascii=False),flush=True);assert report.get('routeFinished')and report.get('exitCode')==0 and not report['errors'],report
if __name__=='__main__':main()
