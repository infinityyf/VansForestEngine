"""Offline guide replay. No editor, production writes, hits or native acceptance claims."""
import sys,json,math,subprocess,argparse
from pathlib import Path
import numpy as np
sys.dont_write_bytecode=True
P=Path(__file__).resolve().parents[7]/'LightGoesOnSliceDemoProject'
sys.path.insert(0,str(P/'SourceAssets/WarehouseEnemy_20261205'))
from bake_locomotion import readclip,fk,rot,mul
from residue_candidate import script

def norm(v):return np.linalg.norm(v,axis=-1)
def segment(p,a,b):
    v=b-a
    f=np.clip(((p-a)*v).sum(1)/np.maximum(1.e-12,(v*v).sum(1)),0,1)
    return norm(p-a-f[:,None]*v)
def check(points):
    # Same uniform Hermite tangents, float32 De Casteljau, 5-degree
    # flatness, 0.001/4 m chord error, depth 10 and 1e-6 limit as SampleBezier.
    x=np.asarray(points,np.float32)
    ids=np.repeat(np.arange(len(x)),x.shape[1]-1)
    m=np.empty_like(x);m[:,1:-1]=(x[:,2:]-x[:,:-2])*.5
    m[:,0]=x[:,1]-x[:,0];m[:,-1]=x[:,-1]-x[:,-2]
    a=x[:,:-1].reshape(-1,3);d=x[:,1:].reshape(-1,3)
    b=a+m[:,:-1].reshape(-1,3)/3;c=d-m[:,1:].reshape(-1,3)/3
    failures=set();counts=np.zeros(len(x),int)
    for depth in range(11):
        f,l,h=b-a,d-c,c-b
        lf,ll,lh=map(norm,(f,l,h))
        bad=(lf<=1.e-6)|(ll<=1.e-6)
        def ok(v,w,n,m):return (v*w).sum(1)>=.996194698*n*m
        flat=(segment(b,a,d)<=.00025)&(segment(c,a,d)<=.00025)&ok(f,l,lf,ll)&((lh<=1.e-6)|(ok(f,h,lf,lh)&ok(h,l,lh,ll)))
        bad|=flat&(norm(d-a)<=1.e-6)
        np.add.at(counts,ids[flat],1)
        failures.update(ids[bad].tolist());keep=~(flat|bad)
        if not keep.any():break
        if depth==10:failures.update(ids[keep].tolist());break
        a,b,c,d,ids=[v[keep]for v in (a,b,c,d,ids)]
        ab,bc,cd=(a+b)*.5,(b+c)*.5,(c+d)*.5
        abc,bcd=(ab+bc)*.5,(bc+cd)*.5;mid=(abc+bcd)*.5
        a,b,c,d,ids=map(np.concatenate,[(a,mid),(ab,bcd),(abc,cd),(mid,d),(ids,ids)])
    failures.update(np.where(counts>=1024)[0].tolist())
    return dict(frames=len(x),failed=len(failures),first=sorted(failures)[:6],maxSamples=int(counts.max()+1),minChord=float(norm(np.diff(x,axis=1)).min()),minEndDistance=float(norm(x[:,-1]-x[:,0]).min()))

