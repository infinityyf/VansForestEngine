from pathlib import Path
import argparse,json,hashlib,subprocess,shutil
from PIL import Image
p=argparse.ArgumentParser();p.add_argument('--directory',type=Path,required=True);p.add_argument('--ffmpeg');args=p.parse_args()
root=args.directory.resolve();result=json.loads((root/'native_result.json').read_text('utf-8'))
manifest=[]
for f in root.rglob('*.ppm'):
    original=Image.open(f);pixels=original.tobytes();target=f.with_suffix('.png');original.save(target)
    assert Image.open(target).tobytes()==pixels
    manifest.append(dict(file=target.relative_to(root).as_posix(),rgbSHA256=hashlib.sha256(pixels).hexdigest(),sourceSHA256=hashlib.sha256(f.read_bytes()).hexdigest()))
    f.unlink()
lines=[];rows=result['rows']
for i,r in enumerate(rows):
    name=(root/'frames'/Path(r['image']).with_suffix('.png')).as_posix();lines.append("file '"+name.replace("'","'\\''")+"'")
    duration=(rows[i+1]['time']-r['time'])if i+1<len(rows)else 1/12;lines.append('duration %.6f'%max(.001,duration))
if rows:lines.append(lines[-2])
(root/'frames.ffconcat').write_text('\n'.join(lines)+'\n',encoding='utf-8')
if result['status']=='PASS':
    target=root/'LightGoesOn_U01_Native.mp4'
    if args.ffmpeg:
        subprocess.run([args.ffmpeg,'-hide_banner','-y','-f','concat','-safe','0','-i',str(root/'frames.ffconcat'),'-fps_mode','vfr','-c:v','libx264','-crf','19','-pix_fmt','yuv420p','-movflags','+faststart',str(target)],check=True)
    else:
        import av
        from fractions import Fraction
        with av.open(str(target),'w',options={'movflags':'+faststart'})as container:
            stream=container.add_stream('libx264',rate=24);stream.width,stream.height=Image.open(root/'frames'/Path(rows[0]['image']).with_suffix('.png')).size
            stream.pix_fmt='yuv420p';stream.time_base=Fraction(1,1000);stream.codec_context.time_base=Fraction(1,1000);stream.options={'crf':'19'}
            for r in rows:
                frame=av.VideoFrame.from_image(Image.open(root/'frames'/Path(r['image']).with_suffix('.png')).convert('RGB'))
                frame.pts=round((r['time']-rows[0]['time'])*1000);frame.time_base=Fraction(1,1000)
                for packet in stream.encode(frame):container.mux(packet)
            for packet in stream.encode():container.mux(packet)
        with av.open(str(target))as container:
            decoded=list(container.decode(video=0));assert len(decoded)==len(rows)
            video=dict(frames=len(decoded),width=decoded[0].width,height=decoded[0].height,durationSeconds=float(container.duration/av.time_base),sha256=hashlib.sha256(target.read_bytes()).hexdigest())
        (root/'video_verification.json').write_text(json.dumps(video,indent=2),encoding='utf-8')
(root/'media_manifest.json').write_text(json.dumps(dict(losslessPixelCheck=True,images=manifest,videoSource='native display readback; original sample timing retained; no generated or painted frames'),indent=2),encoding='utf-8')
print('MEDIA_READY',result['status'],len(manifest))
