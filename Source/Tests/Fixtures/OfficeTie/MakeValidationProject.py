"""从本任务真实源资产生成隔离场景；手臂动画仅存在于此夹具。"""
from pathlib import Path
import argparse
import json
import shutil
import sys

import numpy as np

parser=argparse.ArgumentParser()
parser.add_argument('--source-project',type=Path,required=True)
parser.add_argument('--output',type=Path,required=True)
args=parser.parse_args()
sys.dont_write_bytecode=True
sys.path.insert(0,str(args.source_project/'SourceAssets/OfficeMaleTie_20261211'))
from publish_tie import validation,lua,uid,component

validation(args.output)
for name in ['test_tie_contract.lua','test_tie_component.lua','native_motion.lua']:
    shutil.copy2(Path(__file__).with_name(name),args.output/'Scripts'/name)
source=json.loads((args.source_project/'SourceAssets/OfficeMaleTie_20261211/OfficeTieSource.json').read_text('utf-8'))
anchor=np.asarray(source['anchorModel'])
vector=lambda p:dict(zip(['x','y','z'],(np.asarray(p)-anchor).tolist()))
proxies=[dict(a=vector(b['referenceA']),b=vector(b['referenceB']),radius=b['radius']) for b in source['bodyProxies']]
(args.output/'Scripts/tie_contract_bodies.lua').write_text('return '+lua(proxies),'utf-8')
bones=source['characterBones']
# 制作工具直接从 GLB 提供 xyzw。测试夹具不依赖文档证据或 Inspector 文本格式。
def multiply(a,b):
    x,y,z,w=a;X,Y,Z,W=b
    return np.array([w*X+x*W+y*Z-z*Y,w*Y-x*Z+y*W+z*X,w*Z+x*Y-y*X+z*W,w*W-x*X-y*Y-z*Z])
poses=[]
forearm=next(p for p in source['bodyProxies'] if p['label']=='ForearmR')
for name,reference,target in [
    ('upperarm_r',np.asarray(bones['lowerarm_r']['modelTranslation'])-np.asarray(bones['upperarm_r']['modelTranslation']),[.11,-.185,.185]),
    ('lowerarm_r',np.asarray(forearm['referenceB'])-np.asarray(forearm['referenceA']),[.15,-.14,.10])]:
    a=np.asarray(reference);a/=np.linalg.norm(a);b=np.asarray(target);b/=np.linalg.norm(b)
    q=np.r_[np.cross(a,b),1+np.dot(a,b)];q/=np.linalg.norm(q)
    rest=bones[name]['modelRotation']
    poses.append(dict(bone=name,rest=rest,target=multiply(q,rest).tolist()))
(args.output/'Scripts/tie_motion_pose.lua').write_text('return '+lua(poses),'utf-8')
path=args.output/'Assets/Characters/OfficeMale/OfficeMale.vanimator'
anim=json.loads(path.read_text('utf-8'))
anim['parameters']=[dict(name='ContactArm'+str(i+1),type='quaternion',default=p['rest']) for i,p in enumerate(poses)]
nodes=[dict(id=1,type='TargetPoseInput',name='Input',posX=0,posY=0,properties={})]
for i,p in enumerate(poses):
    nodes.append(dict(id=i+2,type='ComponentBoneTransform',name=p['bone'],posX=200+i*200,posY=0,
        properties=dict(boneName=p['bone'],positionParameter='',rotationParameter='ContactArm'+str(i+1),alphaParameter='',
                        alpha=1,positionAdditive=False,rotationAdditive=False,worldSpace=False)))
nodes.append(dict(id=4,type='Output',name='Output',posX=600,posY=0,properties={}))
anim['graphs'].append(dict(id='arm-contact',name='Validation arm contact',role='targetPostProcess',
    graph=dict(nodes=nodes,links=[dict(id=i,fromNode=i,fromPin=0,toNode=i+1,toPin=0) for i in range(1,4)])))
path.write_text(json.dumps(anim,indent=2),'utf-8')
path=args.output/'Scenes/Tie.json';scene=json.loads(path.read_text('utf-8'))
owner=next(e for e in scene['entities'] if e['id']==source['ownerGuid'])
owner['components'].append(component('validation-motion','Script',dict(language='lua',path='Scripts/native_motion.lua',entry='Motion',fields={})))
for e in scene['entities']:
    for c in e['components']:
        if c['type']=='DirectionalLight':c['data']['intensity']=2
path.write_text(json.dumps(scene,ensure_ascii=False,indent=2),'utf-8')
