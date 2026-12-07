"""Independent exported-pair audit. Input placement is Native35's approximate measurement."""
import sys
from pathlib import Path
sys.dont_write_bytecode=True
P=Path(__file__).resolve().parents[7]/'LightGoesOnSliceDemoProject'
sys.path.insert(0,str(P/'SourceAssets/WarehouseEnemy_20261205'))
from author_fall_left import *
import check_residue as fibers

def sheet(frames,dest):
    canvas=Image.new('RGB',(1280,1024),(25,29,36))
    for i,(label,v) in enumerate(frames):
        q=Q(-69 if i>=12 else -16,-12,0)
        view=(v-[.41,.78 if i<12 else .43,.08])@np.stack([rot(q,k)for k in np.eye(3)],1)
        order=np.argsort(view[:,2]);x,y,z=view[order].T
        x=(160+134*x).astype(int);y=(128-134*y).astype(int)
        rgb=np.uint8(np.clip(palette[mat[order]]*(1+.36*z[:,None]),0,255))
        im=np.full((256,320,3),[25,29,36],np.uint8)
        for dx,dy in [(0,1),(1,0),(0,0)]:im[np.clip(y+dy,0,255),np.clip(x+dx,0,319)]=rgb
        tile=Image.fromarray(im);ImageDraw.Draw(tile).text((6,6),label,fill='white')
        canvas.paste(tile,(i%4*320,i//4*256))
    canvas.save(dest,quality=93)
def main(lua,dest):
    scene=json.loads((P/'Scenes/LightGoesOn.json').read_bytes())
    ent={x['id']:x for x in scene['entities']};door=ent['51a45654-c42a-5e6c-9905-ebc46044c032']
    obj=P/'Assets/Slice/Models/Local/WH_ServiceDoor_Mat_WH_Dark_Painted_Steel.obj'
    panel=np.array([[float(s)for s in l.split()[1:4]]for l in obj.read_text().splitlines()if l.startswith('v ')])
    for node in [door,ent[door['parent']['entityGuid']]]:
        tr=next(x['data']for x in node['components']if x['type']=='Transform')
        assert tr['rotation']==[0,0,0,1] and tr['scale']==[1,1,1]
        panel+=tr['position']
    n=np.array([1.,0,-.181]);limit=(panel@n).min()
    # Keep the measured rounded basis to reproduce C's endpoint count.
    c,s=-.602,-.799;origin=np.array([32.459,0,-11.466])
    axis=np.array([c*n[0]-s*n[2],0,s*n[0]+c*n[2]])
    def gap(v):return float((limit-origin@n-(v@axis).max())/np.linalg.norm(n))
    def depth(v):return v@axis+origin@n-(32.783+.181*13.091)
    yaw=math.radians(-126.9958977575295);co,si=math.cos(yaw),math.sin(yaw)
    rot38=np.array([[co,0,si],[0,1,0],[-si,0,co]])
    origin38=np.array([32.46,0,-11.466])
    measured={'head':[32.8754,.3116,-12.3832],'pelvis':[32.7391,.272,-11.8196],
              'hand_l':[32.4828,.0707,-12.2944],'hand_r':[32.7769,.0543,-12.5035]}
    rig=P/'Assets/Crowd/CitySample/TownJacket.vanimrig'
    sockets={x['name'][-1]:x for x in json.loads(rig.read_bytes())['sockets']if x['name'].startswith('HC_Palm_')}
    assert set(sockets)==set('lr')
    report=dict(scope='Offline FK and GLB skin, 60 Hz, approximate Native35 placement. Positive gap separates the entire steel OBJ by projection. Negative gap alone does not prove contact. No final IK, scene clearance or Editor acceptance.',origin=origin,cosSin=[c,s],door=door['id'],panelBounds=[panel.min(0),panel.max(0)],objSHA=sha(obj),rigSHA=sha(rig),meshSHA=sha(model),planeNormal=n,planeMin=limit)
    frames=[];top=[];tracks={h:[]for h in 'lr'}
    src=P/'Scripts/palm_filament.lua';report['fiberSHA']=sha(src)
    angles=np.arange(16)*math.pi/8;axes=np.stack([np.cos(angles),np.sin(angles)],1)
    report['supportDirectionsXZ']=axes
    for alt in [False,True]:
        ends=[];positions=[]
        for name in ['HC_Inversion','HC_Residue']:
            key=name+('Left' if alt else '');path=out/(key+'.vclip') if alt else P/clips[name]
            h,tr=readclip(path);base,old=readclip(P/clips[name])
            assert h['clipName']==key and all(h[k]==base[k]for k in ['duration','sourceSkeletonGuid','skeletonSignature','rootMotion'])
            assert [b['guid']for b in h['bones']]==[b['guid']for b in base['bones']]
            data=np.array([sample(h,tr,t)for t in np.linspace(0,h['duration'],round(h['duration']*60)+1)])
            assert np.max(abs(data[:,0,1:]-old[0][0,1:]))<1e-7 and np.max(abs(data[:,:,8:]-1))<1e-7
            assert np.max(abs(data[:,2:,1:4]-old_positions(base,old)))<1e-7
            ends.append(data[[0,-1]]);lo=[];hi=[];gaps=[];support=[];points=[];lo38=[];hi38=[];g38=[]
            for i,pose in enumerate(data):
                p,q=fk(j,pose);v=vertices(pose,slice(None));points.append(p)
                lo.append(v.min(0));hi.append(v.max(0));gaps.append(gap(v))
                world38=v@rot38.T+origin38
                lo38.append(world38.min(0));hi38.append(world38.max(0))
                g38.append((limit-(world38@n).max())/np.linalg.norm(n))
                # Conservative half-spaces for footprint selection (all heights).
                support.append([np.max(v[:,0]*x+v[:,2]*z)for x,z in axes])
                if alt:
                    for side,b in sockets.items():
                        k=ids['hand_'+side];assert j['bones'][k]['guid']==b['boneGuid']
                        a=p[k]+rot(q[k],b['positionLocal'])
                        tracks[side].append(np.r_[a,a+rot(mul(q[k],b['rotationLocal']),[0,0,.12])])
                    if name=='HC_Inversion':
                        if i in [0,15,30,39,45,49,54,59,63,69,79,118]:frames.append((f'{i/60:.3f} s',v))
                        if i in [39,49,59,118]:top.append((f'top {i/60:.3f} s',v))
            positions.append(np.array(points))
            dots=np.abs((data[1:,:,4:8]*data[:-1,:,4:8]).sum(2))
            report[key]=dict(sha=sha(path),samples=len(data),sweptMin=np.min(lo,0),sweptMax=np.max(hi,0),endMin=lo[-1],endMax=hi[-1],supportMaxM=np.max(support,0),minSteelGapM=min(gaps),atSeconds=np.argmin(gaps)/60,endSteelGapM=gaps[-1],endPastReferencePlane=int((depth(v)>0).sum()),endReferenceDepthM=depth(v).max(),maxAngleStepDeg=np.degrees(2*np.arccos(np.clip(dots.min(),0,1))),endJoints={k:p[ids[k]]for k in 'head pelvis calf_l calf_r foot_l foot_r hand_l hand_r'.split()})
            landmarks={k:rot38@p[ids[k]]+origin38 for k in measured}
            z35=origin[2]-s*v[:,0]+c*v[:,2]
            report[key]['pastWithinPanelZ']=int(((depth(v)>0)&(z35>=-13.09)&(z35<=-11.97)).sum())
            report[key]['native38Projection']=dict(origin=origin38,yawDegrees=math.degrees(yaw),
                minSteelGapM=min(g38),endSteelGapM=g38[-1],worldMin=np.min(lo38,0),worldMax=np.max(hi38,0),endWorld=landmarks)
            if not alt:report[key]['native38OriginalErrorM']={k:np.linalg.norm(landmarks[k]-measured[k])for k in measured}
        for a,b in [(ends[0][1],ends[1][0]),(ends[1][0],ends[1][1])]:
            assert np.max(abs(a[:,1:4]-b[:,1:4]))<1e-7 and np.min(abs((a[:,4:8]*b[:,4:8]).sum(1)))>1-1e-7
        report[key]['seamM']=np.max(np.linalg.norm(positions[0][-1]-positions[1][0],axis=1))
        report[key]['loopM']=np.max(np.linalg.norm(positions[1][-1]-positions[1][0],axis=1))
        report[key]['entryFromIdleM']=np.max(np.linalg.norm(positions[0][0,1:]-bp[1:],axis=1))
    sheet(frames+top,dest/'fall-left.jpg')
    for side,track in tracks.items():
        a=np.array(track);t=np.vstack([np.tile(a[0],(60,1)),a[:118],a[119:-1],a[119:]])
        actual=np.r_[t[1:],t[-1:]].reshape(-1,2,3);cases=[]
        for phase in [0,1.1,2.3,3.7]:
            data=np.c_[np.arange(len(t))/60-1,np.full(len(t),phase),t]
            pts=fibers.run(lua,src.read_text('utf8'),'fall',side,data)
            cases.append(np.concatenate([actual,pts],axis=1)-actual[:,0:1])
        report['fiber_'+side]=dict(check=fibers.check(np.concatenate(cases)),endSocket=a[-1,:3],residueSpan=np.ptp(a[119:,:3],0))
    (dest/'fall-left-audit.json').write_text(json.dumps(report,indent=2,default=lambda x:x.tolist())+'\n','utf8')
def old_positions(h,tr):return sample(h,tr,0)[2:,1:4]
if __name__=='__main__':main(Path(sys.argv[1]).resolve(),Path(sys.argv[2]))
