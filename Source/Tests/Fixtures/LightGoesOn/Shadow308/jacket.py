"""CPU-only D5 Deferred inputs. Optional --roi name:x0,y0,x1,y1 in normalized screen coordinates."""
from pathlib import Path
import argparse,json
import numpy as np
from PIL import Image,ImageDraw
def extract(source,out,boxes=None):
    p=source/'gbuffer.json'
    info=json.loads(p.read_text('utf8')) if p.exists() else json.loads((source/'report.json').read_text('utf8'))['surfaces']
    def load(k):
        m=info[k];dtype={'R16G16B16A16_FLOAT':'<f2','R32G32B32A32_FLOAT':'<f4'}[m['format']]
        return np.fromfile(source/(k+'.bin'),dtype=dtype).reshape(m['height'],m['width'],4).astype('f')
    g0,g1=load('gbufferInput0'),load('gbufferInput1')
    assert g0.shape==g1.shape
    h,w=g0.shape[:2];out.mkdir(parents=True,exist_ok=False)
    # Compare actual deformed surface gradients with the final shaded normal.
    # The difference includes smooth vertex interpolation, tangent normals and
    # quantization. Reject screen discontinuities, not a material isolation mask.
    pos=load('gbufferInput2')[:,:,:3].astype('f8')
    normal=load('normalInput')[:,:,:3].astype('f8')
    unit=lambda z:z/np.maximum(np.linalg.norm(z,axis=2,keepdims=True),1e-10)
    dx=np.roll(pos,-1,1)-np.roll(pos,1,1);dy=np.roll(pos,-1,0)-np.roll(pos,1,0)
    geo=unit(np.cross(dx,dy));geo*=np.where((geo*normal).sum(2)>0,1,-1)[:,:,None]
    valid=(np.linalg.norm(dx,axis=2)<.014)&(np.linalg.norm(dy,axis=2)<.014)&(np.linalg.norm(geo,axis=2)>.99)&(np.linalg.norm(normal,axis=2)>.95)
    valid[[0,-1],:]=False;valid[:,[0,-1]]=False
    angle=np.degrees(np.arccos(np.clip((geo*unit(normal)).sum(2),-1,1)))
    maps={'roughness':g0[:,:,3],'metallic':g1[:,:,0]}
    def byte(a):return np.rint(255*np.clip(np.nan_to_num(a),0,1)).astype('uint8')
    # Lift the dark albedo only in the orientation aid. Scalar exports are linear.
    preview=Image.fromarray(byte(np.maximum(g0[:,:,:3],0)**(1/3)))
    Image.fromarray(byte(np.where(valid[:,:,None],geo*.5+.5,0))).save(out/'geometry-normal.png')
    Image.fromarray(byte(normal*.5+.5)).save(out/'shaded-normal.png')
    Image.fromarray(byte(np.where(valid,angle/90,0))).save(out/'normal-gap-0-90.png')
    draw=ImageDraw.Draw(preview)
    stats=dict(scope='Deferred input 0.A and 1.R before deferred decal mixing. Fixed-camera screen samples only. Inspect roi.png and resample if the character moved. No per-material isolation.',width=w,height=h,regions={})
    for name,a in maps.items():Image.fromarray(byte(a)).save(out/(name+'.png'))
    if boxes is None:
        boxes={'back':(.300,.665,.372,.766),'shoulder':(.309,.565,.347,.606),'waist':(.301,.811,.369,.858)}
    for name,(x,y,u,v) in boxes.items():
        assert 0<=x<u<=1 and 0<=y<v<=1
        a,b,c,d=round(w*x),round(h*y),round(w*u),round(h*v)
        assert c>a and d>b
        draw.rectangle((a,b,c-1,d-1),outline='yellow',width=2);draw.text((a,b-16),name,fill='yellow')
        row=dict(boxExclusive=[a,b,c,d])
        sl=np.s_[b:d,a:c];ok=valid[sl]
        row['validGeometryFraction']=float(ok.mean())
        if ok.any():
            row['geometryToShadedDegreesP05_50_95']=np.percentile(angle[sl][ok],[5,50,95]).tolist()
            row['screenPixelWidthMmMedian']=float(np.median(np.linalg.norm(dx[sl][ok],axis=1))*500)
        for k,z in maps.items():
            values=z[b:d,a:c];values=values[np.isfinite(values)]
            row[k]=dict(finite=int(values.size),p05_50_95=np.percentile(values,[5,50,95]).tolist(),mean=float(values.mean()))
        stats['regions'][name]=row
    preview.save(out/'roi.png');(out/'jacket.json').write_text(json.dumps(stats,indent=2)+'\n','utf8')
if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('source',type=Path);p.add_argument('output',type=Path);p.add_argument('--roi',action='append')
    a=p.parse_args();boxes={r.split(':')[0]:list(map(float,r.split(':')[1].split(','))) for r in a.roi} if a.roi else None
    extract(a.source,a.output,boxes)
