"""独立 Vulkan 烟影验收。每对对照只切换投影开关，使用线性 HDR 比较接收面。"""
import argparse
import copy
from pathlib import Path
import tempfile
import numpy as np

from RunSixWayPyro import burst, identifier, read, require, run, setup, sunlight, write_json


def local_light(baseline, scene, kind):
    src = read(baseline / read(baseline / 'ForestProject.json')['defaultScene'])
    light = copy.deepcopy(scene['entities'][1])
    light.update(id=identifier(), name='Shadow' + kind)
    light['components'][0]['id'] = identifier()
    light['components'][0]['data']['position'] = [2.75, 4.8, -1.2]
    # 聚光灯沿本地 -Z 发光，方向光沿 +Z，复用旋转辅助时反向。
    sunlight(light, [-2.75, -3.16, 1.2], 1., [1., 1., 1.])
    source = next(c for e in src['entities'] for c in e['components'] if c['type'] == kind)
    comp = copy.deepcopy(source)
    comp.update(id=identifier(), enabled=True)
    comp['data'].update(color=[1., .8, .55], intensity=22., radius=12., castShadows=True,
                        shadowPolicy='Hero', shadowUpdateMode='EveryFrame', shadowAffectsFog=True,
                        shadowAffectsGI=False, shadowCasterMask=4294967295, shadowFallback='None')
    if kind == 'SpotLight':
        comp['data'].update(innercutoff=32., outerCutoff=45.)
    light['components'][1] = comp
    scene['entities'].append(light)


def puff(count=1):
    effect = burst('Puff', None, [0., 1.7, 0.], 3.3, [1., 1., 1., 1.], '0', 0., 0., 0., count)
    v = dict(singleScatteringAlbedo=[.81, .83, .89], extinctionPerMeter=1.6/count, edgeSoftness=.52,
             noiseVelocity=[.15, .64, .04], noiseScaleMeters=.96, noiseStrength=.96, rollSpeed=1.2,
             castSmokeShadow=True)
    effect.update(backend='CPU', update=[], outputs=[dict(type='Volume', volumetric=v)])
    return effect


def fog_box(scene):
    box=copy.deepcopy(scene['entities'][1])
    box.update(id=identifier(), name='Volume')
    transform, fog = box['components']
    transform.update(id=identifier())
    transform['data'].update(position=[0.,1.8,0.],scale=[3.1,3.,2.6],rotation=[0.,.173648,0.,.984808])
    cfg = dict(visibilityDistanceMeters=.68, singleScatteringAlbedo=[.8,.83,.84], edgeFadeDistanceMeters=.98,
               noiseVelocity=[.16,.65,0.], noiseScaleMeters=.9, noiseStrength=.97, rollSpeed=1.2)
    fog.update(type='LocalVolumetricFog', id=identifier(), data=cfg)
    scene['entities'].append(box)
    return cfg


def bridge(root, exe, report, job, project, scene, maps):
    # Both caster positions project onto the same light rays. First light a
    # surface behind the entire plume, then move the plume behind the surface.
    scene['entities'][0]['components'][0]['data']['position']=[0.,3.95,-8.]
    slab=copy.deepcopy(next(e for e in scene['entities'] if e['name']=='Floor'))
    slab.update(name='Deck',id=identifier())
    for comp in slab['components']:
        comp.update(id=identifier())
    slab['components'][0]['data'].update(position=[0.,2.94,0.],scale=[2.,.06,1.8])
    slab['components'][1]['data']['castShadows']=False
    scene['entities'].append(slab)
    sunlight(scene['entities'][1],[.42,1.,-.15],11.,[1.,.9,.8])
    write_json(report/'bridge-scene.json',scene)
    deltas=[]
    for side,sign in (('above',1.),('below',-1.)):
        center=[sign*.63,3.+sign*1.5,sign*-.225]
        effect=burst('Caster',maps,center,2.65,[1.]*4,'15.5',.12,0.,0.)
        settings=effect['outputs'][0]['sixWayLighting']
        frames=[]
        for state in ('off','on'):
            settings.update(blendFrames=True,castSmokeShadow=state=='on')
            label='bridge-'+side+'-'+state
            image=run(root,exe,report,job,project,scene,[effect],label,False)[job['captureFrames'][0]]
            np.save(report/(label+'.npy'),image.astype(np.float16))
            frames.append(image)
        deltas.append((frames[0]-frames[1]).mean(axis=-1))
    deck=np.s_[225:238,265:375]
    above,below=deltas
    result=dict(deckLitFromAbove=int(np.sum(above[deck]>.005)),deckPeakFromBelow=float(np.abs(below[deck]).max()),
                groundDarkenedFromBelow=int(np.sum(below[285:]>.005)))
    write_json(report/'bridge.json',result)
    print('bridge',result,flush=True)
    require(result['deckLitFromAbove']>100 and result['groundDarkenedFromBelow']>40,
            'The control casters must reach both receiver depths')
    require(result['deckPeakFromBelow']<.005,'Smoke under the deck incorrectly shadowed it')


