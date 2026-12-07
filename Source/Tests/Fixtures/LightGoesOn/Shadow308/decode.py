"""ForestEngine LightsData std430 decoder. No RenderDoc import or GPU use."""
import struct, math, array, sys, hashlib
POINT,SPOT,RECT,META,VIEW,END=352,3424,13664,62816,85344,139104
INVALID=0xffffffff
def decode(data):
    assert len(data)>=END
    get=lambda fmt,p:struct.unpack_from('<'+fmt,data,p)
    np,ns,size,nv=get('4I',0)
    assert np<=64 and ns<=128 and size==4096 and nv<=480,(np,ns,size,nv)
    out=dict(points=np,spots=ns,atlasSize=size,viewCount=nv,lights=[],views=[])
    for j in range(nv):
        v=get('28f',VIEW+112*j);s=v[16:20]
        out['views'].append(dict(index=j,matrixColumnMajor=v[:16],atlasScaleBias=s,atlasClamp=v[20:24],texelBiasParams=v[24:28],rect=[int(round(size*t))for t in (s[2],s[3],s[0],s[1])]))
    for ty,(name,count,start,stride,io)in enumerate([('point',np,POINT,48,32),('spot',ns,SPOT,80,48)]):
        for i in range(count):
            off=start+i*stride;pos=get('3f',off);inten,radius=get('2f',off+io);idx=get('I',off+io+(8 if ty==0 else 16))[0]
            row=dict(type=name,index=i,position=pos,intensity=inten,radius=radius,metaIndex=idx)
            if ty:row['direction']=get('3f',off+16)
            out['lights'].append(row)
            if idx==INVALID:continue
            assert idx<704
            first,n,flags,key,weight,src,dist,importance=get('4I4f',META+32*idx)
            atlas=(key>>18)&3;has=bool(flags&1)
            valid=has and (key&~0xc0000)==(0xa5000000|(ty<<16)|i)and atlas<2 and n==(1 if ty else 6)and first+n<=nv
            row.update(firstView=first,viewCount=n,flags=flags,ownerKey=hex(key),atlas=atlas,atlasWeight=weight,sourceRadius=src,maxShadowDistance=dist,importance=importance,hasAtlas=has,fallbackEligible=bool(flags&2),hero=bool(flags&4),affectsFog=bool(flags&8),affectsGI=bool(flags&16),validAtlasOwner=valid)
            if valid:
                for j in range(n):
                    v=out['views'][first+j];v.update(atlas=atlas,lightIndex=i,lightType=name,face=['+X','-X','+Y','-Y','+Z','-Z'][j]if not ty else 'cone')
    return out

def depth_tile(data,size,rect):
    x,y,w,h=rect
    assert 0<w<=size and 0<h<=size and 0<=x<=size-w and 0<=y<=size-h and len(data)==4*size*size
    raw=b''.join(data[(j*size+x)*4:(j*size+x+w)*4]for j in range(y,y+h))
    vals=array.array('f');vals.frombytes(raw)
    if sys.byteorder!='little':vals.byteswap()
    finite=all(math.isfinite(x)for x in vals)
    assert finite and min(vals)>=0 and max(vals)<=1
    occupied=len(vals)-vals.count(1.0)
    return dict(pixels=len(vals),depthLessThanClear=occupied,nonempty=occupied>0,minDepth=min(vals),maxDepth=max(vals),sha256=hashlib.sha256(raw).hexdigest()),raw

def shelf_matches(rows,matrix,indices):
    return [r['name']for r in rows if r['indices']==indices and max(abs(a-b)for a,b in zip(r['matrix'],matrix))<.0008]

if __name__=='__main__':
    b=bytearray(END);put=lambda fmt,off,*v:struct.pack_into('<'+fmt,b,off,*v)
    put('4I',0,1,1,4096,7);put('I',POINT+40,0);put('I',SPOT+64,1)
    put('4I4f',META,0,6,29,0xa5040000,1,.05,30,1);put('4I4f',META+32,6,1,7,0xa5010000,.5,.01,20,2)
    for i in range(7):put('4f',VIEW+112*i+64,.25,.25,(i%4)*.25,(i//4)*.25)
    d=decode(b);assert all(q['validAtlasOwner']for q in d['lights'])
    assert d['views'][5]['rect']==[1024,1024,1024,1024]and d['views'][5]['atlas']==1 and d['views'][6]['face']=='cone'
    assert depth_tile(struct.pack('<4f',1,1,.75,1),2,[0,1,2,1])[0]['depthLessThanClear']==1
    put('I',META+12,0xa5000002);assert not decode(b)['lights'][0]['validAtlasOwner']
    print('synthetic std430 and D32 tile checks passed')