def poses(hand,attack=None):
    rig=json.loads((P/'Assets/Crowd/CitySample/TownJacket.vanimrig').read_bytes())
    sock=next(v for v in rig['sockets'] if v['name']=='HC_Palm_'+hand)
    clips=[]
    names=['HC_Inversion','HC_Residue'] if not attack else [('PalmCatch' if hand=='l' else 'PalmWhip')]
    if attack in ('Early','Late'):names.append('PalmCancel_'+hand+'_'+attack)
    for name in names:
        j,tr=readclip(P/f'Assets/HandCombat/Enemy/{name}.vclip')
        idx=next(i for i,b in enumerate(j['bones'])if b['guid']==sock['boneGuid'])
        rows=[]
        for t in np.arange(0,j['duration']-.001,1/60):
            pose=np.array([[np.interp(t,row[:,0],row[:,k])for k in range(11)]for row in tr])
            pose[:,4:8]/=norm(pose[:,4:8])[:,None]
            p,q=fk(j,pose);o=p[idx]+rot(q[idx],sock['positionLocal'])
            rows.append(np.r_[o,o+rot(mul(q[idx],sock['rotationLocal']),[0,0,.12])])
        clips.append(np.array(rows))
    if attack:
        if len(clips)==1:return clips[0],len(clips[0])
        at=40 if attack=='Early' else 67
        a,b=clips[0][:at],clips[1]
        for i in range(7):b[i]=a[-1]+(b[i]-a[-1])*(i+1)/7
        return np.vstack([a,b]),at
    start,end=clips
    rest=np.tile(end,(6,1))
    for i in range(8):rest[i]=start[-1]+(rest[i]-start[-1])*(i+1)/8
    return np.vstack([np.tile(start[0],(60,1)),start,rest])

LUA="""
local S={enemy=true,player=true,activation=1,reset=1,yaw=0}
package.loaded.slice_state=S
package.loaded.slice_hand_fiber={Fiber={__fields={}}}
local function noop()end
local function vec(x,y,z)return{x=x,y=y,z=z}end
local palm,tangent,points,objects=vec(0,0,0),nil,{},{}
local root={get_position=function()return palm end,transform_point=function()return tangent end,
 inverse_transform_point=function(_,p)return vec(p.x-palm.x,p.y-palm.y,p.z-palm.z)end}
local anim={set_float=noop,play_slot=function()return 1 end,drive_slot=noop,stop_slot=noop,
 set_vector3=function(_,k,x,y,z)points[tonumber(k:sub(-1))]=vec(x,y,z)end}
local obj={is_valid=function()return true end,get_anim_comp=function()return anim end,
 get_render_comp=function()return {set_enabled=noop}end,get_transform=function()return root end}
vans={find_object=function(n)
 local k=tonumber(n:match('_(%d+)$'))
 return {is_valid=obj.is_valid,get_transform=function()return {
  get_position=function()return objects[k]end,set_position=function(_,p)points[k]=p end}end}
end}
local function output(first,last)
 for i=first,last do local p=points[i];io.write(string.format(' %.9g %.9g %.9g',p.x,p.y,p.z))end
 io.write('\\n')
end
local function instance(h)
 local c=setmetatable({hand=h,host=obj,target=obj,get_object=function()return obj end},{__index=M.Fiber})
 c:on_start();return c
end
local c=instance(hand)
for line in io.lines()do
 local v={};for a in line:gmatch('%S+')do v[#v+1]=tonumber(a)end
 if mode=='fall' or mode=='strike' then
  if v[1]<0 and v[2]==0 then c=instance(hand)end
  S.time=12+v[1]+v[2];S.inversionTime=v[1]>=0 and math.min(1.95,v[1])or nil
  S.phase=v[1]>1.96 and 'residue_alive' or 'invert'
  if mode=='strike' then
   S.inversionTime=nil;S.attackHand=hand;S.attackTime=v[1]
   S.aim=vec(.08,1.10,1.70);S.phase=v[2]==1 and 'attack' or 'body_recoil'
  end
  palm=vec(v[3],v[4],v[5]);tangent=vec(v[6],v[7],v[8])
  c:on_update(1/60);output(2,12)
 else
  palm=vec(0,0,0)
  for i=4,10 do local k=1+3*(i-4);objects[i]=vec(v[k],v[k+1],v[k+2])end
  if mode=='wrap' then c.cuffPlane=nil end
  M.approach(c,root,palm,1/60);output(1,3)
 end
end
"""
def run(lua,source,mode,hand,data):
    source=source.replace('return {Fiber=F}','return {Fiber=F,approach=approach}')
    cmd="package.path='Scripts/?.lua;'..package.path;hand='%s';mode='%s';"%(hand,mode)
    # Load candidate text through stdin without modifying any project file.
    body=LUA.replace('local c=instance(hand)',"M=(function()\n"+source+"\nend)()\nlocal c=instance(hand)")
    payload=cmd+body.replace('for line in io.lines()do',"for line in ([==[\n"+'\n'.join(' '.join(map(str,row))for row in data)+"\n]==]):gmatch('[^\\n]+')do")
    r=subprocess.run([lua,'-'],input=payload.encode(),stdout=subprocess.PIPE,cwd=P,check=True)
    return np.fromstring(r.stdout.decode(),sep=' ').reshape(len(data),-1,3)

