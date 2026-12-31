"""Release/Vulkan acceptance scene for a streamable SVT and mixed smoke."""
import argparse
import copy
import shutil
import tempfile
from pathlib import Path

import numpy as np

from RunSixWayPyro import burst, identifier, packaged, read, require, run, setup, sunlight, write_json
from RunSmokeShadow import local_light, puff


def install(root, source):
    guid = identifier()
    target = root / 'Assets' / 'Volumes' / source.name
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, target)
    write_json(target.with_suffix('.svt.meta'), dict(guid=guid, importer='SparseVolumeImporter',
                                                       version=1, settings={}, subAssets={}))
    return guid


def instance(scene, asset, name, x=0., y=1.84, z=0., size=3.6, **settings):
    node=copy.deepcopy(scene['entities'][1])
    node.update(id=identifier(), name=name)
    transform,component=node['components']
    transform.update(id=identifier())
    transform['data'].update(position=[x,y,z],scale=[size]*3,rotation=[0,0,0,1])
    data=dict(source=dict(guid=asset),timeSeconds=8.5/24.,playing=False,playbackRate=1.,
              loop=True,extinctionPerMeter=8.,castSmokeShadow=True,nearMedia=False,
              albedo=[.68,.71,.74],emission=[0.,0.,0.],anisotropy=.15,stepVoxels=.75)
    data.update(settings)
    component.update(type='SparseVolume', id=identifier(), version=1, data=data)
    scene['entities'].append(node)
    return data