def check_pair(root, exe, report, job, project, scene, maps, mode):
    if mode == 'bridge':
        return bridge(root, exe, report, job, project, scene, maps)
    if mode == 'overflow':
        # 每个候选分摊同一团烟的消光，跨 32 个候选边界时结果应连续。
        inputs = []
        for count in (31, 32, 33):
            label = f'overflow-{count}'
            frame = run(root, exe, report, job, project, scene, [puff(count)], label, False)[job['captureFrames'][0]]
            np.save(report / (label + '.npy'), frame.astype(np.float16))
            inputs.append(frame)
        errors = [np.abs(im-inputs[1]) for im in inputs[::2]]
        result = dict(peak=[float(e.max()) for e in errors], mean=[float(e.mean()) for e in errors])
        write_json(report / 'overflow.json', result)
        require(max(result['mean']) < .001 and max(result['peak']) < .035, 'Visible tile overflow seam')
        print(mode, result, flush=True)
        return
    pos, diameter = [0., 1.64, 0.], 3.4
    if mode == 'offscreen':
        pos, diameter = [6., 2.55, 0.], 2.
        sunlight(scene['entities'][1], [2., 1., -.35], 16., [1., .9, .8])
    if mode in ('point', 'spot'):
        sunlight(scene['entities'][1], [.72, .57, -.39], .15, [1., 1., 1.])
    effect = burst('Caster', maps, pos, diameter, [1., 1., 1., 1.], '15.5', .12, 0., 0.)
    optics = effect['outputs'][0]['sixWayLighting']
    optics.update(blendFrames=True, shadowDensity=1., shadowSoftness=.5)
    medium = mode in ('sphere', 'box', 'medium-capture')
    if medium:
        effect = puff()
        optics = effect['outputs'][0]['volumetric']
        if mode == 'box':
            optics.update(densityMultiplier=0.)
            optics = fog_box(scene)
    samples = []
    for state in ('off', 'on'):
        if state == 'off':
            optics['castSmokeShadow'] = False
        elif medium:
            optics['castSmokeShadow'] = True
        else:
            del optics['castSmokeShadow']  # 以老资产缺省行为验证开启
        label = mode + '-' + state
        frame = run(root, exe, report, job, project, scene, [effect], label, False)[job['captureFrames'][0]]
        np.save(report / (label + '.npy'), frame.astype(np.float16))
        samples.append(frame)
    delta = (samples[0] - samples[1]).mean(axis=-1)
    floor = delta[230:, :]
    result = dict(floorDarkened=int(np.sum(floor > .005)), maxDarkening=float(floor.max()),
                  maxBrightening=float(-delta.min()), centerDelta=float(np.abs(delta[130:200, 286:354]).max()),
                  validationErrors=0)
    write_json(report / (mode + '.json'), result)
    print(mode, result, flush=True)
    require(result['floorDarkened'] > 40 and result['maxDarkening'] > .015, 'Missing smoke on floor')
    if medium:
        require(result['centerDelta'] > .005, 'Missing medium self-shadow response')
    else:
        require(result['maxBrightening'] < .005 and result['centerDelta'] < .005, 'Unexpected lighting change')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for field in ('executable', 'scratch', 'report', 'baseline-project', 'pyro-project'):
        parser.add_argument('--' + field, type=Path, required=True)
    parser.add_argument('--modes', nargs='+', choices=['sun', 'point', 'spot', 'offscreen', 'capture',
                                                      'sphere', 'box', 'medium-capture', 'overflow', 'bridge'],
                        default=['sun', 'point', 'spot', 'offscreen', 'capture'])
    args = parser.parse_args()
    report = args.report.resolve()
    report.mkdir(parents=True, exist_ok=False)
    baseline = args.baseline_project.resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix='SmokeShadow-', dir=args.scratch) as work:
        root = Path(work).resolve() / 'Project'
        scene, job, project, smoke, *_ = setup(root, baseline, args.pyro_project.resolve(), report, 'trial', 'packed')
        settings_path = root / project['renderSettings']
        job['saveProfile'] = True
        settings = read(settings_path)
        settings.setdefault('startupResources', {}).setdefault('features', {})['punctualShadows'] = True
        for mode in args.modes:
            settings['transparency']['enabled'] = mode in ('capture','medium-capture')
            write_json(settings_path, settings)
            case = copy.deepcopy(scene)
            if mode in ('point', 'spot'):
                local_light(baseline, case, mode.title() + 'Light')
            check_pair(root, args.executable.resolve(strict=True), report, job, project, case, smoke, mode)


if __name__ == '__main__':
    main()
