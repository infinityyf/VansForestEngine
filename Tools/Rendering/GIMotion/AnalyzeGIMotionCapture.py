"""Analyze native GI motion captures; requires numpy and Pillow.

Usage: python AnalyzeGIMotionCapture.py <fresh-capture-directory>
Validates surface history independently from GPU-reported cache state. Display
previews encode the linear final-display readback as sRGB; GI measurements remain
in linear irradiance. A capture-complete marker alone is not a quality result.
"""
import argparse
import json
import pathlib
import numpy as np
from PIL import Image

def image(path, meta, name):
    m = meta['images'][name]
    return np.fromfile(path / (name+'.bin'), dtype=m['dtype']).reshape(m['height'], m['width'], m['components']).astype(np.float32)

def norm(v):
    return v / np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1e-20)

def sample_grid(path, meta, field):
    """返回该输出实际测量的全分辨率代表像素，不把低分辨率 Raw 放大成新证据。"""
    full = meta['images']['position']
    source = meta['images'][field]
    extent = np.array([full['width'], full['height']], np.int32)
    size = np.array([source['width'], source['height']], np.int32)
    step = (extent + size - 1) // size
    if field != 'raw' and np.any(step != 1):
        raise ValueError(f'Unexpected reduced-resolution field: {field}')
    params = np.fromfile(path/'historyParameters.bin', np.float32).reshape(-1, 4)
    phase = int(params[3, 3]) - 4 if params[3, 3] >= 4 else 0
    offset = (step - 1) * [phase & 1, (phase >> 1) & 1]
    yy, xx = np.indices((size[1], size[0]))
    px = np.minimum(xx * step[0] + offset[0], extent[0] - 1)
    py = np.minimum(yy * step[1] + offset[1], extent[1] - 1)
    return py, px, step, offset

