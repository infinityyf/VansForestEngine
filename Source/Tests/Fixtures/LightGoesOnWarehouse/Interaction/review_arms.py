"""Time-labelled crops of actual WGC frames. No synthesis or retiming."""
import sys,json
from pathlib import Path
from PIL import Image,ImageDraw
root=Path(sys.argv[1]);sys.path.insert(0,str(Path('.scratch/WarehouseSequenceMedia').resolve()))
import av
times=list(map(float,sys.argv[2:]));out=Image.new('RGB',(3*430,270*((len(times)+2)//3)));draw=ImageDraw.Draw(out)
with av.open(str(root/'native_window.mp4'))as c:
 i=0
 for frame in c.decode(video=0):
  if i==len(times):break
  if frame.time<times[i]:continue
  im=frame.to_image();im.thumbnail((430,248));x=i%3*430;y=i//3*270;out.paste(im,(x,y));draw.text((x+5,y+248),f'WGC {frame.time:.3f}s');i+=1
out.save(root/'arm_review.jpg',quality=91)
