"""Keep native camera review evidence; no frame synthesis or retiming."""
from pathlib import Path
import sys,json,hashlib,subprocess,argparse
from PIL import Image,ImageDraw
W=Path('D:/WorkSpace/ForestEngine');E=W/'EngineDoc/07_Evidence/Gameplay/LightGoesOnWarehouseImplementation_20261205/Cinematics'
sys.path.insert(0,str(W/'.scratch/WarehouseSequenceMedia'))
import av,numpy as np
ff=W/'.scratch/WarehouseSequenceMedia/imageio_ffmpeg/binaries/ffmpeg-win-x86_64-v9.0.2.exe'
parser=argparse.ArgumentParser();parser.add_argument('--source',type=Path,required=True);parser.add_argument('--start',type=float,default=4.433333333333333);args=parser.parse_args()
source=args.source.resolve(strict=True);source_hash=hashlib.sha256(source.read_bytes()).hexdigest()
rows=[]
for name,duration in [('WarehouseSequence_Entry_Previs.mp4',7.8),('WarehouseSequence_CameraPrevis.mp4',16.1)]:
 target=E/name
 subprocess.run([str(ff),'-hide_banner','-y','-ss',str(args.start),'-i',str(source),'-t',str(duration),'-vf','crop=1506:846:588:156','-c:v','libx264','-preset','medium','-crf','20','-pix_fmt','yuv420p','-movflags','+faststart',str(target)],check=True,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
 with av.open(str(target))as c:
  frames=list(c.decode(video=0));small=[np.array(f.to_image().resize((160,90)))for f in frames]
  diffs=[float(np.abs(a.astype(float)-b.astype(float)).mean())for a,b in zip(small,small[1:])]
  rows.append(dict(path=str(target),duration=float(c.duration/av.time_base),frames=len(frames),width=frames[0].width,height=frames[0].height,maxAdjacentMeanPixelDifference=max(diffs),sha256=hashlib.sha256(target.read_bytes()).hexdigest()))
stills=[];board=Image.new('RGB',(1600,3*480),(15,15,15));draw=ImageDraw.Draw(board)
for i,(shot,run,frame)in enumerate([('I1','Photos12',500),('I2','Photos12',850),('H1','Photos13',500),('E1','Photos13',800),('E2','Photos13',1100)]):
 p=E/run/f'gpu/gi-event-{frame}/display.png';im=Image.open(p);pixels=im.tobytes();original=hashlib.sha256(p.read_bytes()).hexdigest();im.save(p,compress_level=9);assert Image.open(p).tobytes()==pixels
 stills.append(dict(shot=shot,path=str(p),dimensions=im.size,originalSha256=original,sha256=hashlib.sha256(p.read_bytes()).hexdigest(),rgbaSHA256=hashlib.sha256(pixels).hexdigest()))
 thumb=im.convert('RGB');thumb.thumbnail((800,450));board.paste(thumb,((i%2)*800,(i//2)*480+24));draw.text(((i%2)*800+8,(i//2)*480+5),shot+(' - face readability OPEN'if shot=='I1'else' - static framing / existing actions'),fill=(230,230,230))
board.save(E/'five_shot_board.jpg',quality=92)
report=dict(date='2026-12-05',type='Native stage1 camera review evidence',state='PREVIS_FOR_REVIEW_NOT_FINAL_ACCEPTANCE',sourceWindowCapture=dict(path=str(source),sha256=source_hash,method='Windows Graphics Capture via ffmpeg gfxcapture, exact HWND from owned Editor PID; no UI inputs',sourceDimensions=[2560,1440]),crop=[588,156,1506,846],trimStartSeconds=4.433333333333333,retimed=False,generatedFrames=False,media=rows,stills=stills,limitations=['I1 face remains too dark; OPEN for joint lighting/pose refinement.','Static actor blocking and existing H/L/Q/F test inputs. No real player stop/contact or enemy collapse acceptance.','Timeline returns to existing gameplay resolved view, but physical player route, input handoff and follow velocity continuity need stage4 validation.','E2 shows current standing/lurking actor for framing, not the authored inversion collapse.'])
(E/'native_media_manifest.json').write_text(json.dumps(report,ensure_ascii=False,indent=2),'utf-8');print(json.dumps(rows,indent=2))