def analyze(path, *, previews=True, receiver_budget=None):
    m = json.loads((path/'capture.json').read_text(encoding='utf-8'))
    s, old = image(path,m,'surface'), image(path,m,'previousSurface')
    p, normal = image(path,m,'position'), norm(image(path,m,'normal')[...,:3])
    temporal, prev = image(path,m,'temporal'), image(path,m,'previousTemporal')
    motion = image(path,m,'motion')
    height,width = s.shape[:2]
    params = np.fromfile(path/'historyParameters.bin',np.float32).reshape(-1,4)
    cam = np.fromfile(path/'camera.bin',np.float32)
    lastvp = cam[352//4:416//4].reshape(4,4).T
    def derivative(neg, pos):
        a,b = p[...,:3]-neg[...,:3],pos[...,:3]-p[...,:3]
        la,lb = np.sum(a*a,axis=-1),np.sum(b*b,axis=-1)
        va,vb = (neg[...,3]>0)&(la>1e-20),(pos[...,3]>0)&(lb>1e-20)
        return np.where((va&(~vb|(la<lb)))[...,None],a,np.where(vb[...,None],b,0))
    pad=np.pad(p,((1,1),(1,1),(0,0)),mode='edge')
    dx,dy=derivative(pad[1:-1,:-2],pad[1:-1,2:]),derivative(pad[:-2,1:-1],pad[2:,1:-1])
    cr=np.cross(norm(dx),norm(dy)); area=np.sum(cr*cr,axis=-1)
    gn=norm(cr); gn*=np.where(np.sum(gn*normal,axis=-1)<0,-1,1)[...,None]
    gn=np.where((area>1e-6)[...,None],gn,normal)
    footprint=np.maximum(np.linalg.norm(dx,axis=-1),np.linalg.norm(dy,axis=-1))
    tolerance=np.maximum(.005+p[...,3]*.002,np.max(np.abs(p[...,:3]),axis=-1)*2e-6)
    yy,xx=np.indices((height,width),dtype=np.float32)
    hx=((xx+.5)/width-motion[...,0]+params[1,1])*width-.5
    hy=((yy+.5)/height-motion[...,1]+params[1,2])*height-.5
    bx,by=np.floor(hx).astype(np.int32),np.floor(hy).astype(np.int32)
    fx,fy=hx-bx,hy-by
    clipw=np.sum(p[...,:3]*lastvp[3,:3],axis=-1)+lastvp[3,3]
    inview=(hx>=-.5)&(hx<width-.5)&(hy>=-.5)&(hy<height-.5)&(clipw>0)&(params[1,0]>=.5)
    total=np.zeros((height,width),np.float32); age=np.zeros_like(total); color=np.zeros_like(s[...,:3])
    mat=s[...,3].astype(np.uint32)>>16
    for oy in range(2):
        for ox in range(2):
            tx,ty=bx+ox,by+oy; inside=(tx>=0)&(tx<width)&(ty>=0)&(ty<height)&inview
            tx,ty=np.clip(tx,0,width-1),np.clip(ty,0,height-1)
            h=old[ty,tx]; bits=h[...,3].astype(np.uint32)
            ex=(bits&255).astype(np.float32)/255*2-1; ez=((bits>>8)&255).astype(np.float32)/255*2-1
            ny=1-np.abs(ex)-np.abs(ez)
            nx=np.where(ny<0,(1-np.abs(ez))*np.where(ex>=0,1,-1),ex)
            nz=np.where(ny<0,(1-np.abs(ex))*np.where(ez>=0,1,-1),ez)
            hn=norm(np.stack((nx,ny,nz),axis=-1)); delta=h[...,:3]-p[...,:3]
            match=inside&(h[...,3]>=65536)&((bits>>16)==mat)&(np.sum(hn*normal,axis=-1)>=.82)
            match&=(np.abs(np.sum(delta*gn,axis=-1))<tolerance)&(np.linalg.norm(delta,axis=-1)<np.maximum(footprint*2.5,tolerance*4))
            weight=(fx if ox else 1-fx)*(fy if oy else 1-fy)*match
            total+=weight; age+=np.rint(np.clip(prev[ty,tx,3]*255,0,255))*weight
            color+=prev[ty,tx,:3]*weight[...,None]
    visible=s[...,3]>=65536; valid=(total>.2)&visible
    disoccluded=visible&~valid
    expected=np.where(valid,np.minimum(age/np.maximum(total,1e-20)+1,255),1)
    mature=valid&(age/np.maximum(total,1e-20)>=8)&(hx>=1)&(hx<width-2)&(hy>=1)&(hy<height-2)
    actual=temporal[...,3]*255
    luma=temporal[...,:3]@np.array([.2126,.7152,.0722],np.float32)
    old_luma=(color/np.maximum(total[...,None],1e-20))@np.array([.2126,.7152,.0722],np.float32)
    raw=image(path,m,'raw'); signal=raw[...,3]<0
    response=np.where(signal,((np.rint(-raw[...,3]).astype(np.int32)-1)//64)/15,0)
    raw_y,raw_x,_,_=sample_grid(path,m,'raw')
    raw_visible=visible[raw_y,raw_x]
    def stat(mask):
        count=int(mask.sum())
        return dict(pixels=count,reset=int((mask&(actual<1.5)).sum()),black=int((mask&(luma<1e-5)).sum()),
                    ageMedian=float(np.median(actual[mask])) if count else 0,
                    lumaPercentiles=np.percentile(luma[mask],[1,10,50,90,99]).tolist() if count else [])
    out=dict(frame=m['frame'],position=m['position'],rotation=m['rotation'],visible=stat(visible),stable=stat(valid),matureStable=stat(mature),disoccluded=stat(disoccluded),
        ageMismatch=int((visible&(np.abs(actual-expected)>.6)).sum()),
        stableNewBlack=int((valid&(old_luma>.01)&(luma<1e-5)).sum()),
        stableLargeDrop=int((valid&(old_luma>.01)&(luma<old_luma*.5)&(old_luma-luma>.01)).sum()),
        stableLargeRise=int((valid&(luma>old_luma*1.5)&(luma-old_luma>.01)).sum()),
        stableLumaDeltaPercentiles=np.percentile(np.abs(luma[valid]-old_luma[valid]),[50,90,99]).tolist(),
        responsePixels=int((signal&raw_visible).sum()),strongResponsePixels=int((raw_visible&(response>.5)).sum()),
        responseExtent=[raw.shape[1],raw.shape[0]],
        historyParams=params.tolist(),finite=bool(np.isfinite(temporal).all()))
    # CPU 的除法/乘加与 GPU 的 reciprocal/FMA 在 0.2 门限附近可能差几个 ULP。
    # 保留原始重置数；只对远离该浮点边界的成熟表面作严格零重置断言。
    support_roundoff = 8.0 * np.finfo(np.float32).eps * max(width, height)
    reset = mature & (actual < 1.5)
    out['historySupportRoundoff'] = float(support_roundoff)
    out['matureInteriorReset'] = int((reset & (total > .2 + support_roundoff)).sum())
    out['matureResetExamples'] = [dict(x=int(x), y=int(y), weight=float(total[y,x]),
        actual=float(actual[y,x]), expected=float(expected[y,x])) for y,x in np.argwhere(reset)[:32]]
    mismatch=np.argwhere(visible&(np.abs(actual-expected)>.6))
    out['ageMismatchExamples']=[dict(x=int(x),y=int(y),weight=float(total[y,x]),actual=float(actual[y,x]),expected=float(expected[y,x])) for y,x in mismatch[:8]]
    if (path/'receiver.bin').exists():
        r=np.fromfile(path/'receiver.bin',np.uint32)[4:].reshape(-1,28)
        active=r[:,3].view(np.float32)>=65536
        count=np.sum(r[:,8:24]!=0xffffffff,axis=1)
        full=(1<<count.astype(np.uint32))-1
        known=r[:,6]; before=r[:,27]&65535
        counters=np.fromfile(path/'receiverCounters.bin',np.uint32)
        ray_budget,fair_rays=receiver_budget if receiver_budget is not None else (m['receiverRayBudget'],m['receiverFairRays'])
        assert 0 < fair_rays < ray_budget, 'Invalid receiver budget'
        urgent_rays=ray_budget-fair_rays
        out['receiver']=dict(active=int(active.sum()),complete=int((active&(known==full)).sum()),
            zeroEvidence=int((active&(known==0)).sum()),beforeZero=int((active&(before==0)).sum()),
            allBlocked=int((active&(known==full)&(r[:,7]==0)).sum()),
            rayBudget=ray_budget,fairRays=fair_rays,
            counters=counters.tolist(),tracedRays=int(counters[1])+min(int(counters[3]),urgent_rays-min(int(counters[0]),urgent_rays)))
        # 接收点与屏幕缓存使用同一 4x4 代表像素。单列持续可见与水平平面，
        # 防止“历史年龄未重置”掩盖遮挡证据丢失。计数不等同于最终可见漏光。
        cy,cx=np.indices(((height+3)//4,(width+3)//4))
        py,px=np.minimum(cy*4+2,height-1),np.minimum(cx*4+2,width-1)
        stable_anchors=valid[py,px].reshape(-1)&active
        planar_anchors=stable_anchors&(gn[py,px,1].reshape(-1)>.98)
        for key,mask in [('stableReceivers',stable_anchors),('stableHorizontalReceivers',planar_anchors)]:
            out[key]=dict(active=int(mask.sum()),beforeZero=int((mask&(before==0)).sum()),
                zeroEvidence=int((mask&(known==0)).sum()),complete=int((mask&(known==full)).sum()),
                incomplete=int((mask&(known!=full)).sum()))
    np.savez_compressed(path/'analysis_masks.npz',stable=valid,disoccluded=disoccluded)
    if previews:
        display=np.clip(image(path,m,'display')[...,:3],0,1)
        srgb=np.where(display<=.0031308,display*12.92,1.055*display**(1/2.4)-.055)
        Image.fromarray(np.rint(srgb*255).astype(np.uint8)).save(path/'display.png')
        rgb=np.zeros((height,width,3),np.uint8); rgb[valid]=[32,128,64];rgb[disoccluded]=[255,96,0];rgb[valid&(actual<1.5)]=[255,0,255]
        Image.fromarray(rgb).save(path/'history-mask.png')
    (path/'analysis.json').write_text(json.dumps(out,indent=2),encoding='utf-8')
    return out

if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('run',type=pathlib.Path)
    parser.add_argument('--receiver-budget',type=int,nargs=2,metavar=('RAYS','FAIR_RAYS'),
        help='Explicit measured-build budget for captures without budget metadata')
    args=parser.parse_args()
    run=args.run; summaries=[]
    for path in sorted(run.iterdir(),key=lambda p:int(p.name) if p.name.isdigit() else -1):
        if (path/'capture.json').exists():
            row=analyze(path,receiver_budget=args.receiver_budget); summaries.append(row); print(json.dumps(row),flush=True)
    (run/'analysis.json').write_text(json.dumps(summaries,indent=2),encoding='utf-8')
    assert summaries, 'No captured frames found'
    failures=[r['frame'] for r in summaries if not r['finite'] or r['matureInteriorReset'] or r['receiver']['tracedRays']>r['receiver']['rayBudget']]
    assert not failures, f'Nonfinite GI, mature surface history reset, or ray budget overflow: {failures}'
    print('GI_EDITOR_MOTION_HISTORY_PASS',len(summaries),'captures; inspect image differences and performance separately')
