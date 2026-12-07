"""Review actual consecutive decoded WGC contact frames, labelled with original PTS."""
from pathlib import Path
import sys
sys.path.insert(0,str(Path('.scratch/WarehouseSequenceMedia').resolve()))
import av
from PIL import Image,ImageDraw
p=Path(sys.argv[1]);lo=float(sys.argv[2]);hi=float(sys.argv[3]);frames=[]
with av.open(str(p/'native_window.mp4'))as c:
 for f in c.decode(video=0):
  if f.time<lo:continue
  if f.time>hi:break
  frames.append((f.time,f.to_image().crop((625,207,1730,1005)).resize((242,175))))
for k in range(0,len(frames),30):
 chunk=frames[k:k+30];out=Image.new('RGB',(1210,193*((len(chunk)+4)//5)));d=ImageDraw.Draw(out)
 for i,(t,im)in enumerate(chunk):
  x=i%5*242;y=i//5*193;out.paste(im,(x,y));d.text((x+4,y+175),f'{t:.3f}')
 out.save(p/f'review_temp_{k}.jpg',quality=89)
print(len(frames))
