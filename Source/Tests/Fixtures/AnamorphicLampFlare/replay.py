"""qrenderdoc --python: extract actual Bloom resources and running shader modules."""
from pathlib import Path
import hashlib,json,os,sys,traceback
import renderdoc as rd
out=Path(os.environ['STREAK_OUTPUT']);report=dict(passed=False,scope='Captured native GPU values; diagnostic replay, not timing');cap=controller=None;code=1
def digest(x):return hashlib.sha256(x).hexdigest()
def flatten(actions):
 for a in actions:
  yield a
  for b in flatten(a.children):yield b
try:
 cap=rd.OpenCaptureFile();assert cap.OpenFile(str(out/'frame.rdc'),'',None)==rd.ResultCode.Succeeded
 result,controller=cap.OpenCapture(rd.ReplayOptions(),None);assert result==rd.ResultCode.Succeeded,str(result)
 resources=controller.GetResources();names={str(r.resourceId):r.name for r in resources}
 (out/'resource_names.json').write_text(json.dumps(names,indent=2)+'\n','utf8')
 actions=list(flatten(controller.GetRootActions()));steps=[];shape=[];selected={}
 textures={str(t.resourceId):t for t in controller.GetTextures()}
 for a in actions:
  if not a.flags&rd.ActionFlags.Dispatch:continue
  controller.SetFrameEvent(a.eventId,False);pipeline=controller.GetPipelineState();reflection=pipeline.GetShaderReflection(rd.ShaderStage.Compute)
  if not reflection:continue
  read={x.name for x in reflection.readOnlyResources};write={x.name for x in reflection.readWriteResources}
  bound={}
  for definitions,bindings in ((reflection.readOnlyResources,pipeline.GetReadOnlyResources(rd.ShaderStage.Compute)),(reflection.readWriteResources,pipeline.GetReadWriteResources(rd.ShaderStage.Compute))):
   for b in bindings:
    if b.access.index<len(definitions):bound[definitions[b.access.index].name]=b.descriptor.resource
  if read=={'srcColor'} and write=={'dstColor'} and reflection.constantBlocks:
   selected['SceneColor']=bound['srcColor'];selected['Prefilter']=bound['dstColor']
  name='BloomStreak' if 'dstStreak' in write else 'BloomShape' if 'srcBloom' in read and 'dstBloom' in write else None
  if name:
   blob=bytes(reflection.rawBytes);(out/(name+'.spv')).write_bytes(blob)
   row=dict(event=a.eventId,moduleSha256=digest(blob),dispatch=list(a.dispatchDimension),pushConstants=bytes(controller.GetVulkanPipelineState().pushconsts).hex())
   (steps if name=='BloomStreak' else shape).append(row)
   if name=='BloomShape':selected.update(Base=bound['srcBloom'],Result=bound['dstBloom'],Streak_Final=bound['srcStreak'])
 assert steps and shape,'Current streak/shape dispatches not observed'
 controller.SetFrameEvent(shape[-1]['event'],True);imageRows={}
 for name,resource in selected.items():
  t=textures.get(str(resource))
  if not t:continue
  assert t.format.compCount==4 and t.format.compByteWidth==2 and t.format.compType==rd.CompType.Float
  data=bytes(controller.GetTextureData(resource,rd.Subresource()));assert len(data)==t.width*t.height*8
  filename=name+'.rgba16f'
  (out/filename).write_bytes(data);imageRows[name]=dict(file=filename,width=t.width,height=t.height,resource=str(resource),sha256=digest(data))
 assert {'Prefilter','Streak_Final','Base','Result','SceneColor'}.issubset(imageRows)
 report.update(passed=True,streakSteps=steps,shape=shape,images=imageRows);code=0
except Exception:report['exception']=traceback.format_exc()
finally:
 if controller:controller.Shutdown()
 if cap:cap.Shutdown()
 (out/'replay.json').write_text(json.dumps(report,indent=2)+'\n','utf8');os._exit(code)
