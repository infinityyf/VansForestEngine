"""Small forward-only scene. Input projects are read-only. Each invocation owns one disposable project."""
import argparse
import copy
import hashlib
import math
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

import numpy as np
from PIL import Image

from CreateSixWayRoom import ENGINE, create, identifier, png, read, write_json


def require(condition, reason):
    if not condition:
        raise RuntimeError(reason)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def locate(assets):
    maps=assets/'Textures/Particles/SixWay'
    paths={read(f)['guid']:f.with_suffix('') for f in maps.glob('*.tga.meta')}
    pairs=[]
    for name in ('sixway_gaz_explosion_test','sixway_gaz_loop_test'):
        emitter=read(assets/'Particles'/(name+'.particle'))['emitters'][0]
        renderer=emitter['renderer'] if 'renderer' in emitter else emitter['outputs'][0]
        lighting=renderer['sixWayLighting']
        guids=[lighting[k+'AxesTextureGuid'] for k in ('positive','negative')]
        require([paths[g].name for g in guids]==['TX_Pyro_GazExplosion_A_'+s+'.tga' for s in 'PN'],
                'GUID pair changed')
        require(renderer['spriteSheet']==dict(enabled=True,columns=8,rows=8),'Unexpected source grid')
        pairs.append(guids)
    require(pairs[0]==pairs[1],'Gas sources use different pairs')
    return maps,pairs[0]


def load_pair(folder, root, name, evidence, encoding):
    paths = [folder / (name + '_' + side + '.tga') for side in 'PN']
    ids = []
    channels = []
    usage='linearParticle' if encoding=='linear' else 'particle'
    entry=dict(files=[],grid=[8,8],usage=usage,premultipliedAxes=encoding=='packed')
    masks=[]
    for p in paths:
        meta = p.with_suffix('.tga.meta')
        old = read(meta)
        with Image.open(p) as img:
            require(img.mode == 'RGBA' and img.size == (4096,4096), 'Unexpected atlas format ' + str(p))
            # Sparse read-only channel statistics. Copy the original TGA bytes without resizing.
            pixels=np.asarray(img)
            channels.append(pixels[4::8,4::8].copy())
            masks.append(pixels[:,:,3].copy())
            del pixels
        target = root / 'Assets/Textures' / p.name
        shutil.copyfile(p, target)
        digest = sha(p)
        require(sha(target) == digest, 'Texture copy mismatch')
        entry['files'].append(dict(source=str(p), sha256=digest, metaSHA256=sha(meta), guid=old['guid'],
                                   sourceColorSpace=old['settings'].get('colorSpace')))
        ids.append(old['guid'])
        old['settings'] = dict(usage=usage, generateMipmaps=True, useCompress=False,
                               addressMode='clampToEdge')
        write_json(target.with_suffix('.tga.meta'), old)
    pos, neg = channels
    entry['alphaIdentical'] = bool(np.array_equal(*masks))
    entry['alphaMeansByRow'] = [ch[:,:,3].reshape(8,64,512).mean(axis=(1,2)).round(3).tolist() for ch in channels]
    axis = np.arange(512) % 64
    entry['centerX_R'] = [float(np.average(axis, weights=ch[:,:,0].sum(0))) for ch in channels]
    entry['centerY_G'] = [float(np.average(axis, weights=ch[:,:,1].sum(1))) for ch in channels]
    require(entry['centerX_R'][0]>entry['centerX_R'][1] and entry['centerY_G'][0]<entry['centerY_G'][1],
            'Positive and negative directional channels do not match image axes')
    evidence[name] = entry
    return dict(positiveAxesTextureGuid=ids[0],negativeAxesTextureGuid=ids[1],premultipliedAxes=encoding=='packed')


def burst(name, pair, position, diameter, color, frame, direct, ambient, glow, count=1,
          shift='', spread=0., spin=0.):
    start = [dict(module='InitLifetime', lifetime=dict(mode='RandomBetween', min=4.1,max=4.7)),
             dict(module='InitSize', size=dict(mode='Constant',value=diameter)),
             dict(module='InitColor',color=color),
             dict(module='InitPositionOffset',localCoordinates=False,
                  minOffset=[n-spread for n in position],maxOffset=[n+spread for n in position])]
    code = f'frame = {frame}; rotation = {spin}; ' + shift
    if pair:
        light = dict(pair,lightIntensity=direct,
                     ambientIntensity=ambient,emissiveIntensity=glow,absorptionStrength=0.,
                     lightmapRemapMin=0.,lightmapRemapMax=1.)
        out = dict(type='Billboard', lightingMode='SixWayLit',sixWayLighting=light,
                   renderSortMode='ByDistance', spriteSheet=dict(enabled=True,columns=8,rows=8))
    else:
        out = dict(type='Billboard', lightingMode='UnlitFlipbook',renderSortMode='ByDistance')
    return dict(name=name,backend='GPU',enabled=True,maxParticles=count,
                spawn=dict(type='Burst',bursts=[dict(time=0,count=count,cycles=1,interval=1)]),
                initialize=start,update=[dict(module='GpuExpression',code=code)],outputs=[out])


def sunlight(sun,direction,intensity,color):
    # Rotate the local +Z emission direction away from the sun.
    d=np.array(direction)/np.linalg.norm(direction)
    q=np.array([d[1],-d[0],0.,1-d[2]])
    sun['components'][0]['data']['rotation']=(q/np.linalg.norm(q)).tolist()
    sun['components'][1]['data'].update(intensity=intensity,color=color,sceneDirectScale=1.)


