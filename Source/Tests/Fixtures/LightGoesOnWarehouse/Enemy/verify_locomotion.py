"""读回 vclip，以独立矩阵 FK 检查作者承重脚和 root 分离；不把结果当原生接受。"""
from pathlib import Path
import argparse,json,math,struct
import numpy as np

def matrix(row):
    x,y,z,w=row[4:8];m=np.eye(4)
    m[:3,:3]=[[1-2*(y*y+z*z),2*(x*y-z*w),2*(x*z+y*w)],
               [2*(x*y+z*w),1-2*(x*x+z*z),2*(y*z-x*w)],
               [2*(x*z-y*w),2*(y*z+x*w),1-2*(x*x+y*y)]]
    m[:3,:3]=m[:3,:3]@np.diag(row[8:11]);m[:3,3]=row[1:4]
    return m
def read(path):
    raw=path.read_bytes();assert raw[:10]==b'VCLIP\0\1\0\0\0'
    n,size=struct.unpack_from('<IQ',raw,10);assert len(raw)==22+n+size
    h=json.loads(raw[22:22+n]);a=np.frombuffer(raw[22+n:],'<f4').reshape(-1,11)
    return h,np.split(a,np.cumsum([b['keyframeCount'] for b in h['bones']])[:-1])
def main():
    ap=argparse.ArgumentParser();ap.add_argument('--project',type=Path,required=True);ap.add_argument('--output',type=Path,required=True)
    a=ap.parse_args();source=a.project/'SourceAssets/WarehouseEnemy_20261205';candidate=source/'Candidate'
    authored=json.loads((source/'locomotion_authored.json').read_bytes())
    assets=json.loads((source/'locomotion_clips.json').read_bytes());reports=[]
    for c in assets:
        h,tracks=read(candidate/c['asset']['pathHint']);meta=authored[c['name']];ids={b['name']:i for i,b in enumerate(h['bones'])}
        assert not h['rootMotion']['enabled']
        assert len(tracks[0])==len(meta['root'])==len(meta['authorFeet'])
        maxresidual=maxdrift=maxlengthchange=0.;previous={}
        lengths={ids[n+'_'+side]:float(np.linalg.norm(tracks[ids[n+'_'+side]][0][1:4])) for n in ['calf','foot'] for side in ['l','r']}
        for index,root in enumerate(meta['root']):
            t,x,z,yaw,l,r=root;angle=math.radians(yaw);owner=np.eye(4)
            owner[:3,:3]=[[math.cos(angle),0,math.sin(angle)],[0,1,0],[-math.sin(angle),0,math.cos(angle)]]
            owner[:3,3]=[x,0,z];world=[]
            for bone,track in zip(h['bones'],tracks):
                row=track[index];assert np.isfinite(row).all()
                assert abs(float(np.linalg.norm(row[4:8]))-1)<1e-5
                local=matrix(row);parent=bone['parentIndex']
                world.append(local if parent<0 else world[parent]@local)
            for bone,reference in lengths.items():maxlengthchange=max(maxlengthchange,abs(float(np.linalg.norm(tracks[bone][index][1:4]))-reference))
            assert np.linalg.norm(tracks[0][index][1:4])<1e-7,'manual root track was duplicated into skeletal root'
            for foot,contact in [('l',l),('r',r)]:
                slot=0 if foot=='l' else 1
                actual=(owner@world[ids['foot_'+foot]])[:3,3]
                target=np.asarray(meta['authorFeet'][index]['feet'][slot])
                residual=float(np.linalg.norm(actual-target));maxresidual=max(maxresidual,residual)
                if contact and foot in previous:
                    maxdrift=max(maxdrift,float(np.linalg.norm(actual-previous[foot])))
                if contact:previous[foot]=actual
                else:previous.pop(foot,None)
        assert maxresidual<.02 and maxdrift<.02 and maxlengthchange<2e-5,(c['name'],maxresidual,maxdrift,maxlengthchange)
        reports.append({'clip':c['name'],'frames':len(tracks[0]),'supportAndSwingTargetResidualM':maxresidual,'consecutiveSupportDriftM':maxdrift,'maxLegSegmentLengthChangeM':maxlengthchange})
    assert len(reports)==15
    result={'scope':'Offline matrix FK and authored contact invariants; no native CCT/floor, visual or naturalness acceptance','passed':True,'clips':reports}
    a.output.parent.mkdir(parents=True,exist_ok=True);a.output.write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')
    print(json.dumps({'passed':True,'clips':len(reports),'maxSupportDriftM':max(r['consecutiveSupportDriftM'] for r in reports),'nativeAcceptance':False}))
if __name__=='__main__':main()