def make_case(baseline,scene,smoke,fire,maps,mode,cast):
    effects=[]
    if mode in ('mix','mixed-lights','moving','package','lamps','walk','cluster'):
        effect=burst('Sheet',maps,[-2.64,1.66,.55],3.26,[.76,.79,.83,1.],'15.5',.1,.3,0.)
        effect['outputs'][0]['sixWayLighting'].update(blendFrames=True,castSmokeShadow=cast,shadowSoftness=.5)
        effects.append(effect)
        for index,(x,y,z,size) in enumerate(((2.15,.53,.55,1.12),(2.34,1.22,.51,1.77),
                (2.99,1.85,.64,1.69),(2.25,2.15,.46,2.09),(3.29,2.58,.71,1.24),(2.75,2.69,.82,1.66))):
            near=puff()
            near['name']=f'Puff {index}'
            near['initialize'][1]['size']['value']=size
            near['initialize'][3].update(minOffset=[x,y,z],maxOffset=[x,y,z])
            near['outputs'][0]['volumetric'].update(castSmokeShadow=cast,extinctionPerMeter=2.6,
                singleScatteringAlbedo=[.61,.65,.71],noiseStrength=1.,noiseScaleMeters=.47+.08*index,
                edgeSoftness=.82)
            effects.append(near)
        instance(scene,smoke,'Plume',y=1.9,size=3.85,playing=mode in ('moving','package'),castSmokeShadow=cast)
        if mode=='package':
            instance(scene,fire,'Fire',x=-.18,y=.73,z=-.52,size=1.55,playing=True,emission=[6.,.65,.03],
                     emissionPower=2.2,extinctionPerMeter=.5,castSmokeShadow=cast)
            for effect in effects:
                effect['initialize'][0]['lifetime'].update(min=150.,max=160.)
        if mode in ('mixed-lights','lamps','cluster'):
            for i,x in enumerate((2.75,-2.9,1.45,-1.4,2.1) if mode=='cluster' else (2.75,-2.9,1.45)):
                local_light(baseline,scene,'PointLight' if i in (0,3) else 'SpotLight')
                node=scene['entities'][-1]
                node['components'][0]['data']['position'][0]=x
                if i not in (0,3):
                    sunlight(node,[-x,-3.16,1.2],2.8,[.46,.67,1.] if i==1 else [1.,.56,.31])
                else:
                    node['components'][1]['data']['intensity']=4.
        if mode=='lamps':
            scene['entities']=[e for e in scene['entities'] if e['name'] not in ('SmokeLeft','Plume')]
            effects=[]
    else:
        # The clip has no particle owner or simulation dependency.
        scene['entities'].pop(2)
        if mode=='fire':
            instance(scene, fire,'Fire',size=3.25,timeSeconds=5.25/24.,emission=[6.,.74,.048],
                     emissionPower=3.2,castSmokeShadow=cast,extinctionPerMeter=1.5)
        elif mode=='pressure':
            for i in range(8):
                instance(scene,fire if i%2 else smoke,'Cloud '+str(i),x=(i%4-1.5)*1.25,
                    z=(i//4-.5)*1.4,timeSeconds=(i*3+.5)/24.,playing=True,
                    playbackRate=(-1. if i%3==0 else 1.),castSmokeShadow=cast,extinctionPerMeter=1.6)
        elif mode=='pair':
            instance(scene,smoke,'First',x=-1.35,timeSeconds=5.2/24.,castSmokeShadow=cast)
            instance(scene,smoke,'Second',x=1.35,timeSeconds=14.1/24.,castSmokeShadow=cast)
        elif mode not in ('clear','glass-clear'):
            instance(scene,smoke,'Smoke',nearMedia=mode=='coarse',castSmokeShadow=cast,
                     playing=mode in ('reverse','stream'),playbackRate=-1. if mode=='reverse' else 1.)
    return effects


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    for k in ('executable','scratch','report','baseline-project','pyro-project'):
        parser.add_argument('--'+k,type=Path,required=True)
    for clip in ('smoke','campfire'):
        parser.add_argument('--'+clip,type=Path,default=Path(__file__).parent/'Volumes'/(clip+'.svt'))
    parser.add_argument('--modes',nargs='+',default=['static'],choices=[
        'static','clear','fire','coarse','pair','mix','mixed-lights','stream','reverse','moving','package',
        'lamps','walk','cluster','pressure','seek','glass','glass-clear','inside','pure'])
    parser.add_argument('--width',type=int,default=640)
    parser.add_argument('--frames',type=int,default=48)
    parser.add_argument('--capture',action='store_true')
    parser.add_argument('--benchmark',action='store_true',help='Capture costs without the Vulkan validation layer')
    parser.add_argument('--no-shadow',action='store_true')
    parser.add_argument('--sun-only',action='store_true')
    parser.add_argument('--animate',action='store_true',help='Advance all three effects in mixed-lights')
    parser.add_argument('--export-project',type=Path,help='Save a fresh playable mixed-lights project')
    args=parser.parse_args()
    if args.export_project and (args.modes!=['mixed-lights'] or args.export_project.exists()):
        parser.error('use --modes mixed-lights and a new project directory')
    if args.animate and args.modes!=['mixed-lights']:
        parser.error('use --animate with --modes mixed-lights')
    report=args.report.resolve()
    report.mkdir(parents=True,exist_ok=False)
    baseline=args.baseline_project.resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix='ForestVolume-',dir=args.scratch,ignore_cleanup_errors=True) as work:
        root=Path(work).resolve()/'Project'
        base,job,project,maps,*_,box,solid=setup(root,baseline,args.pyro_project.resolve(),report,'trial','packed')
        # Neutral, unlit side of a tall receiver keeps the bright plumes below clipping.
        slate=solid('Slate',[.048,.064,.091])
        box('Backdrop',slate,[0,3.,6.2],[30.,9.,.25])
        pane=solid('Glass',[.93,.97,1.])
        glass_path=root/'Assets/Materials/Glass.mat'
        write_json(glass_path,dict(schemaVersion=2,guid=read(glass_path)['guid'],
            shader=dict(guid='67ae9e05-f588-5c38-adfe-d39618b45efe'),textures={},
            parameters=dict(albedo=[.28,.72,.86],transmission=.76,roughness=.08,
                            thickness=.036,alphaCoverage=.78,ior=1.45)))
        box('Pane',pane,[0,1.9,0],[1.14,3.75,.03])
        pane=base['entities'].pop()
        pane['components'][1]['data']['castShadows']=False
        job['previewExposureCompensation']=-1.65
        base['entities'][0]['components'][0]['data']['position']=[0,1.91,-6.45]
        base['entities'][1]['components'][1]['data']['intensity']=10.
        smoke=install(root,args.smoke.resolve(strict=True))
        fire=install(root,args.campfire.resolve(strict=True))
        settings=read(root/project['renderSettings'])
        settings['outputResolution'].update(width=args.width,height=args.width*9//16)
        settings['transparency'].update(enabled=args.capture,captureBudgetMiB=256 if args.width>1920 else 96)
        settings.setdefault('startupResources',{}).setdefault('features',{})['punctualShadows']=True
        if args.sun_only:
            settings['startupResources']['smokeShadows']=dict(pointLights=0,spotLights=0)
        write_json(root/project['renderSettings'],settings)
        write_json(report/'settings.json',settings)
        job.update(saveProfile=True, benchmark=args.benchmark, fixedPreviewDeltaSeconds=1./60., **settings['outputResolution'])
        for mode in args.modes:
            scene=copy.deepcopy(base)
            effects=make_case(baseline,scene,smoke,fire,maps,mode,not args.no_shadow)
            if args.export_project or args.animate:
                scene['settings']['postProcess']['exposure'].update(enableAutoExposure=False,
                    exposureCompensation=job['previewExposureCompensation'])
                for effect in effects:
                    effect['initialize'][0]['lifetime']=dict(mode='Constant',value=600.)
                effects[0]['update'][0]['code']='frame = frac(age * 0.22) * 63; rotation = 0;'
                for node in scene['entities']:
                    if node['name']=='Plume':
                        node['components'][1]['data'].update(playing=True,playbackRate=.58)
            if args.export_project:
                project['projectName']='SmokeVolumeDemo'
                particle=root/'Assets/Particles/Smoke.particle'
                write_json(particle,dict(read(particle),emitters=effects))
                write_json(root/'ForestProject.json',project)
                write_json(root/project['defaultScene'],scene)
                shutil.copytree(root,args.export_project,ignore=shutil.ignore_patterns('room.json','Library'))
            if mode=='pure':
                scene['entities'][-1]['components'][1]['data'].update(source={'guid':fire},
                    extinctionPerMeter=0.,emission=[3.,.42,.06],emissionPower=3.)
            if mode=='inside':
                scene['entities'][0]['components'][0]['data']['position']=[0,2.72,-.18]
            if mode in ('glass','glass-clear'):
                scene['entities'].append(pane)
            if mode=='package':
                path=root/'Assets/Particles/Smoke.particle'
                write_json(path,dict(read(path),emitters=effects))
                write_json(root/project['defaultScene'],scene)
                write_json(report/'package-scene.json',scene)
                packaged(root,args.executable.resolve(strict=True),report,project,args.campfire)
                continue
            dynamic=bool(args.export_project or args.animate) or mode in ('stream','reverse','moving','pressure','walk','cluster','seek','glass','glass-clear')
            last=args.frames-1
            warmup=12 if dynamic else last
            times=sorted({warmup,(warmup+last)//2,last})
            job.update(warmupFrames=warmup,captureFrames=times,
                       keys=[dict(frame=f,offset=[0,0,0],rotation=[0,0,0]) for f in (0,max(1,last-warmup))])
            job.pop('transformKeys',None)
            job.pop('volumeKeys',None)
            job.update(play=mode!='seek',advanceSimulation=mode!='seek')
            if mode=='walk':
                job['keys'][-1]['offset']=[0,.4,6.8]
                job['captureFrames']=np.linspace(warmup,last,13,dtype=int).tolist()
            if mode=='cluster':
                job['transformKeys']=[dict(frame=f,entityGuid=scene['entities'][-2]['id'],
                    position=[float(2.6*np.cos(f*.065)),1.8,float(2.*np.sin(f*.065))]) for f in range(last+1)]
            if mode in ('glass','glass-clear'):
                job['transformKeys']=[dict(frame=f,entityGuid=pane['id'],position=[0,1.9,z])
                    for f,z in ((0,-2.3),(warmup+1,0.),(times[1]+1,2.3))]
            if mode=='seek':
                target=scene['entities'][-1]
                edits=[]
                for i,source_index in enumerate((23,5,17,9,26,3,22,11,28,7,24,4)):
                    component=copy.deepcopy(target['components'][1])
                    component['data']['timeSeconds']=(source_index+.25)/24.
                    edits.append(dict(frame=warmup+1+i,entityGuid=target['id'],component=component))
                edits.append(dict(frame=times[1]+1,entityGuid=target['id'],component=target['components'][1]))
                job['volumeKeys']=edits
            write_json(report/(mode+'-job.json'),job)
            write_json(report/(mode+'-emitters.json'),effects)
            write_json(report/(mode+'-scene.json'),scene)
            probe=any(e['outputs'][0].get('lightingMode')=='SixWayLit' for e in effects)
            images=run(root,args.executable.resolve(strict=True),report,job,project,scene,effects,mode,probe)
            for k,rgb in images.items():
                np.save(report/f'{mode}-{k}.npy',rgb.astype(np.float16))
            rows=read(report/(mode+'-profile.json'))['volumes']
            require(rows and not any(row['corrupt'] for row in rows),'Corrupt volume data')
            last=rows[-1]
            print(mode,last,flush=True)
            count=0 if mode in ('clear','lamps','glass-clear') else 2 if mode=='pair' else 8 if mode=='pressure' else 1
            require(last['coarse' if mode=='coarse' else 'fine']==count and not last['missing'],
                    'Expected SVT representation never reached the GPU')
            if mode=='seek':
                require([rows[k]['first'] for k in times]==[8,4,8],'A stale stream result replaced a seek')
                require(not any(r['missing'] for r in rows[warmup:]),'The volume vanished while seeking')
            if dynamic and mode not in ('walk','cluster','seek','glass','glass-clear'):
                require(len(set(x['first'] for x in rows if x['fine']))>3,'Animation stalled')


if __name__=='__main__':
    main()
