"""Audit the exported fall pair against the real skin, socket tracks and current fiber Lua."""
import sys,json,argparse
from pathlib import Path
sys.dont_write_bytecode=True
P=Path(__file__).resolve().parents[7]/'LightGoesOnSliceDemoProject'
sys.path.insert(0,str(P/'SourceAssets/WarehouseEnemy_20261205'))
from review_fall import *
import check_residue as curves
norm=curves.norm
def main():
    ap=argparse.ArgumentParser();ap.add_argument('lua',type=Path);ap.add_argument('output',type=Path);args=ap.parse_args()
    dest=args.output;rig=json.loads((PROJECT/'Assets/Crowd/CitySample/TownJacket.vanimrig').read_bytes())
    sockets={x['name'][-1]:x for x in rig['sockets']if x['name'].startswith('HC_Palm_')}
    files=['Scripts/palm_performance.lua','Scripts/palm_filament.lua','Assets/Crowd/CitySample/TownJacket.vanimator','Assets/Crowd/CitySample/TownJacket.vanimrig','Assets/Crowd/CitySample/TownJacketLOD0.glb','Assets/HandCombat/GAF/Invert.vaction','Assets/HandCombat/GAF/InvertGraph.vactiongraph']
    report=dict(scope='Offline exported 60 Hz FK and original GLB linear skin; excludes native grounding, IK, camera, final mesh presentation and collision. Fiber subdivision uses authored FK with one-sample delay.',dependencies={s:sha(PROJECT/s) for s in files},clips=json.loads((A/'hashes.json').read_bytes()))
    poses=[];positions=[];socketTracks={h:[] for h in 'lr'};old=[]
    names='pelvis spine_03 head hand_l hand_r foot_l foot_r calf_l calf_r'.split()
    for name in ['HC_Inversion','HC_Residue']:
        path=PROJECT/clips[name];out=A/path.name;h,tr=readclip(out);base,oldtr=readclip(path)
        assert sha(path)==report['clips'][clips[name].as_posix()]['base'] and sha(out)==report['clips'][clips[name].as_posix()]['candidate']
        for key in ['clipId','clipName','sourceSkeletonGuid','skeletonSignature','rootMotion']:assert h[key]==base[key]
        old.append([fk(base,sample(base,oldtr,t))[0]for t in [0,base['duration']]])
        data=np.array([sample(h,tr,t)for t in np.linspace(0,h['duration'],round(h['duration']*60)+1)])
        assert np.max(abs(data[:,0,1:]-oldtr[0][0,1:]))<1e-7 and np.max(abs(data[:,:,8:]-1))<1e-7
        assert np.max(abs(data[:,2:,1:4]-data[0,2:,1:4]))<1e-7
        poses.append(data);pp=[];mins=[];bounds=[]
        for pose in data:
            p,q=fk(h,pose);pp.append(p)
            v=vertices(pose,slice(None));mins.append([v[:,1].min()]+[v[mat==k,1].min()for k in [4,5,6,12,13]])
            bounds.append(v.max(0)-v.min(0))
            for hand,b in sockets.items():
                k=ids['hand_'+hand];assert h['bones'][k]['guid']==b['boneGuid']
                origin=p[k]+rot(q[k],b['positionLocal'])
                socketTracks[hand].append(np.r_[origin,origin+rot(mul(q[k],b['rotationLocal']),[0,0,.12])])
        pp=np.array(pp);positions.append(pp);mins=np.array(mins)
        angles=np.degrees(2*np.arccos(np.clip(abs((data[:-1,:,4:8]*data[1:,:,4:8]).sum(2)),0,1)))
        report[name]=dict(samples=len(data),maxLocalRotationStepDegrees=float(angles.max()),minimumSkinY=dict(zip(['all','shoes','hands','face','coatLower','coatUpper'],mins.min(0).tolist())),endBoundsXYZ=bounds[-1].tolist(),endBoneY={k:float(pp[-1,ids[k],1])for k in names},travelExtentM={k:np.ptp(pp[:,ids[k]],axis=0).tolist()for k in names},maxJointStepM={k:float(norm(np.diff(pp[:,ids[k]],axis=0)).max()) for k in names})
    def seam(a,b):
        return dict(maxJointDeltaM=float(norm(a-b).max()),joints={k:float(norm(a[ids[k]]-b[ids[k]]))for k in names})
    report['oldSeam']=seam(old[0][1],old[1][0])
    report['seam']=seam(positions[0][-1],positions[1][0]);report['loop']=seam(positions[1][-1],positions[1][0])
    report['fromIdle']=seam(bp,positions[0][0])
    for a,b in [(poses[0][-1],poses[1][0]),(poses[1][-1],poses[1][0])]:
        assert np.max(abs(a[:,1:4]-b[:,1:4]))<1e-7
        assert np.min(abs((a[:,4:8]*b[:,4:8]).sum(1)))>1-1e-7
    src=(PROJECT/'Scripts/palm_filament.lua').read_text('utf8')
    for hand,tracks in socketTracks.items():
        poses0=np.asarray(tracks);poses0=np.vstack([np.tile(poses0[0],(60,1)),poses0[:118],poses0[119:-1],poses0[119:]])
        cases=[]
        for phase in [0,1.1,2.3,3.7]:
            data=np.c_[np.arange(len(poses0))/60-1,np.full(len(poses0),phase),poses0]
            pts=curves.run(args.lua.resolve(),src,'fall',hand,data)
            actual=np.r_[poses0[1:],poses0[-1:]].reshape(-1,2,3)
            cases.append(np.concatenate([actual,pts],axis=1)-actual[:,0:1])
        report['fiber_'+hand]=curves.check(np.concatenate(cases))
        report['fiber_'+hand]['endSocket']=tracks[-1][:3].tolist()
        report['fiber_'+hand]['residueExtent']=np.ptp(np.asarray(tracks)[119:,:3],axis=0).tolist()
    seq=[(str(round(i/60,2)),poses[0][i])for i in [0,10,23,34,42,49,54,59,62,67,73,80,93,118]]
    seq.extend([('residue 0',poses[1][0]),('residue 1.20',poses[1][72])])
    draw(seq,dest/'fall-offline.jpg',22,-13)
    draw([(str(round(i/60,2)),poses[0][i])for i in [0,45,59,118]],dest/'fall-top.jpg',0,-72)
    dump(dest/'fall-audit.json',report)
    print(report['seam'],report['loop'],report['fiber_l'],report['fiber_r'])
if __name__=='__main__':main()
