"""Review an existing capture and correlate real action receipts. Never drives the game."""
import argparse,hashlib,json,re,sys
from pathlib import Path
from PIL import Image,ImageDraw
def main():
    ap=argparse.ArgumentParser();ap.add_argument('run',type=Path);ap.add_argument('media',type=Path)
    ap.add_argument('times',nargs='*',type=float);args=ap.parse_args()
    sys.path.insert(0,str(args.media));import av
    d=args.run;run=json.loads((d/'run.json').read_bytes());log=(d/'stdout.log').read_text('utf8',errors='replace').splitlines()
    lines=lambda marker:[x.split(marker,1)[1].strip() for x in log if marker in x]
    frames=[dict(re.findall(r'(\w+)=([^ ]+)',x)) for x in lines('[EnemyNativeFrame]')]
    video=d/'native_window.mp4';v=av.open(str(video));seen=set();last=None;adjacent=0;n=0;gaps=[];prev=None
    times=sorted(args.times);i=0;sheet=Image.new('RGB',(960,190*((len(times)+2)//3))) if times else None
    for f in v.decode(video=0):
        thumb=f.reformat(width=160,height=90,format='gray');key=hashlib.blake2s(bytes(thumb.planes[0]),digest_size=12).digest()
        seen.add(key);adjacent+=int(last==key);last=key;n+=1
        if prev is not None:gaps.append(f.time-prev)
        prev=f.time
        if i<len(times) and f.time>=times[i]:
            w,h=f.width,f.height;x=i%3*320;y=i//3*190
            crop=f.to_image().crop((round(.146*w),round(.13*h),round(.77*w),round(.754*h)))
            sheet.paste(crop.resize((320,180)),(x,y));ImageDraw.Draw(sheet).text((x,y),f'{f.time:.2f}s',fill='yellow');i+=1
    v.close()
    if sheet:sheet.save(d/'review.jpg',quality=91)
    changes=[];old=None
    for f in frames:
        state=tuple(f.get(k) for k in ['phase','motion','sense','restricted','engaged','cancelReason'])
        if old!=state:changes.append({k:f.get(k) for k in ['t','phase','motion','sense','restricted','engaged','cancelReason','enemy','player','actionT','hand','safe']})
        old=state
    markers=['[PalmChoice]','[PalmImpact]','[PalmCancel]','[PalmSense]','[PalmPath]','[EnemyNavProbe]','[EnemyRoute]','[EnemyDisable]','[EnemyBrace]','[EnemyCrouch]','[EnemyMotion]','[EnemyNativeReceipt]','[EnemyNativeInput]','[EnemyNative]','[ERROR]']
    report=dict(scope='Original recording and sampled action receipts. Requires visual judgement.',editorClosed=run['editorClosed'],exit=run['exitCode'],recorder=run.get('recorderExit'),restored=run['configRestored'],videoSHA256=hashlib.sha256(video.read_bytes()).hexdigest(),decoded=n,distinctThumbnails=len(seen),adjacentEqual=adjacent,maxGapSeconds=max(gaps,default=0),duration=prev,receipts={k:lines(k) for k in markers},changes=changes)
    (d/'ai-review.json').write_text(json.dumps(report,ensure_ascii=False,indent=2),encoding='utf8')
    print(d.name,n,len(seen),prev,'errors',len(lines('[ERROR]')),lines('[EnemyNative]')[-1:])
if __name__=='__main__':main()