def main():
    ap=argparse.ArgumentParser();ap.add_argument('lua',type=Path);ap.add_argument('report',type=Path);args=ap.parse_args()
    lua=args.lua.resolve();base=(P/'Scripts/palm_filament.lua').read_text('utf8');new=script(base)
    report=dict(scope='Offline float32 subdivision only. Authored hand FK with an approximate transition, one sample delay. Synthetic sleeve directions. No runtime frame replay, joint reach, collision or visual acceptance.')
    for hand in 'lr':
        poses0=poses(hand);out={}
        for label,src in [('base',base),('candidate',new)]:
            cases=[]
            for phase in [0,1.1,2.3,3.7]:
                data=np.c_[np.arange(len(poses0))/60-1,np.full(len(poses0),phase),poses0]
                pts=run(lua,src,'fall',hand,data)
                actual=np.r_[poses0[1:],poses0[-1:]].reshape(-1,2,3)
                cases.append(np.concatenate([actual,pts],axis=1)-actual[:,0:1])
            out[label]=check(np.concatenate(cases))
        report['fall_'+hand]=out
        for phase in ['normal','Early','Late']:
            pose,at=poses(hand,phase);idx=np.arange(len(pose))
            data=np.c_[idx/60,(idx<at).astype(int),pose]
            actual=np.r_[pose[1:],pose[-1:]].reshape(-1,2,3)
            report[hand+'_'+phase]={label:check(np.concatenate([actual,run(lua,src,'strike',hand,data)],axis=1)-actual[:,0:1]) for label,src in [('base',base),('candidate',new)]}
    scene=json.loads((P/'Scenes/LightGoesOn.json').read_bytes())
    sleeve={e['name']:next(c['data']['position']for c in e['components']if c['type']=='Transform') for e in scene['entities'] if e['name'].startswith('HC_Sleeve_')}
    helix=np.array([sleeve['HC_Sleeve_'+str(i)] for i in range(4,16)])*.01
    rng=np.random.default_rng(716);v=rng.normal(size=(2500,3));v/=norm(v)[:,None]
    axis=helix[1]-helix[0];axis/=norm(axis)
    entry=np.vstack([v*rng.uniform(.4,2.65,(len(v),1)),-1.8*axis,1.8*axis]);coil=entry[:,None]+helix-helix[0]
    lead=run(lua,new,'wrap','l',coil[:,:7].reshape(len(entry),-1))
    zeros=np.zeros((len(entry),1,3))
    report['sleeve']=dict(base=check(np.concatenate([zeros,coil],1)),candidate=check(np.concatenate([zeros,lead,coil],1)))
    side=np.cross(axis,[0,1,0]);side/=norm(side)
    t=np.arange(721)/60;angle=.65*np.sin(2*t)
    entry=(1.55+.48*np.sin(3*t))[:,None]*(-axis*np.cos(angle[:,None])+side*np.sin(angle[:,None]))
    coil=entry[:,None]+helix-helix[0]
    lead=run(lua,new,'moving','l',coil[:,:7].reshape(len(entry),-1))
    report['movingSleeveOneSampleDelay']=check(np.concatenate([np.zeros((len(entry)-1,1,3)),lead[:-1],coil[1:]],1))
    args.report.write_text(json.dumps(report,indent=2)+'\n',encoding='utf8');print(report)
if __name__=='__main__':main()