def setup(root, baseline, pyro, report, mode, encoding):
    beauty=mode=='show'
    folder, guids = locate(pyro / 'Assets')
    create(baseline, root, False, 50, True, guids)
    project = read(root / 'ForestProject.json')
    assets = root / 'Assets'
    data = {}
    smoke = load_pair(folder,root,'TXT_Pyro_SmokeLoop_A',data,encoding)
    require(data['TXT_Pyro_SmokeLoop_A']['alphaIdentical'],'Smoke alpha contract changed')
    gas = ground = aerial = None
    if beauty or mode=='asset':
        gas = load_pair(folder,root,'TX_Pyro_GazExplosion_A',data,encoding)
    if beauty:
        ground = load_pair(folder,root,'TX_Pyro_GroundExplosion_A',data,encoding)
        aerial = load_pair(folder,root,'TX_Pyro_AerialBurst',data,encoding)
        require([gas['positiveAxesTextureGuid'],gas['negativeAxesTextureGuid']]==guids and not data['TX_Pyro_GazExplosion_A']['alphaIdentical'],'Unexpected explosion packing')
    write_json(report/'sources.json',data)
    settings = read(root/project['renderSettings'])
    w,h = (1280,720) if beauty else (640,360)
    settings['outputResolution'].update(width=w,height=h)
    settings['transparency']['enabled']=False
    write_json(root/project['renderSettings'],settings)
    scene = read(root/project['defaultScene'])
    entities = {e['name']:e for e in scene['entities']}
    sun=entities['TestSun']
    camera=scene['entities'][0]
    cloud=entities['SmokeLeft']
    scene['entities']=[camera,sun,cloud]
    cloud['components'][0]['data']['position']=[0,0,0]
    camera['components'][0]['data']['position']=[0,1.62,-5.5]
    camera['components'][1]['data']['fov']=47.
    sunlight(sun,[.72,.57,-.39],13.,[1.,.89,.74])
    env=scene['settings']['environment']
    atmosphere=read(baseline/read(baseline/'ForestProject.json')['defaultScene'])['settings']['environment']['physicalAtmosphere']
    body=copy.deepcopy(atmosphere['celestialBodies'][0])
    body['lightEntityId']=sun['id']
    env['physicalAtmosphere'].update(enabled=True,celestialBodies=[body])
    env['skyLighting'].update(enabled=True,intensity=1.)
    env['skyLighting']['capture']['referencePosition']=[0.,1.6,0.]
    env['heightFog']['enabled']=False
    env['volumetricClouds']['enabled']=False
    gi=scene['settings']['globalIllumination']
    gi['ambientSkyCache']['enabled']=False
    gi['regions'][0].update(gridDimensions=[16,10,24],probeSpacing=.8,volumeFadeDistance=.35,raysPerProbe=100)
    gi['placement'].update(maxProbeUpdatesPerFrame=128,maxRaysPerFrame=32768)
    gi['world'].update(coverageDistance=28,maxBricks=1024,bricksPerFrame=96)
    post=scene['settings']['postProcess']
    post['bloom'].update(enable=beauty,intensity=.075,threshold=1.2)
    for key in ('dof','filmGrain','motionBlur','chromaticAberration','vignette'):
        if key in post: post[key]['enable']=False
    config=read(root/'room.json')
    config.update(width=w,height=h,previewExposureCompensation=-1.,verifyParticleStreams=True,
                  warmupFrames=47,captureFrames=[47],expectedParticleGI=True)
    def solid(name,rgb):
        path=assets/'Materials'/(name+'.mat')
        guid=identifier()
        # Opaque control geometry only. No generated image is used on a particle.
        texture=assets/'Textures'/(name+'.png')
        def srgb(c):
            return round(255*(12.92*c if c<.0031308 else 1.055*c**(1/2.4)-.055))
        png(texture,tuple(srgb(c) for c in rgb)+(255,))
        spec=read(assets/'Textures/Red.png.meta')
        spec['guid']=identifier()
        write_json(texture.with_suffix('.png.meta'),spec)
        textures=dict(BaseMap={'guid':spec['guid']})
        params=dict(albedo=[1.,1.,1.],metallic=0.,roughness=.85,ao=1.)
        if name=='Glow':
            textures['EmissionMap']=textures['BaseMap']
            params['emissive_intensity']=3.
        write_json(path,dict(schemaVersion=2,guid=guid,
                            shader=dict(guid='b1f770e9-f20c-5e2e-88b0-35181b29f752' if name=='Glow' else '174db234-e121-565f-9639-c976e9427e87'),
                            parameters=params,textures=textures))
        write_json(path.with_suffix('.mat.meta'),dict(guid=guid,importer='MaterialImporter',version=1,settings={}))
        return guid
    def box(name,mat,pos,scale,yaw=0.):
        node=copy.deepcopy(entities['Backdrop'])
        node.update(id=identifier(),name=name)
        transform,mesh=node['components']
        transform['id'],mesh['id']=identifier(),identifier()
        transform['data'].update(position=pos,scale=[v*.5 for v in scale],rotation=[0,math.sin(yaw/2),0,math.cos(yaw/2)])
        mesh['data'].update(castShadows=True,receiveShadows=True,model={'guid':project['runtimeAssetBindings']['cube']},
            materialOverrides={'default':{'guid':mat}},submeshMaterialOverrides={'0':{'guid':mat}})
        scene['entities'].append(node)
    slab=solid('Slab',[.22,.24,.265])
    box('Floor',slab,[0,-.16,2],[24,.3,24])
    return scene,config,project,smoke,gas,ground,aerial,box,solid


