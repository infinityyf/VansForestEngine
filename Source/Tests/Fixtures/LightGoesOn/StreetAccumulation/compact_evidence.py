"""Retain final lossless viewports and full current tours; retire only own superseded duplicates."""
from pathlib import Path
import json,hashlib,subprocess
from PIL import Image,ImageDraw
E=Path('D:/WorkSpace/ForestEngine/EngineDoc/07_Evidence/Projects/LightGoesOnStreetAccumulation_20261207').resolve()
P=Path('D:/WorkSpace/ForestEngine/LightGoesOnSliceDemoProject');F=Path(__file__).parent
FF=Path('D:/WorkSpace/ForestEngine/ForestEngine/.build/spline-ik-20261202/pydeps/imageio_ffmpeg/binaries/ffmpeg-win-x86_64-v9.0.2.exe')
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def record(p):return {'path':p.relative_to(E).as_posix(),'sha256':sha(p),'bytes':p.stat().st_size}
def main():
 assert not(E/'cleanup.json').exists(),'One-time retirement; inspect an existing manifest before changing it'
 retired=[]
 def remove(p,why,replacement):
  assert p.resolve().is_relative_to(E)and p.is_file()
  retired.append(record(p)|{'reason':why,'retainedReplacement':replacement});p.unlink()
 for run in ('Density03','Density04','WorkyardInspection01','WorkyardInspection02'):
  r=E/run;j=json.loads((r/'run.json').read_text('utf-8-sig'));assert j['editorClosed']and j['sceneRestored']
  keep={'accum_workshop_wide','accum_workshop_wall_layers','accum_yard_work_objects','accum_warehouse_street_wall','accum_ordinary_street_depth','accum_east_fill_contact'}if run=='Density03'else None
  for raw in list(r.glob('*_lossless_window.png')):
   stem=raw.name.removesuffix('_lossless_window.png')
   rawKeep={'Density03':{'accum_workshop_wide'},'Density04':{'accum_ordinary_street_depth','accum_workshop_wall_layers'},'WorkyardInspection01':set(),'WorkyardInspection02':{'inspect_capillary_original_flashlight','inspect_crate_on_pallet_original_flashlight'}}[run]
   viewport=r/'Review'/(stem+'_viewport.png');assert viewport.exists()
   replacement=(r/'Review/superseded_contact_sheet.jpg').relative_to(E).as_posix()if keep is not None and stem not in keep else viewport.relative_to(E).as_posix()
   if stem not in rawKeep:remove(raw,'Duplicate whole-editor capture; final viewport/video or recorded superseded contact sheet retained',replacement)
  if keep is not None:
   paths=sorted((r/'Review').glob('*_viewport.png'));sheet=Image.new('RGB',(4*390,7*245),(24,24,24));draw=ImageDraw.Draw(sheet)
   for i,p in enumerate(paths):
    im=Image.open(p).convert('RGB');im.thumbnail((390,219));x=(i%4)*390;y=(i//4)*245;sheet.paste(im,(x,y));draw.text((x+4,y+221),p.stem[:49],fill=(230,230,230))
   contact=r/'Review/superseded_contact_sheet.jpg';sheet.save(contact,quality=85)
   for p in paths:
    if p.stem.removesuffix('_viewport')not in keep:remove(p,'Superseded stage; final Density04 full tour and lossless views plus key before/after stills retained',contact.relative_to(E).as_posix())
   video=r/'native_window.mp4';out=r/'superseded_paper_and_frontage_excerpt.mp4'
   subprocess.run([str(FF),'-hide_banner','-loglevel','error','-y','-ss','8','-i',str(video),'-t','18','-an','-c:v','libx264','-preset','veryfast','-crf','23','-pix_fmt','yuv420p','-stats_period','0.2',str(out)],check=True,timeout=40,creationflags=subprocess.CREATE_NO_WINDOW)
   assert out.stat().st_size>100000;remove(video,'Superseded paper/facade stage; keep excerpt, key stills, original logs/snapshots and complete final Density04',out.relative_to(E).as_posix())
 pyc=[]
 for root in (P/'SourceAssets/Refinement/StreetAccumulation20261207',F):
  for p in list(root.rglob('*.pyc')):
   assert p.resolve().is_relative_to(root.resolve())and p.parent.name=='__pycache__';pyc.append({'path':str(p),'bytes':p.stat().st_size});p.unlink()
  for p in sorted(root.rglob('__pycache__'),reverse=True):
   assert p.resolve().is_relative_to(root.resolve())
   if not any(p.iterdir()):p.rmdir()
 assert not(P/'Scripts/_StreetDetailNative.lua').exists()
 j={'date':'2026-12-07','type':'bounded_own_evidence_retirement','status':'COMPLETE','retiredFiles':retired,'retiredLogicalBytes':sum(r['bytes']for r in retired),'removedPythonBytecode':pyc,'allLogsJSONAndExecutedFixtureSnapshotsRetained':True,'finalLosslessViewportsRetained':True,'currentFullStreetAndInspectionAndBorrowVideosRetained':True,'original1363EntitiesOrPriorEvidenceDirectoriesTouched':False,'temporaryProjectDriverAndMetaAbsent':True,'temporaryGatesAbsent':not any(E.rglob('capture.gate')),'noRuntimeAssetDeleted':True}
 (E/'cleanup.json').write_text(json.dumps(j,ensure_ascii=False,indent=2)+'\n','utf-8');print(json.dumps({'retiredFiles':len(retired),'freedLogicalBytes':j['retiredLogicalBytes']}))
if __name__=='__main__':main()
