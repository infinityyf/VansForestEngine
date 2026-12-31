"""Render fixed-camera blind pairs directly from recorded high-mesh geometry.

Offline only. Requires numpy and Pillow. Angles and projected silhouettes are
diagnostics at the recorded worst vertex frame, never a timing or CCD result.
"""
import argparse
import hashlib
import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

from CheckClothBaseline import require
from PrepareClothInputs import read, save


def norm(a):
    return a/np.maximum(1e-12,np.linalg.norm(a,axis=-1,keepdims=True))


def draw(v,tri,rot,center,scale,size):
    pts=(v@rot-center)*scale
    pts[:,1]*=-1
    pts[:,:2]+=size/2
    a,b,c=v[tri.T]
    normals=np.cross(b-a,c-a)
    n=np.zeros_like(v)
    for t in tri.T:
        np.add.at(n,t,normals)
    n=norm(n)@rot
    light=norm(np.array([-.5,.75,.7]))
    n*=np.where(n[:,2:]<0,-1.,1.)
    shade=(.35+.62*np.clip(n@light,0,1)+.03*n[:,2])*255.
    arr=np.full((size,size,3),[21,27,33],dtype=np.uint8)
    depth=np.full((size,size),-np.inf)
    for i,j,k in tri:
        a,b,c=pts[i],pts[j],pts[k]
        lo=np.maximum(np.ceil(np.minimum(a,np.minimum(b,c))[:2]),0).astype(int)
        hi=np.minimum(np.floor(np.maximum(a,np.maximum(b,c))[:2])+1,size).astype(int)
        if np.any(hi<=lo):
            continue
        u=b-a
        w=c-a
        den=u[0]*w[1]-u[1]*w[0]
        if abs(den)<1e-10:
            continue
        ys,xs=slice(lo[1],hi[1]),slice(lo[0],hi[0])
        y,x=np.ogrid[ys,xs]
        x=x-a[0]
        y=y-a[1]
        s=(x*w[1]-y*w[0])/den
        t=(y*u[0]-x*u[1])/den
        z=a[2]+u[2]*s+w[2]*t
        update=(s>=0)&(t>=0)&(s+t<=1)&(z>depth[ys,xs])
        depth[ys,xs][update]=z[update]
        lum=shade[i]+(shade[j]-shade[i])*s[update]+(shade[k]-shade[i])*t[update]
        arr[ys,xs][update]=lum[:,None]*np.array([.79,.90,.98])
    return Image.fromarray(arr),np.isfinite(depth),norm(normals)


def component(tri,distances,index):
    # 最大逐点偏差一半以上的连通区域，保留最坏点的原始索引。
    neighbors=[set() for _ in distances]
    for a,b,c in tri:
        neighbors[a].update((b,c))
        neighbors[b].update((a,c))
        neighbors[c].update((a,b))
    visited={index}
    pending=[index]
    while pending:
        for p in neighbors[pending.pop()]:
            if p not in visited and distances[p]>=.5*distances[index]:
                pending.append(p)
                visited.add(int(p))
    return sorted(visited)


def main():
    parser=argparse.ArgumentParser()
    for name in ("imports","reference","candidate","errors","output"):
        parser.add_argument(name,type=Path)
    parser.add_argument("--seed",default="paired-surface")
    args=parser.parse_args()
    traces=[args.reference,args.candidate]
    a,b=(read(d/"cloth-source-physics.json") for d in traces)
    require(a["layout"]==b["layout"] and a["recordFrames"]==b["recordFrames"]==list(range(1200))
            and a["weatherSamples"]==b["weatherSamples"],"Mismatched traces")
    errors=read(args.errors)
    stride=sum(q["vertices"]+q["particles"] for q in a["layout"])
    buffers=[np.memmap(d/"positions.f32",dtype="<f4",mode="r").reshape(1200,stride,3) for d in traces]
    args.output.mkdir(parents=True,exist_ok=False)
    report={}
    key={}
    offset=0
    size=540
    font=ImageFont.load_default(size=20)
    sheets={}
    view=.7
    rot=np.array([[np.cos(view),0,np.sin(view)],[0,1,0],[-np.sin(view),0,np.cos(view)]])
    for item in a["layout"]:
        name=item["name"]
        asset=name.split(" / ")[-1]
        src=read(args.imports/(asset+".json"))
        tri=np.array(src["indices"]).reshape(-1,3)
        rest=np.array([q["position"] for q in src["vertices"]])
        worst=errors[name]["vertices"]
        f,v=worst["frame"],worst["vertex"]
        offset+=item["particles"]
        end=offset+item["vertices"]
        require(len(rest)==end-offset,"Vertex count mismatch")
        x,y=[z[f,offset:end].astype(float)-item["origin"] for z in buffers]
        distances=np.linalg.norm(x-y,axis=-1)*1000
        require(abs(distances[v]-worst["maxMm"])<1.e-3,"Wrong capture or frame")
        projected=np.concatenate([rest,x,y])@rot
        mid=.5*(np.max(projected,axis=0)+np.min(projected,axis=0))
        scale=.9*size/np.ptp(projected[:,:2],axis=0).max()
        tiles=[draw(z,tri,rot,mid,scale,size) for z in (x,y)]
        (_,ma,na),(_,mb,nb)=tiles
        angles=np.rad2deg(np.arccos(np.clip(np.sum(na*nb,axis=1),-1,1)))
        patch=component(tri,distances,v)
        motion=[(buf[f,offset:end].astype(float)-buf[max(f-1,0),offset:end])*1000 for buf in buffers]
        report[name]=dict(frame=f,vertex=v,maximumMm=float(distances[v]),patch=patch,
            normalAngleDegrees=np.percentile(angles,[50,95,99,100]).tolist(),
            motionErrorMm=np.percentile(np.linalg.norm(motion[0]-motion[1],axis=-1),[50,95,99,100]).tolist(),
            silhouetteIoU=float((ma&mb).sum()/max(1,(ma|mb).sum())))
        reverse=hashlib.sha256((args.seed+name).encode()).digest()[0]&1
        key[name]="A" if reverse else "B"
        sheet=Image.new("RGB",(size*2,size+38),(21,27,33))
        for side in range(2):
            sheet.paste(tiles[side^reverse][0],(size*side,38))
            ImageDraw.Draw(sheet).text((size*side+18,12),
                f"{'AB'[side]}   /   F{f}   /   V{v}",font=font,fill="#cdd5e1")
        sheet.save(args.output/(asset+"-"+str(len(sheets.get(asset,[]))+1)+".png"))
        sheets.setdefault(asset,[]).append(sheet.resize((540,289),Image.Resampling.LANCZOS))
        offset=end
    require(len(report)==45 and offset==stride and all(len(v)==5 for v in sheets.values()),"Incomplete set")
    for asset,rows in sheets.items():
        sheet=Image.new("RGB",(540,290*len(rows)),(21,27,33))
        for i,row in enumerate(rows):
            sheet.paste(row,(0,i*290))
        sheet.save(args.output/(asset+".png"))
    save(args.output,"metrics.json",report)
    save(args.output,"candidate-side.json",key)
    print("Checked and rendered",len(report),"matched high surfaces")


if __name__=="__main__":
    main()