def run(root,exe,report,job,project,scene,effects,label,probe=True,diagnostic=0):
    path=root/'Assets/Particles/Smoke.particle'
    asset=read(path)
    # Each editor scene component owns one control particle with an independent clock.
    asset['emitters']=effects[:1] if 'particlePreview' in job else effects
    if effects: write_json(path,asset)
    write_json(root/project['defaultScene'],scene)
    config=copy.deepcopy(job)
    out=root/label
    surfaces=[e for e in effects if e['outputs'][0]['type'] not in ('Light','Volume')]
    lights=sum(e['outputs'][0]['type']=='Light' for e in effects)
    config.update(output=out.as_posix(),expectedSurfaceInstances=sum(e['maxParticles'] for e in surfaces),
                  expectedParticleGI=probe,particleLightingView=diagnostic)
    preview=config.get('particlePreview')
    if label=='trim':
        config.update(expectedSurfaceInstances=1,maxSurfaceInstances=2)
    if config.get('stressIdle'):
        config['maxSurfaceInstances']=config['expectedSurfaceInstances']
        config['expectedSurfaceInstances']=0
    if preview or config.get('stressIdle'): config.pop('expectedParticleGI')
    if not probe: config.pop('expectedClipmapWorld',None)
    write_json(root/'job.json',config)
    env=dict(os.environ)
    if job.get('benchmark',False):
        env.pop('VK_INSTANCE_LAYERS',None)
    else:
        env['VK_INSTANCE_LAYERS']='VK_LAYER_KHRONOS_validation'
    result=subprocess.run([exe,'--gi-receiver-motion-editor',root,root/'job.json'],cwd=ENGINE,env=env,
                          stdout=subprocess.PIPE,stderr=subprocess.STDOUT,timeout=360)
    log=result.stdout.decode('utf8','replace')
    errors=[s for s in log.splitlines() if 'VUID-' in s or 'Validation Error' in s or '[ERROR]' in s]
    if errors or result.returncode:
        (report/(label+'.log')).write_text(log,encoding='utf8')
        raise RuntimeError(f'{label} returned {result.returncode} '+str(errors[:3]))
    if job.get('residencyCheck'):
        profile=read(out/'run.json')
        stats=[row for row in profile['timings'] if row['frame']>=20]
        heaps=[row['allocations'] for row in profile['volumes'][20:]]
        require(len(stats)>20 and heaps,'Missing frame or VMA measurements')
        gpu=lambda k:[row['scopes'].get(k,0.) for row in stats]
        metrics={'frameUs':[row['gpuUs'] for row in stats], 'transparentUs':gpu('Transparent PostProcess Pass'),
                 'shadowUs':gpu('Smoke Moments'),'arrayUs':gpu('Particle Frame Array'),
                 'cpuPrepareUs':[row['cpuScopes'].get('Particle::PrepareSurfaceDraws',0.) for row in stats]}
        write_json(report/(label+'-cost.json'),dict(samples=len(stats),deviceVmaBytes=[min(heaps),max(heaps)],
            runtime=sha(exe),validation=not job.get('benchmark'),
            microseconds={k:np.percentile(series,[50,95,100]).tolist() for k,series in metrics.items()},
            activeArrayFrames=sum(t>0 for t in metrics['arrayUs']),
            firstScopes=[k for k in stats[0]['cpuScopes'] if 'article' in k],
            diagnostics=[line for line in log.splitlines() if '[ParticleAtlas]' in line]))
    elif job.get('saveProfile'):
        (report/(label+'.log')).write_text(log,encoding='utf8')
        write_json(report/(label+'-profile.json'),read(out/'run.json'))
    if config.get('testParticleShaderReload'):
        lines=[s for s in log.splitlines() if '[ParticleReload]' in s]
        require(len(lines)==2,'Missing live shader evidence')
        (report/'binary.log').write_text('\n'.join(lines),encoding='utf8')
    if not (report/'shaders.json').exists():
        compiled=[s.split('[ShaderArtifact] ')[-1] for s in log.splitlines() if '[ShaderArtifact]' in s and "'ParticleSixWay" in s]
        folder=ENGINE/'EngineAssets/Shaders/ParticleSixWay'
        write_json(report/'shaders.json',dict(artifacts=compiled,sources={p.name:sha(p) for p in folder.glob('*.glsl')}))
    images={}
    for frame in config['captureFrames']:
        folder=out/str(frame)
        meta=read(folder/'capture.json')
        info=meta['images']['sceneColor']
        name=f'{label}-{frame}'
        p=meta['particles']
        scene_points=sum(c['type']=='PointLight' and c.get('enabled',True)
                         for e in scene['entities'] for c in e['components'])
        require(p['pointLights']==scene_points+lights,'Unexpected scene and particle light count')
        solo=preview and frame<config['releasePreviewFrame']
        idle=frame in config.get('stressIdle',[])
        active=[] if idle else preview['emitters'] if solo else surfaces
        if idle:
            require(p['allocatedBytes']==p['gpuPoints']==p['poolSlots']==p['instances']==0,
                    'Idle particle buffers were retained '+name)
        if label=='trim' and frame>=60: active=active[:1]
        lit=any(o['lightingMode']=='MeshLit' or (o['lightingMode']=='SixWayLit' and
                o['sixWayLighting']['ambientIntensity']>0) for e in active for o in e['outputs'])
        require(lit==p['usesProbeLighting'],'Wrong material GI variant')
        require(p['indirectDraws']==len(active)==p['verifiedCommands'],'Missing draws in '+name)
        require(p['verifiedInstances']+p['verifiedCulled']==p['instances'],'Missing verified instances in '+name)
        if label in ('six','yard','dielectric','metal','rough') and len(active)>1:
            require(p['savedDispatches']>0 and p['simulationDispatches']<len(active),
                    'Small emitter dispatches not grouped '+name)
        if label=='force':
            require(p['residentFieldSlots']==p['fieldSlots']==2049 and p['birthUploadBytes']==0,'Missing resident force state')
        if config.get('particleOffscreenSplit'):
            require(0<p['verifiedInstances']<p['instances'] and not p['cpuExpandedPoints'],'GPU culling did not run')
        with Image.open(folder/'display.ppm') as img:
            img.save(report/(name+'.png'))
        data=np.fromfile(folder/'sceneColor.bin',dtype={'float16':'<f2','float32':'<f4'}[info['dtype']])
        rgb=data.reshape(info['height'],info['width'],4)[:,:,:3].astype(np.float32)
        require(np.isfinite(rgb).all(),'Nonfinite color')
        # Drop raw captures as soon as the measurement owns a copy.
        for raw in folder.glob('*.bin'):
            raw.unlink()
        (folder/'display.ppm').unlink()
        if not config.get('stressIdle'): images[frame]=rgb
        h,w=rgb.shape[:2]
        mean=rgb[h//2-36:h//2+36,w//2-36:w//2+36].mean(axis=(0,1),dtype=np.float64).tolist()
        summary=dict(particles=p,frame=frame,linearCenter=mean,validationErrors=None if job.get('benchmark') else 0,
                     sky=rgb[5:25,5:25].mean((0,1)).tolist())
        if job.get('residencyCheck'):
            summary.update(hdrSHA256=hashlib.sha256(rgb.tobytes()).hexdigest(),
                           displaySHA256=sha(report/(name+'.png')))
        write_json(report/(name+'.json'),summary)
        print(name,p['instances'],mean,summary['sky'],flush=True)
    return images


def main():
    parser=argparse.ArgumentParser()
    for arg in ('baseline-project','pyro-project','executable','report','scratch'):
        parser.add_argument('--'+arg,type=Path,required=True)
    parser.add_argument('--mode',choices=['trial','lights','show','occlusion','editor','shadow','profile','bounce','asset','encoding','angles','reload','package','cull','force','live','stress','surfaces','sheets','styled','trim'],default='trial')
    parser.add_argument('--residency-check',action='store_true',help='Collect device memory, steady timings and exact HDR/display hashes')
    parser.add_argument('--benchmark',action='store_true',help='Disable validation for timing only')
    parser.add_argument('--encoding',choices=['packed','srgb','linear'],default='packed')
    parser.add_argument('--stress-cycles',type=int,default=18,help='Number of two-second burst/release cycles (2-120)')
    args=parser.parse_args()
    if not 2<=args.stress_cycles<=120: parser.error('--stress-cycles must be between 2 and 120')
    report=args.report.resolve()
    report.mkdir(parents=True,exist_ok=False)
    with tempfile.TemporaryDirectory(prefix='PyroSixWay-',dir=args.scratch) as tmp:
        root=Path(tmp).resolve()/'Project'
        scene,config,project,smoke,gas,ground,aerial,box,solid=setup(
            root,args.baseline_project.resolve(),args.pyro_project.resolve(),report,args.mode,args.encoding)
        exe=args.executable.resolve(strict=True)
        if args.residency_check:
            config.update(residencyCheck=True,saveProfile=True,benchmark=args.benchmark)
        elif args.benchmark:
            parser.error('--benchmark requires --residency-check')
        if args.mode=='show':
            showcase(root,exe,report,config,project,scene,smoke,gas,ground,aerial,box,solid)
        elif args.mode=='trim':
            # Two phases separated by 32 force the whole 64-frame sheet.
            # Only the first emitter survives and continues using the same pair.
            config.update(saveProfile=True,residencyCheck=True,fixedPreviewDeltaSeconds=1/30,
                          warmupFrames=12,captureFrames=[12,60,230,305],
                          keys=[dict(frame=f,offset=[0,0,0],rotation=[0,0,0]) for f in (0,293)])
            effects=[]
            for i,(phase,life) in enumerate([('15.5',18.),('47.5',1.)]):
                e=burst('Resident '+str(i),smoke,[(i-.5)*2.5,1.6,0.],3.,[.62,.72,.85,.9],phase,.15,.7,0.)
                e['initialize'][0]['lifetime'].update(min=life,max=life+.05)
                e['outputs'][0]['sixWayLighting'].update(blendFrames=True,castSmokeShadow=True)
                effects.append(e)
            images=run(root,exe,report,config,project,scene,effects,'trim')
            usage=[r['allocations'] for r in read(root/'trim/run.json')['volumes']]
            released=min(usage[60:220])-max(usage[-12:])
            delta=float(np.abs(images[230]-images[305]).mean())
            write_json(report/'trim.json',dict(releasedBytes=released,meanHDRChange=delta,
                before=min(usage[60:220]),after=max(usage[-12:])))
            require(released>300*1048576 and delta<.002,'Quiet sheet retained too many layers or changed appearance')
        elif args.mode=='sheets':
            # Different phases on a shared sheet. Cover sparse reuse, wrap, repeated
            # eviction and late growth when phases that alias a slot coexist.
            config.update(saveProfile=True,residencyCheck=True,fixedPreviewDeltaSeconds=1/30,
                          warmupFrames=12,captureFrames=[12,30,47,65,81,95,110],
                          keys=[dict(frame=f,offset=[0,0,0],rotation=[0,0,0]) for f in (0,98)])
            effects=[]
            for i,clock in enumerate(['age*24+53.5','age*24+55.5','age*28+54.5']):
                e=burst('Sheet '+str(i),smoke,[(i-1)*1.85,1.63,0.],2.9,[.58,.67,.85,.9],clock,.15,.7,0.)
                e['outputs'][0]['sixWayLighting'].update(blendFrames=True,castSmokeShadow=True)
                effects.append(e)
            run(root,exe,report,config,project,scene,effects,'sheets')
        elif args.mode=='surfaces':
            surfaces_test(root,exe,report,config,project,scene,smoke)
        elif args.mode in ('stress','styled'):
            stress(root,exe,report,config,project,scene,smoke,args.stress_cycles,args.mode=='styled')
        elif args.mode=='force':
            e=burst('Vortex',smoke,[0.,1.64,0.],.32,[.95,.84,.73,.62],'age * 17 + seed * 16',
                    .16,.47,0.,2049,'rotation=age+seed; color.g += abs(velocity.x)*.05;',.96)
            e['update'].insert(0,dict(module='GpuForceField',center=[0,1.64,0],axis=[.15,.2,.95],
                                      radius=2.8,drag=1.6,attraction=6.,vortex=8.,turbulence=1.2,duration=2.))
            config.update(warmupFrames=12,captureFrames=[12,32,62,128],
                          keys=[dict(frame=f,offset=[0,0,0],rotation=[0,0,0]) for f in (0,116)])
            run(root,exe,report,config,project,scene,[e],'force')
        elif args.mode=='cull':
            effects=[]
            # Cover zero, partial and full workgroups, with both orderings.
            for i,(count,x) in enumerate([(257,-1.2),(257,1.2),(257,40.),(128,-1.),(128,1.),(128,40.),(128,0.)]):
                shift='position.x += (seed*2-frac(seed*2))*40;' if i in (0,1,3,4) else ''
                e=burst('Cull '+str(i),smoke,[x,1.64,0],.25,[1,1,1,.5],'15',.12,.2,0.,count,shift,.8)
                if i in (1,4):
                    e['outputs'][0]['renderSortMode']='None'
                    e['initialize'][0]['lifetime']=dict(mode='Constant',value=5.)
                effects.append(e)
            config['particleOffscreenSplit']=True
            run(root,exe,report,config,project,scene,effects,'cull')
        elif args.mode in ('reload','package'):
            material_test(root,exe,report,config,project,scene,smoke,args.mode)
        elif args.mode in ('editor','live'):
            editor(root,exe,report,config,project,scene,smoke,args.mode=='live')
        elif args.mode=='asset':
            asset_trial(root,exe,report,config,project,scene,gas,args.pyro_project.resolve()/'Assets/Particles/sixway_gaz_explosion_test.particle')
        elif args.mode=='encoding':
            compare_encoding(root,exe,report,config,project,scene,smoke)
        elif args.mode=='bounce':
            bounce(root,exe,report,config,project,scene,smoke,box,solid)
        elif args.mode=='profile':
            profile(root,exe,report,config,project,scene,smoke)
        elif args.mode=='angles':
            sweep(root,exe,report,config,project,scene,smoke)
        elif args.mode=='shadow':
            shadows(root,exe,report,config,project,scene,smoke,box,solid)
        elif args.mode=='occlusion':
            occlusion(root,exe,report,config,project,scene,smoke,box,solid)
        else:
            lighting(root,exe,report,config,project,scene,smoke,args.mode=='trial')


def surfaces_test(root,exe,report,config,project,scene,smoke):
    from RunSixWayRoom import fixture_mesh
    config.update(previewExposureCompensation=-1.65)
    mesh=burst('Folded mesh',None,[1.55,1.62,0.],2.6,[.048,.108,.21,.97],'0',0.,0.,0.)
    mesh['outputs'][0].update(type='Mesh',meshGuid=fixture_mesh(root),lightingMode='MeshLit')
    custom=material_cloud(root,smoke,extra_maps=True)(-1.55,True)
    out=custom['outputs'][0]
    out.pop('textureGuid')
    params=out['projectShader']
    params['parameters']['gain']=1.35
    images=[]
    for name in ('lit','swapped','relit','unlit','dielectric','metal','rough'):
        if name in ('dielectric','metal','rough'):
            mesh['outputs'][0].update(lightingMode='MeshLit',meshPbr=True,
                meshMetallic=0. if name=='dielectric' else 1.,meshRoughness=.93 if name=='rough' else .18)
        if name=='relit':
            sunlight(scene['entities'][1],[-.85,.08,-.52],13.,[1.,.89,.74])
        if name=='swapped':
            params['detailGuid'],params['maskGuid']=params['maskGuid'],params['detailGuid']
        if name=='unlit':
            mesh['outputs'][0]['lightingMode']='UnlitFlipbook'
        cfg=dict(config)
        if name=='unlit':
            # Keep world probes enabled in the scene, while the material opts out.
            cfg.pop('expectedClipmapWorld',None)
        images.append(run(root,exe,report,cfg,project,scene,[mesh,custom],name,name!='unlit')[47])
    lit,swapped,relit,unlit,dielectric,metal,rough=images
    def mesh_difference(a,b):
        return float(np.abs(a[190:253,166:231]-b[190:253,166:231]).mean())
    metalDelta=mesh_difference(dielectric,metal)
    roughnessDelta=mesh_difference(metal,rough)
    delta=np.abs(lit-swapped).mean(2)
    shading=np.abs(relit-unlit).mean(2)
    # Interior of the folded faces only. Exclude the sky and the other emitter.
    lightDelta=float(np.abs(relit[190:253,166:231]-swapped[190:253,166:231]).mean())
    a=int((delta[80:280,333:535]>.01).sum())
    b=int((shading[80:280,105:300]>.05).sum())
    write_json(report/'surfaces.json',dict(changedDetailTexels=a,changedLitPixels=b,meshLightDelta=lightDelta,
        metalDelta=metalDelta,roughnessDelta=roughnessDelta))
    require(min(metalDelta,roughnessDelta)>.0001,'PBR parameter had no visible effect on the mesh')
    require(a>300 and b>300 and lightDelta>.01,'Extra texture or mesh lighting did not change its receiver')


def stress(root,exe,report,config,project,scene,smoke,cycles,styled):
    # Burst, recycle a partially expired page, then let every frame slot go idle.
    smokeFX=burst('Turbulent smoke',smoke,[0,1.7,0],.18,[.89,.85,.78,.4],'age*22+seed*17',
                  .16,.48,0.,4097,'rotation=age+seed;',1.25)
    smokeFX['update'].insert(0,dict(module='GpuForceField',center=[0,1.7,0],axis=[.2,.1,1],radius=3,
                                    drag=2.,attraction=5.,vortex=9.,turbulence=1.8))
    sparks=burst('Sparks',None,[0.,1.6,0.],.014,[3,.85,.06,1],'0',0.,0.,0.,12289,
                 'position.x += sin(seed*6)*age*4; position.y += seed*age*3-age*age*2; position.z += age*seed;',.6)
    sparks['outputs'][0]['renderSortMode']='None'
    if styled:
        # Retain a second, plain emitter in the same birth buffer. A bad tail
        # stride or stale remap after compaction then breaks the second stream.
        smokeFX['update'][-1]['code']='frame = frac(age * 0.22) * 63; rotation += seed;'
        smokeFX['outputs'][0]['sixWayLighting'].update(castSmokeShadow=True, blendFrames=True)
        smokeFX['update'][0:0]=[
            dict(module='UpdateRotationOverLifetime',angularVelocity=dict(mode='RandomBetween',min=-140.,max=230.)),
            dict(module='UpdateAlphaFade',fadeIn=dict(enabled=True,durationMin=.04,durationMax=.67),
                 fadeOut=dict(enabled=True,durationMin=.07,durationMax=.31))]
    for effect in (smokeFX,sparks):
        effect['initialize'][0]['lifetime'].update(min=.72,max=1.36)
        effect['spawn']['bursts'][0].update(cycles=cycles,interval=2.)
    # Bound raw capture storage even during a long soak. Keep both ends.
    checkpoints=np.linspace(0,cycles-1,num=min(cycles,18),dtype=int).tolist()
    active=[60*i+12 for i in checkpoints]
    partial=[i+22 for i in active]
    idle=[i+40 for i in active]
    config.update(fixedPreviewDeltaSeconds=1/30,warmupFrames=12,stressIdle=idle,
                  keys=[dict(frame=f,offset=[0.,0.,0.],rotation=[0.,0.,0.]) for f in (0,cycles*60-13)],
                  captureFrames=sorted(active+partial+idle))
    run(root,exe,report,config,project,scene,[smokeFX,sparks],'stress')
    rows=[]
    for frame in config['captureFrames']:
        path=report/f'stress-{frame}'
        p=read(path.with_suffix('.json'))['particles']
        require(not p['cpuExpandedPoints'],'Stress test used a CPU fallback')
        if frame in active:
            require(p['verifiedInstances']==16386 and p['residentFieldSlots']==4097 and not p['birthUploadBytes'],
                    'Full burst did not stay resident')
        elif frame in partial:
            require(0<p['instances']<16386 and not p['unsupported'],'Expected partial expiration')
        rows.append(dict(frame=frame,**{k:p[k] for k in ('instances','verifiedInstances','verifiedCulled',
                         'maxAttributeError','verifiedCommands','allocatedBytes','birthUploadBytes','fieldSlots','residentFieldSlots')}))
        if frame not in [active[0],partial[-1],idle[-1]]:
            path.with_suffix('.png').unlink()
        path.with_suffix('.json').unlink()
    peaks=[r['allocatedBytes'] for r in rows if r['frame'] in active]
    require(max(peaks)==min(peaks),'Repeated active allocation size grew across cycles')
    timings=read(root/'stress/run.json')['timings']
    gpu=[t['scopes']['Particle Batch'] for t in timings if 'Particle Batch' in t['scopes']]
    write_json(report/'stress.json',dict(cycles=cycles,styled=styled,frames=cycles*60,sampledCycles=checkpoints,rows=rows,samples=len(gpu),
               gpuBatchMicroseconds=np.percentile(gpu,[50,95]).tolist() if gpu else [],validationErrors=0))


def showcase(root,exe,report,config,project,scene,smoke,gas,ground,aerial,box,solid):
    # A handful of low-poly baffles establish scale and catch sunlight in the test yard.
    concrete=solid('Concrete',[.23,.245,.25])
    graphite=solid('Graphite',[.052,.074,.09])
    brass=solid('Ochre',[.8,.31,.055])
    steel=solid('Steel',[.13,.16,.185])
    deck=solid('Deck',[.112,.127,.14])
    box('Apron',deck,[0,-.09,4],[65,.18,74])
    for x in [-3.4,3.4]:
        box('Paint',brass,[x,.002,-3.1],[.052,.004,6.2])
    for z in (-3.,-1.55,-.1,1.35,2.8,4.25,5.7):
        box('Expansion joint',graphite,[0,.002,z],[24,.003,.021])
    for x in range(-6,7):
        box('Joint',graphite,[x*1.68,.002,0],[.018,.004,18])
    for x in (-2.55,2.55):
        for i in range(9):
            box('Dash',brass,[x,.006,-3.4+.36*i],[.17,.005,.043],.32)
    for i in range(-7,8):
        x=i*1.85
        box('Barrier',concrete,[x,.55,6.9],[1.82,1.1,.53])
        box('Rim',steel,[x,1.11,6.9],[1.83,.05,.56])
        if abs(i)%2==1: box('Survey',brass,[x,.9,6.62],[.35,.08,.025])
    for side in [-1,1]:
        for i in range(5):
            x=side*(4.25+i*.82)
            box('Utility block',steel,[x,.53,1.7+i*.69],[.74,1.06,1.2])
            box('Insulation',graphite,[x,.56,1.08+i*.69],[.68,.94,.08])
            box('Edge',brass,[x,.92,1.03+i*.69],[.7,.047,.036])
        for i in range(3):
            x=side*(6.6+i*1.55)
            height=(3.6-.42*i) if side==1 else (1.7+.81*i)
            box('Plant',steel,[x,height/2,10.6],[1.53,height,4])
            box('Cap',graphite,[x,height,10.6],[1.58,.15,4.1])
            for j in range(3):
                box('Louver',graphite,[x,height-.5-.15*j,8.58],[1.28,.085,.12])
        for i in range(4):
            x=side*(10+i*2.9)
            top=1.5+1.35*(i%3)
            box('Far shed',concrete,[x,top/2,20.],[4.1,top,4])
    for x,h in [(-8,6.5),(-8.7,6.0),(11.,5.6)]:
        box('Stack',steel,[x,h/2,14],[.38,h,.38])
        box('Stack band',brass,[x,h-.43,14],[.4,.38,.4])
        box('Stack top',graphite,[x,h,14],[.46,.17,.46])
    scene['entities'][0]['components'][0]['data']['position']=[0,1.57,-5.5]
    sun=scene['entities'][1]
    sunlight(sun,[.86,.46,.25],11.,[1.,.88,.71])
    env=scene['settings']['environment']
    env['volumetricClouds'].update(enabled=True,coverage=.32)
    post=scene['settings']['postProcess']
    post['general']['enabled']=True
    post['bloom'].update(enable=True,intensity=.105,threshold=.9)
    post['motionBlur']['enable']=False
    config.update(previewExposureCompensation=-1.45, warmupFrames=35, captureFrames=[35,54,79,109],
                  keys=[dict(frame=i,offset=[0.,0.,0.],rotation=[0.,0.,0.]) for i in (0,74)])
    effects=[]
    def add(name,pair,x,y,z,size,tint,clock,glow=0.,count=1,shift='',spread=0.,rotation=0.,direct=.115,ambient=.51):
        effects.append(burst(name,pair,[x,y,z],size,tint,clock,direct,ambient,glow,count,shift,spread,rotation))
    add('Distant smoke',smoke, .2,1.77,1.55,4.25,[.27,.285,.32,.97],'age * 14 + 4',
        count=3,shift='position.x += (seed - 0.5) * 1.6 - age * 0.28; position.y += age * 0.56; rotation = seed * 0.54 - 0.27;',spread=.4)
    add('Vent',smoke,2.64,1.34,.65,3.22,[.76,.805,.88,.93],'age * 18 + 9',
        count=3,shift='position.x += seed * 0.35; position.y += age * 0.31; rotation = seed * 0.26;',spread=.22)
    add('Impact',aerial,-2.55,1.62,.8,3.9,[.78,.48,.295,1.],'age * 19 - 5',8.55,rotation=-.4)
    add('Main smoke',ground,0.,1.78,.12,4.93,[.32,.28,.245,1.],'age * 21',3.2)
    add('Flame',gas,.06,1.69,-.21,3.44,[1.,.265,.043,1.],'age * 22 - 6',5.25,rotation=-.1)
    add('Low flame',gas,-.63,.599,-.52,1.33,[1.,.255,.034,1.],'age * 19 + 1',5.5,rotation=.36)
    add('Embers',None,0.,.28,-.48,.019,[15.,4.25,.27,1.],'0',count=460,spread=.32,
        shift='position.x += sin(seed * 71) * (0.45 + seed * 2.45) * age; position.y += (1.7 + frac(seed * 233) * 4) * age - 2.36 * age * age; position.z += cos(seed * 71) * age * 0.36; size *= (0.3 + seed * 0.79) * saturate(1.55 - age); color.a = saturate(1.5 - t * 3.7); rotation = seed * 6;')
    def lamp(name,position,power,radius):
        light=burst(name,None,position,1.,[1.,1.,1.,1.],'0',0.,0.,0.)
        light['backend']='CPU'
        light['initialize'][0]['lifetime']=dict(mode='Constant',value=2.65)
        stops=[dict(t=t,color=[1.,.205,.039,f]) for t,f in [(0.,.1),(.17,1.),(.38,.85),(.56,.52),(.76,.04),(1.,0.)]]
        light['update']=[dict(module='UpdateColorOverLifetime',gradient=dict(stops=stops))]
        light['outputs']=[dict(type='Light',light=dict(radius=radius,intensity=power,limit=1))]
        effects.append(light)
    lamp('Ignition light',[0.,.81,-.68],48.,4.3)
    lamp('Secondary light',[-2.51,1.48,.7],27.,3.9)
    run(root,exe,report,config,project,scene,effects,'yard')


def material_cloud(root,smoke,extra_maps=False):
    from RunSixWayRoom import install_tinted_shader
    shader=dict(parameters=dict(gain=.15,tint=[.18,.64,1.],edge=[.55,.2,.93]))
    if extra_maps:
        shader['parameters'].update(scale=.75,bias=.125)
        shader.update(detailGuid=smoke['positiveAxesTextureGuid'],maskGuid=smoke['negativeAxesTextureGuid'])
    install_tinted_shader(root,shader)

    def cloud(x,custom):
        effect=burst('Preview smoke',smoke,[x,1.64,0],3.4,[1,1,1,1],'15',.12,.2,0.)
        if custom:
            output=effect['outputs'][0]
            output.pop('sixWayLighting')
            output.update(lightingMode='ProjectGLSL',textureGuid=smoke['positiveAxesTextureGuid'],projectShader=shader)
        return effect

    return cloud


def packaged(root,exe,report,project,volume=None):
    binary=exe.parent
    artifacts=(root/project['assetDatabase']['importedArtifactRoot']).resolve()
    require(root in artifacts.parents,'Packages must stay inside the temporary project')
    def execute(command,cwd,label,env=None):
        result=subprocess.run(command,cwd=cwd,env=env,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,timeout=420)
        text=result.stdout.decode('utf8','replace')
        (report/(label+'.log')).write_text(text,encoding='utf8')
        require(result.returncode==0 and '[ERROR]' not in text and 'VUID-' not in text and 'Validation Error' not in text,
                label+' failed '+str(result.returncode)+' '+text[-450:])
        return text

    execute([binary/'ForestPackageTool.exe','--project',root,'--engine-root',ENGINE,'--binary-dir',binary,
             '--no-overwrite'],ENGINE,'package')
    manifest,=(root/'Builds/Windows').glob('*/Content/ForestPackage.json')
    frozen,=artifacts.rglob('Content/ForestPackage.json')
    content=manifest.parent
    archive=content/read(manifest)['contentArchive']
    info=read(manifest)
    with archive.open('rb') as data:
        data.seek(-8,2)
        require(int.from_bytes(data.read(8),'little')==info['archiveIndexHash'],'Wrong archive index')
    require(info['scene']==project['defaultScene'] and dict(info,archiveIndexHash=0)==read(frozen),'Manifest mismatch')
    require((frozen.parent/info['shaderArtifacts']).is_dir(),'Missing compiled shader directory')
    for entry in (info['scene'],info['resourcePlan']):
        require((frozen.parent/entry).is_file(),'Missing package entry '+entry)
    # --io-package requires a multi-block (>2 MiB) entry. Read a real cooked atlas.
    large=sorted((p for p in frozen.parent.rglob('*') if p.is_file() and p.stat().st_size>2*1024*1024),
                 key=lambda p:p.stat().st_size,reverse=True)
    require(large,'Missing packed atlas')
    candidate=large[0] if volume is None else next(p for p in large
        if p.stat().st_size==volume.stat().st_size and sha(p)==sha(volume))
    entry=candidate.relative_to(frozen.parent).as_posix()
    execute([exe,'--io-package',archive,entry,candidate],root,'verify')
    package=content.parent
    profile=root/'profile'
    env={k:v for k,v in os.environ.items() if not k.startswith('FORESTENGINE_')}
    env.update(VK_INSTANCE_LAYERS='VK_LAYER_KHRONOS_validation',FORESTENGINE_GPU_PROFILE_DUMP_DIR=str(profile),
               FORESTENGINE_GPU_PROFILE_FIXED_WINDOW='1',FORESTENGINE_GPU_PROFILE_MEASUREMENT_FRAMES='48',
               FORESTENGINE_GPU_PROFILE_CAPTURE_DISPLAY='1',FORESTENGINE_GPU_PROFILE_EXIT_AFTER_DUMP='1')
    launcher=package/'Binaries/Windows/ForestGameLauncher.exe'
    runtime=launcher.parent/'ForestRuntime.dll'
    log=execute([launcher,'--width','640','--height','360','--max-frames','10000'],package,'runtime',env)
    require('Runtime handoff reached render-loop stage.' in log and 'allocations=0 allocBytes=0' in log,
            'Runtime failed to render or leaked device allocations')
    shutil.copyfile(profile/'final_display.png',report/'packaged.png')
    trace=(profile/'profiler_trace.json').read_text(encoding='utf8')
    require('Warmup finished' in log and 'Particle Batch' in trace,
            'Missing measured GPU particle dispatch in standalone player')
    if volume is not None:
        require('SVT Lighting' in trace and 'Smoke Moments' in trace and '[SVT]' not in log,
                'Packaged smoke or SVT lighting is missing')
        write_json(report/'volume-package.json',dict(path=entry,sha256=sha(candidate),bytes=candidate.stat().st_size,
                   moments=trace.count('Smoke Moments'),lighting=trace.count('SVT Lighting'),uploads=trace.count('SVT Upload')))
    write_json(report/'packaged.json',dict(archiveBytes=archive.stat().st_size,runtime=sha(runtime),verifiedEntry=entry,
               batchSamples=trace.count('Particle Batch'),validationErrors=0,remainingAllocations=0))


def material_test(root,exe,report,config,project,scene,smoke,mode):
    cloud=material_cloud(root,smoke,extra_maps=True)
    effects=[cloud(1.72,False),cloud(-1.72,True)]
    for effect in effects:
        effect['name']+=' '+effect['outputs'][0]['lightingMode']
    effects[1]['outputs'][0]['projectShader']['parameters']['gain']=1.6
    if mode=='package':
        # The packaged player enforces a minimum 30 s profiler warmup.
        for effect in effects:
            effect['initialize'][0]['lifetime'].update(min=120.,max=130.)
        asset=root/'Assets/Particles/Smoke.particle'
        write_json(asset,dict(read(asset),emitters=effects))
        write_json(root/project['defaultScene'],scene)
        packaged(root,exe,report,project)
        return
    include=root/'Assets/Shaders/TintedParticle/Tint.glsl'
    include.write_bytes(b'// PyroSixWay reload fixture\n'+include.read_bytes())
    before=sha(include)
    config.update(testParticleShaderReload=True,captureFrames=[47,50,54],
                  keys=[dict(frame=f,offset=[0,0,0],rotation=[0,0,0]) for f in (0,7)])
    images=run(root,exe,report,config,project,scene,effects,mode)
    require(sha(include)==before,'Shader was not restored')
    # Compare the same pixels in linear HDR. Ignore background/probe drift.
    a,b,c=(images[f] for f in config['captureFrames'])
    delta=np.max(np.abs(b-a),axis=2)
    mask=delta>.1
    require(mask.sum()>400,'The live shader did not affect enough pixels')
    changed=float(delta[mask].mean())
    restored=float(np.abs(c-a)[mask].mean())
    write_json(report/'reload.json',dict(pixels=int(mask.sum()),delta=changed,restored=restored))
    require(restored<.05*changed,'Original shader did not return to the original image')


def editor(root,exe,report,config,project,scene,smoke,live=False):
    cloud=material_cloud(root,smoke)
    source=[cloud(1.63,False),cloud(-1.63,True)]
    path=root/'Assets/Particles/Smoke.particle'
    original=read(path)
    second=copy.deepcopy(scene['entities'][2])
    second.update(id=identifier(),name='Tint control')
    for c in second['components']: c['id']=identifier()
    ref=second['components'][1]['data']['asset']
    ref['guid']=identifier()
    control=path.with_name('Control.particle')
    write_json(control,dict(original,emitters=source[1:]))
    write_json(control.with_suffix('.particle.meta'),dict(read(path.with_suffix('.particle.meta')),guid=ref['guid']))
    results={}
    views={}
    for name,custom,value in [('lit',False,1.),('tint',True,1.7),('half',True,.85)]:
        e=cloud(0.,custom)
        e['nodeId']=1
        for i,node in enumerate(e['initialize']+e['update']+e['outputs'],2):
            node['nodeId']=i
        target='/projectShader/parameters/gain' if custom else '/sixWayLighting/ambientIntensity'
        graph=dict(parameters=[dict(id=10,name='Gain',type='Float',value=value)],expressions=[],
                   bindings=[dict(source=10,target=e['outputs'][0]['nodeId'],path=target)])
        draft=dict(original,emitters=[e],graph=graph)
        cfg=dict(config,play=False,advanceSimulation=False,particlePreview=draft,releasePreviewFrame=49,
                 captureFrames=[47,53],keys=[dict(frame=f,offset=[0,0,0],rotation=[0,0,0]) for f in (0,6)])
        scene['entities'][2]['components'][0]['data']['position']=[0.,0.,0.]
        scene['entities'].append(second)
        if live:
            changed=copy.deepcopy(draft)
            changed['graph']['parameters'][0]['value']=.02
            cfg.update(liveParticleEdit=changed,captureFrames=[47,50,53],releasePreviewFrame=51)
            pair=run(root,exe,report,cfg,project,scene,source,'live')
            for side in ('left','right'):
                pix=(root/'live'/(side+'.rgba')).read_bytes()
                Image.frombytes('RGBA',(96,96),pix).save(report/(side+'.png'))
            delta=float(np.abs(pair[47][100:245,323:452]-pair[50][100:245,323:452]).mean())
            require(delta>.01,'Live blackboard edit did not change scene lighting')
            write_json(report/'delta.json',dict(meanAbsoluteHDRChange=delta))
            return
        pair=run(root,exe,report,cfg,project,scene,source,name+'-edit')
        scene['entities'].pop()
        require(read(path)['emitters']==source[:1] and read(control)['emitters']==source[1:],'Preview wrote to the source')
        # The fixture's solo preview anchor is fixed at x=-0.85.
        scene['entities'][2]['components'][0]['data']['position']=[-.85,0.,0.]
        write_json(path,draft)
        runtime=run(root,exe,report,config,project,scene,[e],name+'-play',not custom)[47]
        require(read(path)==draft,'Authored values changed on loading the runtime')
        region=np.s_[94:253,304:472]
        delta=np.abs(pair[47][region]-runtime[region])
        restored=pair[53][region]
        if not views:
            reference=restored
        views[name]=pair[47][region]
        results[name]=dict(previewVsRuntimeMAE=float(delta.mean()),peak=float(delta.max()),
                           restoredMAE=float(np.abs(restored-reference).mean()),
                           draftVsOriginalMAE=float(np.abs(views[name]-restored).mean()),gain=value)
        write_json(report/'editor.json',results)
        write_json(path,original)
    results['variantMAE']=float(np.abs(views['lit']-views['tint']).mean())
    results['gainMAE']=float(np.abs(views['half']-views['tint']).mean())
    write_json(report/'editor.json',results)
    for key in views:
        require(results[key]['previewVsRuntimeMAE']<.004 and results[key]['restoredMAE']<.004 and
                results[key]['draftVsOriginalMAE']>.015,'Preview or restore mismatch '+key)
    require(min(results['variantMAE'],results['gainMAE'])>.01,'Material switch or gain was ineffective')


def receiver(root,exe,report,config,project,scene,smoke,position=(0,1.64,0),diameter=3.4):
    # Keep a white, non-emitting atlas frame identical across lighting comparisons.
    def sample(name,direct,ambient,view=0):
        effect=burst('Receiver',smoke,position,diameter,[1,1,1,1],'15',direct,ambient,0.)
        return run(root,exe,report,config,project,scene,[effect],name,ambient>0,view)[47]
    return sample


def bounce(root,exe,report,config,project,scene,smoke,box,solid):
    # Only the wall on screen right changes reflectance. No emission and a neutral backdrop.
    scene['settings']['postProcess']['general']['enabled']=True
    config.update(previewExposureCompensation=.65)
    sun=scene['entities'][1]
    sunlight(sun,[.75,.44,-.74],29.,[1.,.955,.91])
    gray=solid('Concrete',[.17,.19,.21])
    box('Shade',gray,[1.91,2.,-.08],[.36,4.,4.98])
    box('Roof',gray,[0,4.1,-.08],[4.18,.26,4.98])
    box('Back',gray,[0,2.,2.23],[3.46,4.,.36])
    results={}
    sample=receiver(root,exe,report,config,project,scene,smoke,(-.16,1.66,0),3.38)
    for name,albedo in [('gray',[.23,.23,.23]),('red',[.89,.03,.012]),('green',[.025,.72,.082])]:
        mat=solid('Wall'+name,albedo)
        box('Reflector',mat,[-1.91,2.,-.08],[.36,4.,4.98])
        off=sample(name+'-off',0.,0.)
        lit=sample(name+'-gi',0.,1.)-off
        isolated=sample(name+'-probe',0.,1.,8)-off
        roi=np.s_[112:166,310:355]
        results[name]=dict(rgb=lit[roi].mean((0,1),dtype=np.float64).tolist(),
                           probeError=float(np.max(np.abs(lit[roi]-isolated[roi]))))
        scene['entities'].pop()
        write_json(report/'bounce.json',results)
    gray,red,green=[results[k]['rgb'] for k in ['gray','red','green']]
    require(red[0]>1.25*gray[0] and green[1]>1.25*gray[1] and red[0]>2*red[1] and green[1]>2*green[0],
            'Diffuse wall reflection lost color')
    require(max(r['probeError'] for r in results.values())<.008,'Unexpected sky contribution')


def asset_trial(root,exe,report,config,project,scene,gas,source):
    original=read(source)
    emitter=original['emitters'][0]
    if 'renderer' in emitter:
        emitter['outputs']=[emitter.pop('renderer')]
    emitter['backend']='GPU'
    emitter['outputs'][0]['sixWayLighting'].update(gas)
    write_json(root/'Assets/Particles/Smoke.particle',original)
    scene['entities'][2]['components'][0]['data']['position']=[0.,2.27,0.]
    scene['entities'][0]['components'][0]['data']['position']=[0.,2.12,-6.5]
    scene['settings']['postProcess']['general']['enabled']=True
    config.update(captureFrames=[47,96,142],
                  keys=[dict(frame=i,offset=[0.,0.,0.],rotation=[0.,0.,0.]) for i in (0,95)])
    write_json(report/'asset.json',dict(path=str(source),sha256=sha(source),
               overrides=['renderer to outputs[0]','backend=GPU','premultipliedAxes']))
    run(root,exe,report,config,project,scene,[emitter],'gas')


def compare_encoding(root,exe,report,config,project,scene,smoke):
    # A fixed neutral smoke card with no emission. Change just decode and coverage.
    scene['settings']['postProcess']['general']['enabled']=True
    config.update(previewExposureCompensation=-.6)
    result={}
    for label,usage,packed in [('linear','linearParticle',False),('srgb','particle',False),('unpacked','particle',True)]:
        for meta in (root/'Assets/Textures').glob('TXT_Pyro_SmokeLoop_A_*.tga.meta'):
            spec=read(meta)
            spec['settings']['usage']=usage
            write_json(meta,spec)
        effect=burst('Receiver',dict(smoke,premultipliedAxes=packed),[0,1.64,0],3.4,[1,1,1,1],'15',.15,1.,0.)
        rgb=run(root,exe,report,config,project,scene,[effect],label)[47]
        roi=rgb[113:166,295:345]
        result[label]=dict(usage=usage,premultipliedAxes=packed,mean=float(roi.mean()),
                           contrast=float(roi.std(axis=(0,1)).mean()/roi.mean()))
        write_json(report/'encoding.json',result)
    require(result['linear']['mean']>1.08*result['srgb']['mean'],'sRGB decode had no effect')
    require(result['unpacked']['mean']>result['srgb']['mean'],'Unpacking had no effect')


def profile(root,exe,report,config,project,scene,smoke,frames=92):
    # Steady workload: 6 large billboards. Same camera and sampled texels in every frame.
    from RunSixWayRoom import time_summary
    config.update(width=1280,height=720,warmupFrames=frames,captureFrames=[frames])
    settings=read(root/project['renderSettings'])
    settings['outputResolution'].update(width=1280,height=720)
    write_json(root/project['renderSettings'],settings)
    effects=[]
    for i in range(6):
        effect=burst('Column '+str(i),smoke,[(i%3-1)*1.94,1.63,.32*(1-i//3)],3.64,
                     [.32,.41,.54,.85],str(15+i*3),.18,.8,0.)
        if config.get('residencyCheck'):
            effect['outputs'][0]['sixWayLighting'].update(blendFrames=True,castSmokeShadow=True)
            effect['update'][0]['code']=f'frame = {15.5+i*3};'
        if i%2:
            effect['outputs'][0]['sixWayLighting']['absorptionStrength']=.8
        effects.append(effect)
    run(root,exe,report,config,project,scene,effects,'six')
    summary=time_summary(read(root/'six/run.json')['timings'],config['warmupFrames'])
    write_json(report/'profile.json',summary)
    print(summary['scopes/Transparent PostProcess Pass'],flush=True)


def sweep(root,exe,report,config,project,scene,smoke):
    sample=receiver(root,exe,report,config,project,scene,smoke)
    def direction(angle):
        rgb=sample('degrees-'+str(angle),.12,1.,1000+angle)
        return rgb[100:217,262:378]
    right,oblique,top=[direction(a) for a in (0,30,90)]
    # Both references include the same opacity, atmosphere and background.
    squared=.75*right+.25*top
    linear=(math.sqrt(3)*right+top)/(math.sqrt(3)+1.)
    stats=dict(squarePeak=float(np.max(np.abs(oblique-squared))),
               squareMAE=float(np.mean(np.abs(oblique-squared))),
               legacyMAE=float(np.mean(np.abs(oblique-linear))))
    write_json(report/'angles.json',stats)
    require(stats['squarePeak']<.005 and stats['squareMAE']<.1*stats['legacyMAE'],'Light axis response drift')


def shadows(root,exe,report,config,project,scene,smoke,box,solid):
    # Measure direct visibility after removing each run's transmitted background.
    box('Half shade',solid('Concrete',[.185,.204,.223]),[2.53,1.745,-.9],[.42,3.49,5.4])
    caster=scene['entities'][-1]['components'][1]['data']
    sample=receiver(root,exe,report,config,project,scene,smoke)
    pairs=[]
    for active in (False,True):
        caster['castShadows']=active
        tag='cast' if active else 'clear'
        off=sample(tag+'-off',0.,0.)
        direct=sample(tag+'-direct',.12,0.)-off
        combined=sample(tag+'-full',.12,.55)-off
        pairs.append((direct,combined))
    boxROI=np.s_[113:212,268:372]
    unblocked,blocked=[p[0][boxROI].mean(2) for p in pairs]
    mask=unblocked>.12
    ratio=blocked[mask]/unblocked[mask]
    results=dict(valid=int(mask.sum()),shadowed=int((ratio<.08).sum()),lit=int((ratio>.92).sum()),
                 partial=int(((ratio>=.08)&(ratio<=.92)).sum()),mean=float(ratio.mean()),
                 delta=float(np.abs(pairs[0][1][boxROI]-pairs[1][1][boxROI]).mean()))
    write_json(report/'shadow.json',results)
    print(results,flush=True)
    require(min(results['shadowed'],results['lit'])>500 and results['delta']>.03,'No split shadow')


def shelter(box,solid,tinted=False):
    gray=solid('Concrete',[.185,.204,.223])
    wall=solid('Glow' if tinted=='glow' else 'BounceRed',[.87,.053,.018]) if tinted else gray
    box('Sun blocker',gray,[2.06,1.94,-.15],[.56,3.9,5.4])
    box('Roof',gray,[0,3.95,-.15],[4.68,.35,5.4])
    box('Bounce wall',wall,[-2.06,1.94,-.15],[.56,3.9,5.4])
    box('Back',wall,[0,1.94,2.15],[3.56,3.9,.51])


def occlusion(root,exe,report,config,project,scene,smoke,box,solid):
    # Subtract the transmitted background separately for each geometry.
    roi=np.s_[113:166,295:345]
    result={}
    capture=receiver(root,exe,report,config,project,scene,smoke)
    original=scene['entities'][:]
    for name in ('open','covered','red','glow'):
        scene['entities']=original[:]
        if name!='open':
            shelter(box,solid,False if name=='covered' else name)
        def sample(suffix,direct,ambient,view=0):
            return capture(name+'-'+suffix,direct,ambient,view)[roi]
        off=sample('off',0,0)
        indirect=sample('indirect',0,1)-off
        isolated=sample('probe',0,1,8)-off
        combined=sample('lit',.12,1)-off
        def mean(a):
            return a.mean((0,1),dtype=np.float64).tolist()
        result[name]=dict(indirect=mean(indirect),probe=mean(isolated),direct=mean(combined-indirect),
                          full=mean(combined),probeError=float(np.max(np.abs(isolated-indirect))))
        write_json(report/'occlusion.json',result)
        print(name,result[name],flush=True)
    require(np.mean(result['covered']['direct'])<.1*np.mean(result['open']['direct']),'No direct shadow')
    require(np.mean(result['covered']['probe'])<.9*np.mean(result['open']['probe']),'No indirect change')
    require(max(v['probeError'] for v in result.values())<.008,'Check coverage or additive sky')
    def ratio(x):
        r,g,b=result[x]['probe']
        return r/max(.0001,g)
    require(ratio('glow')>1.25*ratio('covered'),'No emissive transfer')
    require(ratio('red')>1.15*ratio('covered'),'No diffuse wall color transfer')


def lighting(root,exe,report,config,project,scene,smoke,trial):
    sample=receiver(root,exe,report,config,project,scene,smoke)
    full=sample('full',.12,1)
    if trial: return
    direct=sample('direct',.12,0)
    off=sample('off',0,0)
    indirect=sample('indirect',0,1)
    probes=sample('probe',0,1,8)
    support=sample('support',0,1,10)
    # Shrink the camera-centered grid while keeping the same camera, geometry and sun.
    region=scene['settings']['globalIllumination']['regions'][0]
    region.update(gridDimensions=[8,8,8],probeSpacing=.4)
    sky=sample('sky',0,1)
    outside=sample('outside-probe',0,1,8)
    scene['settings']['environment']['skyLighting']['intensity']=0.
    skyOff=sample('sky-off',0,1)
    # Opaque interior pixels well above the horizon. Subtract the residual background.
    region=np.s_[113:166,295:345]
    def mean(a):
        return np.mean(a[region],axis=(0,1),dtype=np.float64).tolist()
    def error(a):
        return float(np.max(np.abs(a[region])))
    measured=dict(direct=mean(direct-off), indirect=mean(indirect-off),probe=mean(probes-off),
                  support=mean(support-off),sky=mean(sky-skyOff),outsideProbe=mean(outside-off),
                  combined=mean(full-off),combinedError=error(full+off-direct-indirect),
                  probeError=error(indirect-probes),outsideError=error(outside-off))
    write_json(report/'lighting.json',measured)
    print(measured,flush=True)
    require(min(np.mean(measured[k]) for k in ('direct','probe','sky'))>.01,'Missing lighting component')
    require(measured['combinedError']<.012 and measured['probeError']<.008 and
            measured['outsideError']<.008,'Unexpected sky or direct overlap')


if __name__=='__main__':
    main()
