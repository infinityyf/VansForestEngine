"""只解码必要关键帧及帧连续性摘要，不保留整段帧序列。"""
from pathlib import Path
import argparse,hashlib,json,re,subprocess
W=Path('D:/WorkSpace/ForestEngine');FF=W/'.scratch/WarehouseSequenceMedia/imageio_ffmpeg/binaries/ffmpeg-win-x86_64-v9.0.2.exe'
def main():
 ap=argparse.ArgumentParser();ap.add_argument('--run',required=True,type=Path);a=ap.parse_args();video=a.run/'native_window.mp4'
 q=subprocess.run([str(FF),'-hide_banner','-i',str(video),'-map','0:v:0','-f','framemd5','-'],capture_output=True,text=True)
 hashes=[x.split(',')[-1].strip()for x in q.stdout.splitlines()if x and not x.startswith('#')]
 assert q.returncode==0 and len(hashes)>30,q.stderr[-1000:]
 maxsame=run=1
 for before,after in zip(hashes,hashes[1:]):
  run=run+1 if before==after else 1;maxsame=max(maxsame,run)
 frames=[]
 for second in [1,5,9,13,17,22,27]:
  out=a.run/f'key_{second:02d}.png'
  r=subprocess.run([str(FF),'-hide_banner','-loglevel','error','-y','-ss',str(second),'-i',str(video),'-frames:v','1',str(out)],capture_output=True,text=True)
  if r.returncode==0 and out.exists():frames.append(out.name)
 result={'decodedFrames':len(hashes),'uniqueFrameHashes':len(set(hashes)),'maximumConsecutiveIdenticalFrames':maxsame,'videoSha256':hashlib.sha256(video.read_bytes()).hexdigest(),'keyframes':frames,'scope':'Capture continuity only. Requires visual/receipt review; not motion acceptance.'}
 (a.run/'capture-review.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8');print(json.dumps(result))
if __name__=='__main__':main()
