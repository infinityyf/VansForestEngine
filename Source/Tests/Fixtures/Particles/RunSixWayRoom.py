"""Run the small six-way GI regression. Only compact measurements and previews persist."""
import argparse
import copy
import os
from pathlib import Path
import subprocess
import tempfile

import numpy as np
from PIL import Image
from CreateSixWayRoom import ENGINE, identifier, create, make_axis_maps, png, read, write_json


def check(condition, message):
    if not condition:
        raise RuntimeError(message)


def measure(folder, metadata, image, shift=0, half=8):
    info = metadata['images'][image]
    check((info['width'], info['height'], info['layers'], info['components']) == (640, 360, 1, 4),
          f'Unexpected {image} dimensions')
    dtype = {'float16': '<f2', 'float32': '<f4'}[info['dtype']]
    pixels = np.fromfile(folder / (image + '.bin'), dtype=dtype).reshape(360, 640, 4)
    check(np.isfinite(pixels).all(), f'Nonfinite {image} pixels')
    return [pixels[180-half:180+half, x-half:x+half, :3].mean(axis=(0, 1), dtype=np.float64).tolist()
            for x in (253 + shift, 387 + shift)]


def time_summary(rows, warmup):
    """Steady intervals only. Keep pass scope names so these cannot be mistaken for particle-only costs."""
    rows = [row for row in rows if row['frame'] >= 12 and row['frame'] < warmup]
    def summary(values):
        data = np.percentile(values, [50, 95, 100]).tolist()
        return dict(samples=len(values), p50=data[0], p95=data[1], peak=data[2])
    groups = {}
    for field in ('cpuUs', 'gpuUs'):
        if rows:
            groups[field] = summary([row[field] for row in rows])
    for scope in ('scopes', 'cpuScopes'):
        names = sorted({name for row in rows for name in row[scope]
                        if any(s in name.lower() for s in ('particle', 'transparent', 'transparency'))})
        for name in names:
            groups[scope + '/' + name] = summary([row[scope][name] for row in rows if name in row[scope]])
    return groups


def run(executable, root, name, report, expected_gi=None):
    config = read(root / 'room.json')
    output = root / name
    config.update(output=output.as_posix(), expectedParticleGI=(name != 'off' if expected_gi is None else expected_gi))
    if name == 'project-pt':
        config['checkParticleProjectPT'] = True
    if config['expectedClipmapWorld'] and name in ('forward', 'scroll'):
        delta = 0.5 if name == 'scroll' else 0.0
        config['keys'].extend(dict(frame=t, offset=[delta, 0, 0], rotation=[0, 0, 0]) for t in (8, 24))
        config['captureFrames'].append(config['warmupFrames'] + 24)
    job = root / 'job.json'
    write_json(job, config)
    env = dict(os.environ, VK_INSTANCE_LAYERS='VK_LAYER_KHRONOS_validation')
    result = subprocess.run([executable, '--gi-receiver-motion-editor', root, job],
                            env=env, cwd=ENGINE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=240)
    log = result.stdout.decode('utf-8', errors='replace')
    errors = [s for s in log.splitlines() if 'VUID-' in s or 'Validation Error' in s or '[ERROR]' in s]
    if name == 'lua' and '[ParticleGraph] INSTANCE_OVERRIDE_OK' not in log:
        errors.append('The particle Lua component did not accept an isolated graph restart')
    if name == 'project-pt' and '[ParticleProject] PT_RESTORE_OK' not in log:
        errors.append('The project shader did not restore raster after PT')
    if errors or result.returncode:
        (report / (name + '.log')).write_text(log, encoding='utf-8')
        raise RuntimeError(f'{name} returned {result.returncode}. See {report}. ' + '\n'.join(errors[:3]))
    execution = read(output / 'run.json')
    frame = config['captureFrames'][0 if name == 'forward' else -1]
    folder = output / str(frame)
    metadata = read(folder / 'capture.json')
    particles = metadata['particles']
    check(execution['presentedFrames'] == config['captureFrames'][-1]+1 and metadata['frame'] == frame, 'Missing frames')
    expected_draws = config.get('expectedParticleDraws', 4 if name.startswith('multi') else 2)
    check(config['expectedSurfaceInstances'] <= particles['instances'] <= config.get('maxSurfaceInstances', config['expectedSurfaceInstances'])
          and particles['draws'] == expected_draws and
          particles['usesProbeLighting'] == config['expectedParticleGI'], 'Unexpected draw or GI selection')
    with Image.open(folder / 'display.ppm') as image:
        image.save(report / (name + '.png'))
    check(not execution['probeWork'][-1]['regions'][0]['fixedWorld'], 'Expected clipmap DDGI')
    sample = dict(particles=particles, frame=frame, validationErrors=len(errors), position=metadata['position'])
    sample['timingsUs'] = time_summary(execution['timings'], config['warmupFrames'])
    if name == 'project-pt':
        with Image.open(output / 'project-pt.ppm') as pt:
            pt.save(report / 'project-pt.png')
            pixels = np.asarray(pt.convert('RGB'))
            sample['ptCenters'] = [pixels[176:184, x-4:x+4].mean(axis=(0, 1)).tolist() for x in (253, 387)]
    shift = 0
    if name == 'forward' and len(config['captureFrames']) == 2:
        held = output / str(config['captureFrames'][-1])
        last = read(held / 'capture.json')
        sample['stationary'] = dict(frame=last['frame'], position=last['position'],
                                    **{k: measure(held, last, k) for k in config['captureImages']})
    if name == 'scroll':
        initial = read(output / str(config['warmupFrames']) / 'capture.json')
        sample['initial'] = dict(position=initial['position'], particles=initial['particles'])
        # 60 degree vertical FOV at 4m. Camera +X moves this pair right by 39 pixels.
        shift = round(0.5 * 180 / (4 * np.tan(np.pi / 6)))
    for image in config['captureImages']:
        sample[image] = measure(folder, metadata, image, shift, 4 if "particleLightingView" in config else 8)
    return sample


def validate(results):
    if 'scroll' in results:
        step = results['scroll']
        start, end = step['initial']['particles'], step['particles']
        reference = results['forward']['stationary']
        check(reference['frame'] == step['frame'] and reference['position'] == step['initial']['position'] and
              end['clipmapWorld'] and end['followView'] and end['spacing'] == 0.5 and
              np.allclose(np.subtract(step['position'], step['initial']['position']), [0.5, 0, 0]) and
              np.allclose(np.subtract(end['minimum'], start['minimum']), [end['spacing'], 0, 0]) and
              end['ring'][0] != start['ring'][0] and end['ring'][1:] == start['ring'][1:],
              'Camera move did not scroll the world clipmap by one cell')
    for image in ('sceneColor', 'display'):
        for name, left, right in [('forward', 1, 0), ('capture', 1, 0), ('swapped', 0, 1)]:
            for sample, channel in zip(results[name][image], [left, right]):
                check(sample[channel] > max(0.0001, 1.5 * max(np.delete(sample, channel))),
                      f'{image} {name} wrong indirect light. RGB {sample}')
        check(np.max(np.abs(results['off'][image])) < 1.e-5, f'{image} lit with all light sources disabled')
        check(np.allclose(results['forward'][image], results['capture'][image], atol=1.e-4, rtol=0.01),
              f'{image} forward and capture differ')
        if 'scroll' in results:
            check(np.allclose(reference[image], results['scroll'][image], atol=1.e-4, rtol=0.02),
                  f'{image} smoke lost world lighting after scrolling')
            # Only the local right channel responds. The brighter side must switch
            # with a half-turn of the particle, with both emitters and walls fixed.
            normal = np.array(results['right'][image])
            rotated = np.array(results['rotated'][image])
            check(normal[1, 0] > max(0.001, 2 * rotated[1, 0]) and
                  rotated[0, 1] > max(0.001, 2 * normal[0, 1]),
                  f'{image} directional response did not rotate with the particle')
        for route in ('forward', 'capture'):
            check(np.allclose(results[route][image], results['multi-' + route][image], atol=1.e-4, rtol=0.01),
                  f'{image} transparent second material changed {route} lighting')
    check(results['multi-forward']['particles']['uploadBytes'] == results['forward']['particles']['uploadBytes'],
          'Forward uploaded one copy per compatible surface')


def geometry_samples(executable, root, settings_path, scene_path, report, results):
    """Left is velocity stretch at rest. Right is a beam with different endpoint depths."""
    path = root / 'Assets/Particles/Smoke.particle'
    beam_path = path.with_name('Beam.particle')
    asset = read(path)
    emitter = asset['emitters'][0]
    emitter['initialize'][1]['size']['value'] = .24
    out = emitter['outputs'][0]
    out.update(type='StretchedBillboard', stretch=dict(lengthScale=4, velocityScale=1))
    out['textureGuid'] = out['sixWayLighting']['positiveAxesTextureGuid']
    beam = copy.deepcopy(asset)
    other = beam['emitters'][0]
    other['outputs'][0].update(type='Beam')
    other['outputs'][0].pop('stretch')
    offset = [0, .96, .8]
    other['initialize'].append(dict(module='InitPositionOffset', minOffset=offset, maxOffset=offset,
                                    localCoordinates=False))
    meta = read(path.with_suffix('.particle.meta'))
    meta['guid'] = identifier()
    write_json(beam_path.with_suffix('.particle.meta'), meta)
    scene = read(scene_path)
    entity = next(e for e in scene['entities'] if e['name'] == 'SmokeLeft')
    entity['components'][0]['data']['position'] = [-.85, -.48, -.4]
    entity['components'][1]['data']['asset']['guid'] = meta['guid']
    write_json(scene_path, scene)
    settings = read(settings_path)
    for material in ('SixWayLit', 'UnlitFlipbook', 'SpriteCard'):
        for document, target in ((asset, path), (beam, beam_path)):
            shader = document['emitters'][0]['outputs'][0]
            shader['lightingMode'] = material
            if material != 'SixWayLit':
                shader.pop('sixWayLighting', None)
            write_json(target, document)
        for route in ('forward', 'capture'):
            settings['transparency']['enabled'] = route == 'capture'
            write_json(settings_path, settings)
            name = material + '-' + route
            sample = run(executable, root, name, report, material == 'SixWayLit')
            results[name] = sample
            with Image.open(report / (name + '.png')) as image:
                rgb = np.asarray(image.convert('RGB'))
            sample['footprints'] = []
            for x in (253, 387):
                ys, xs = np.where(rgb[120:240, x-28:x+28].max(axis=2) > 32)
                check(len(xs) > 150, name + ' empty output at ' + str(x))
                ys += 120
                xs += x-28
                span = dict(height=int(np.ptp(ys)+1), width=int(np.ptp(xs)+1),
                            top=float(xs[ys <= ys.min()+6].mean()), bottom=float(xs[ys >= ys.max()-6].mean()))
                sample['footprints'].append(span)
            write_json(report / 'samples.json', results)
            stretch, slanted = sample['footprints']
            check(50 <= stretch['height'] <= 80 and 12 <= stretch['width'] <= 24 and
                  abs(stretch['top'] - stretch['bottom']) <= 1, name + ' wrong stretch')
            check(50 <= slanted['height'] <= 85 and 7 <= slanted['bottom']-slanted['top'] <= 16,
                  name + ' lost depth or wrong endpoints')
        for a, b in zip(results[material+'-forward']['footprints'], results[material+'-capture']['footprints']):
            check(all(abs(a[k]-b[k]) <= 2 for k in a), material + ' forward and capture geometry differ')
    print('ParticleGeometry PASS 2 outputs x 3 materials x 2 paths')


def trail_samples(executable, root, settings_path, scene_path, report, results):
    """Two systems, each batching four independent trails. No billboard draw can mask a missing strip."""
    path = root / 'Assets/Particles/Smoke.particle'
    asset = read(path)
    emitter = asset['emitters'][0]
    emitter['maxParticles'] = 4
    emitter['spawn']['bursts'][0]['count'] = 4
    emitter['initialize'][1]['size']['value'] = .09
    emitter['initialize'].extend([
        dict(module='InitVelocity', mode='Box', minVelocity=[0, 1.25, 0], maxVelocity=[0, 1.25, 0]),
        dict(module='InitPositionOffset', minOffset=[-.1, 0, 0], maxOffset=[.1, 0, 0], localCoordinates=False)])
    texture = emitter['outputs'][0]['sixWayLighting']['positiveAxesTextureGuid']
    emitter['outputs'] = [dict(type='Trail', textureGuid=texture, lightingMode='UnlitFlipbook',
                               trail=dict(samples=48, lifetime=.72, minDistance=.01, maxDistance=.15, tailWidth=.6,taperExponent=1.5),
                               ribbon=dict(softIntersection=0,uvTileLength=.32,edgeSoftness=.68))]
    write_json(path, asset)
    scene = read(scene_path)
    for entity in scene['entities']:
        if entity['name'] in ('SmokeLeft', 'SmokeRight'):
            entity['components'][0]['data']['position'][1] = -.5
    write_json(scene_path, scene)
    settings = read(settings_path)
    config = read(root / 'room.json')
    config.update(expectedSurfaceInstances=0, expectedParticleStrips=8)
    write_json(root / 'room.json', config)
    for route in ('forward', 'capture'):
        settings['transparency']['enabled'] = route == 'capture'
        write_json(settings_path, settings)
        name = 'trail-' + route
        sample = run(executable, root, name, report, False)
        results[name] = sample
        with Image.open(report / (name + '.png')) as image:
            rgb = np.asarray(image.convert('RGB'))
        footprints = []
        for x in (253, 387):
            ys, xs = np.where(rgb[120:240, x-27:x+27].max(axis=2) > 48)
            check(len(xs) > 80, name + ' missing trail coverage')
            footprints.append(dict(pixels=int(len(xs)), height=int(np.ptp(ys)+1), width=int(np.ptp(xs)+1)))
        sample['footprints'] = footprints
        write_json(report / 'samples.json', results)
        check(all(35 <= f['height'] <= 76 and 3 <= f['width'] <= 25 for f in footprints),
              name + ' unexpected trail geometry')
    for a, b in zip(results['trail-forward']['footprints'], results['trail-capture']['footprints']):
        check(abs(a['height']-b['height']) <= 3 and abs(a['width']-b['width']) <= 3,
              'Trail shape changed between paths')
    print('ParticleTrails PASS 8 strips in 2 draws x 2 paths')


def graph_samples(executable, root, settings_path, report, results):
    """Use only graph inputs to vary both the sampling footprint and probe lighting."""
    path = root / 'Assets/Particles/Smoke.particle'
    asset = read(path)
    emitter = asset['emitters'][0]
    emitter['nodeId'] = 1
    for n, block in enumerate(emitter['initialize'], 2):
        block['nodeId'] = n
    emitter['initialize'][1]['size']['value'] = .01
    output = emitter['outputs'][0]
    output.update(nodeId=4)
    output['sixWayLighting']['ambientIntensity'] = 0
    diameter = dict(id=10, name='Diameter', type='Float', value=.4)
    indirect = dict(id=11, name='Indirect', type='Float', value=1)
    asset['graph'] = dict(parameters=[diameter, indirect], expressions=[], bindings=[
        dict(source=10, target=3, path='/size/value'),
        dict(source=11, target=4, path='/sixWayLighting/ambientIntensity')])
    settings = read(settings_path)
    for route in ('forward', 'capture'):
        settings['transparency']['enabled'] = route == 'capture'
        write_json(settings_path, settings)
        for shape, size, gain in (('small', .4, 1), ('large', 1., 1), ('off', 1., 0)):
            diameter['value'] = size
            indirect['value'] = gain
            write_json(path, asset)
            name = shape+'-'+route
            sample = run(executable, root, name, report, bool(gain))
            results[name] = sample
            with Image.open(report / (name + '.png')) as image:
                rgb = np.asarray(image.convert('RGB'))
            sample['height'] = int(np.count_nonzero(rgb[120:240, 253, 1] > 24))
            write_json(report / 'samples.json', results)
            if not gain:
                check(np.max(np.abs(sample['sceneColor'])) < 1.e-5 and sample['height'] == 0,
                      name+' retained indirect lighting')
            else:
                check(sample['sceneColor'][0][1] > .1 and sample['sceneColor'][1][0] > .1 and
                      size*60 < sample['height'] < size*85, name+' graph parameter not applied')
    for shape in ('small', 'large'):
        check(np.allclose(results[shape+'-forward']['sceneColor'], results[shape+'-capture']['sceneColor'],
                          atol=1.e-4, rtol=.01), shape+' graph output differs between paths')
    print('ParticleGraph PASS 2 graph bindings x 3 receiver cases x 2 paths')


def lua_samples(executable, root, scene_path, report, results):
    """One play-mode Lua host changes only its own diameter. The other shares the same asset."""
    path = root / 'Assets/Particles/Smoke.particle'
    asset = read(path)
    emitter = asset['emitters'][0]
    emitter['nodeId'] = 1
    for n, block in enumerate(emitter['initialize'], 2):
        block['nodeId'] = n
    emitter['outputs'][0]['nodeId'] = 4
    flash = copy.deepcopy(emitter)
    flash.update(nodeId=5, name='Flash', backend='GPU', spawn=dict(type='Event', eventName='Flash', eventCount=1))
    flash['initialize'][0]['nodeId'] = 6
    flash['initialize'][1].update(nodeId=7, size=dict(mode='Constant', value=.25))
    flash['initialize'].append(dict(nodeId=8, module='InitPositionOffset', minOffset=[0, 1.1, 0],
                                    maxOffset=[0, 1.1, 0], localCoordinates=False))
    flash['outputs'] = [dict(type='Billboard', nodeId=9, lightingMode='UnlitFlipbook',
                             textureGuid=emitter['outputs'][0]['sixWayLighting']['positiveAxesTextureGuid'])]
    asset['emitters'].append(flash)
    asset['graph'] = dict(parameters=[dict(id=10, name='Diameter', type='Float', value=1.)],
                          expressions=[], bindings=[dict(source=10, target=3, path='/size/value')])
    write_json(path, asset)
    scene = read(scene_path)
    host = next(e for e in scene['entities'] if e['name'] == 'SmokeLeft')
    (root / 'Scripts').mkdir(exist_ok=True)
    script = root / 'Scripts/ParticleInputs.lua'
    script.write_text("""local Driver = {}
function Driver:on_start()
    local p = assert(self:get_particle_comp())
    local ok, why = p:restart_particle_graph({Diameter = 0.4})
    assert(ok, why)
    local invalid, detail = p:restart_particle_graph({NoSuchInput = 4})
    assert(not invalid and detail:find('NoSuchInput'))
    assert(not p:send_particle_event('Missing'))
    assert(p:send_particle_event('Flash'))
    vans.log('[ParticleGraph] INSTANCE_OVERRIDE_OK')
end
return {Driver = Driver}
""", encoding='utf-8')
    host['components'].append(dict(id=identifier(), type='Script', version=1, enabled=True, data=dict(
        path='Scripts/ParticleInputs.lua', language='lua', entry='Driver', fields={})))
    write_json(scene_path, scene)
    config = read(root / 'room.json')
    config.update(startParticleFixtureScripts=True, expectedSurfaceInstances=3, expectedParticleDraws=3)
    write_json(root / 'room.json', config)
    sample = run(executable, root, 'lua', report)
    results['lua'] = sample
    with Image.open(report / 'lua.png') as image:
        rgb = np.asarray(image.convert('RGB'))
    heights = [int(np.count_nonzero(rgb[120:240, x, channel] > 24)) for x, channel in ((253, 1), (387, 0))]
    sample['heights'] = heights
    write_json(report / 'samples.json', results)
    check(70 <= heights[0] <= 82 and 25 <= heights[1] <= 36, 'Lua changed the wrong emitter ' + str(heights))
    check(sample['particles']['gpuPoints'] == 1, 'Expected one GPU event particle')
    check(np.min(rgb[91:97, 385:389, :]) > 128 and np.max(rgb[80:108, 250:257, 2]) < 10,
          'Expected the extra event sprite only above the script host')
    # 0.625 m plus half the flash width remains in the full-weight Y band.
    flash['outputs'] = [copy.deepcopy(emitter['outputs'][0])]
    flash['outputs'][0]['nodeId'] = 9
    flash['initialize'][-1].update(minOffset=[0, .625, 0], maxOffset=[0, .625, 0])
    write_json(path, asset)
    sample = run(executable, root, 'lua-lit', report)
    results['lua-lit'] = sample
    write_json(report / 'samples.json', results)
    with Image.open(report / 'lua-lit.png') as image:
        pixels = np.asarray(image.convert('RGB'))
    check(np.min(pixels[129:133, 385:389, 0]) > 24 and np.max(pixels[129:133, 385:389, 1]) < 10,
          'Named GPU event did not receive probe lighting inside the valid volume')
    print('ParticleLua PASS two systems, one shared asset, isolated overrides and named GPU event', heights)


def region_samples(executable, root, settings_path, scene_path, report, results):
    scene = read(scene_path)
    gi = scene['settings']['globalIllumination']
    world = gi['regions'][0]
    local = dict(world, stableId=2, name='High priority local volume', worldOnly=False, followView=False,
                 gridDimensions=[8, 6, 8], priority=9)
    path = root / 'Assets/Particles/Smoke.particle'
    asset = read(path)
    asset['emitters'][0]['backend'] = 'GPU'
    asset['emitters'][0]['initialize'][1]['size']['value'] = .4
    write_json(path, asset)
    settings = read(settings_path)
    config = read(root / 'room.json')

    def record(name, regions, capture=False):
        has_world = any(r['worldOnly'] for r in regions)
        gi['regions'] = regions
        gi['world']['enabled'] = has_world
        write_json(scene_path, scene)
        settings['transparency']['enabled'] = capture
        write_json(settings_path, settings)
        config.update(particleLightingView=8, expectedClipmapWorld=has_world, mixedParticleGI=len(regions)>1)
        write_json(root / 'room.json', config)
        sample = run(executable, root, name, report, has_world)
        results[name] = sample
        write_json(report / 'samples.json', results)
        print(name, sample['sceneColor'], flush=True)
        check(sample['particles']['regions'] == len(regions), 'Region setup mismatch')
        return np.array(sample['sceneColor'])

    check(np.max(record('local-only', [local])) < .001, 'Local-only scene bound a probe shader')
    lit = record('mixed', [local, world])
    # Screen left looks toward +X (green). Red is on the negative-X side.
    check(lit[0, 1] > .1 and lit[1, 0] > .1 and lit[0, 0] < .01 and lit[1, 1] < .01,
          'World lighting missing with a higher priority local probe')
    # A scrolling region clamps each dimension to at least eight cells.
    # Eight 0.25 m cells minus the two guard cells on either side leave
    # [-0.5, 0.5]. Both sprites are fully outside and still inside the local volume.
    narrow = dict(world, gridDimensions=[8, 12, 48], probeSpacing=.25)
    for capture in (False, True):
        name = 'excluded-capture' if capture else 'excluded'
        excluded = record(name, [local, narrow], capture)
        actual = results[name]['particles']
        check(actual['grid'][0] == 8 and actual['spacing'] == .25 and abs(actual['minimum'][0]+1.) < .001,
              'World coverage control did not resolve to the expected grid')
        check(np.max(excluded) < .001,
              'Local lighting leaked into a part of the room outside world coverage')
    print('ParticleWorldFilter PASS local only, mixed, out of world coverage, forward and capture')


def preview_samples(executable, root, settings_path, report, results):
    # The original pair remains in the scene and owns the resident axis maps.
    # Present just one independently compiled, smaller GPU surface. Closing the
    # preview in the middle of the same run must bring back the unchanged pair.
    program = read(root / 'Assets/Particles/Smoke.particle')
    emitter = program['emitters'][0]
    emitter['backend'] = 'GPU'
    emitter['initialize'][1]['size']['value'] = .4
    settings = read(settings_path)
    job = read(root / 'room.json')
    warmup = job['warmupFrames']
    job.update(play=False, advanceSimulation=False, particlePreview=program, releasePreviewFrame=warmup+2,
               captureFrames=[warmup, warmup+5])
    job['keys'].append(dict(frame=5, offset=[0, 0, 0], rotation=[0, 0, 0]))
    write_json(root / 'room.json', job)
    for capture in (False, True):
        settings['transparency']['enabled'] = capture
        write_json(settings_path, settings)
        name = 'preview-capture' if capture else 'preview'
        sample = run(executable, root, name, report, True)
        frame = root / name / str(warmup)
        metadata = read(frame / 'capture.json')
        active = metadata['particles']
        rgb = measure(frame, metadata, 'sceneColor', half=4)
        sample['active'] = dict(particles=active, sceneColor=rgb)
        results[name] = sample
        write_json(report / 'samples.json', results)
        with Image.open(frame / 'display.ppm') as img:
            img.save(report / (name + '-active.png'))
            pixels = np.asarray(img.convert('RGB'))
        h = int(np.count_nonzero(pixels[120:240, 387, 0] > 24))
        check(active['draws'] == 1 and active['instances'] == 1 and active['usesProbeLighting'] and
              active['cpuExpandedPoints' if capture else 'gpuPoints'] == 1, name + ' preview draw or GI mismatch')
        # The first center is black when solo, bright green after releasing the preview.
        with Image.open(report / (name + '.png')) as img:
            restored = np.asarray(img.convert('RGB'))
        check(25 <= h <= 36 and rgb[1][0] > .1 and np.max(pixels[176:184, 249:257]) < 12 and
              np.min(restored[176:184, 249:257, 1]) > 24 and
              np.count_nonzero(restored[120:240, 387, 0] > 24) >= 70,
              name + ' the isolated preview or automatic restoration changed the scene')
        print(name, 'height', h, 'linear red', rgb[1][0], flush=True)
    print('ParticlePreview PASS editor, isolated simulation, resident material, GI, capture, release')


def output_samples(executable, root, settings_path, scene_path, report, results):
    path = root / 'Assets/Particles/Smoke.particle'
    asset = read(path)
    smoke = asset['emitters'][0]
    lighting = smoke['outputs'][0]['sixWayLighting']
    lighting.update(lightIntensity=1, ambientIntensity=0)
    texture = lighting['positiveAxesTextureGuid']
    settings = read(settings_path)
    scene = read(scene_path)
    panels = {e['name']: e for e in scene['entities'] if e['name'] in ('RedWall', 'GreenWall', 'Divider')}
    scene['entities'] = [e for e in scene['entities'] if e['name'] not in panels]
    wall = next(e for e in scene['entities'] if e['name'] == 'Backdrop')['components'][0]['data']
    wall.update(scale=[3, 3, 1])

    def record(name, capture=False, lamps=0):
        settings['transparency']['enabled'] = capture
        write_json(settings_path, settings)
        write_json(scene_path, scene)
        write_json(path, asset)
        sample = run(executable, root, name, report, False)
        results[name] = sample
        write_json(report / 'samples.json', results)
        print(name, sample['sceneColor'], flush=True)
        counts = sample['particles']
        check(counts['pointLights'] == lamps and counts['unsupported'] == 0, name + ' output count mismatch')
        return np.array(sample['sceneColor'])

    lamp = copy.deepcopy(smoke)
    lamp.update(name='Lamp', maxParticles=3, outputs=[dict(type='Light', light=dict(radius=1.1, intensity=2, limit=1))])
    lamp['spawn']['bursts'][0]['count'] = 3
    lamp['initialize'].append(dict(module='InitPositionOffset', minOffset=[0, 0, -.5],
                                   maxOffset=[0, 0, -.5], localCoordinates=False))
    check(np.max(record('unlit-control')) < .01, 'Unexpected illumination without any active light')
    asset['emitters'].append(lamp)
    lit = record('lamps', lamps=2)
    check(np.min(lit) > .05 and np.allclose(lit, record('lamps-capture', True, 2), rtol=.02, atol=.01),
          'Inconsistent local particle lights')
    asset['emitters'].pop()

    smoke['outputs'] = [dict(type='Decal', textureGuid=texture, decal=dict(plane='XY', depth=.35))]
    check(np.max(record('decal-miss')) < .01, 'Decal outside its projection box')
    wall.update(position=[0, 0, 0])
    decal = record('decal')
    check(np.min(decal) > .5 and np.allclose(decal, record('decal-capture', True), atol=.01),
          'Inconsistent surface projection')
    wall.update(position=[0, 0, 1.5])

    # Place the colored bars to the right of both sample sites, behind the distortion sprites.
    for name, x in [('RedWall', .39), ('GreenWall', -1.55)]:
        panel = panels[name]
        panel['components'][0]['data'].update(position=[x, 0, .5], rotation=[0, 0, 0, 1], scale=[.16, 1, 1])
        scene['entities'].append(panel)
    png(root / 'Assets/Textures/Positive.png', (255, 128, 0, 255))
    smoke['outputs'] = [dict(type='Distortion', textureGuid=texture, distortion=dict(pixels=0))]
    check(np.max(record('distort-zero')) < .01, 'Unexpected distortion at zero offset')
    smoke['outputs'][0]['distortion']['pixels'] = 40
    shifted = record('distort')
    captured = record('distort-capture', True)
    check(shifted[0, 0] > .5 and shifted[1, 1] > .5 and shifted[0, 1] < .01 and shifted[1, 0] < .01 and
          np.allclose(shifted, captured, atol=.03, rtol=.025), 'Distortion did not sample the expected opaque pixels')
    print('ParticleOutputs PASS lights, decal, distortion, forward, capture and controls')


def diagnostic_samples(executable,root,settings_path,report,results):
    path=root/'Assets/Particles/Smoke.particle'
    asset=read(path)
    emitter=asset['emitters'][0]
    emitter['backend']='GPU'
    settings=read(settings_path)
    config=read(root/'room.json')
    def record(name,view,capture=False):
        settings['transparency']['enabled']=capture
        write_json(settings_path,settings)
        config['particleLightingView']=view
        write_json(root/'room.json',config)
        write_json(path,asset)
        result=run(executable,root,name,report,True)
        results[name]=result
        write_json(report/'samples.json',results)
        particles=result['particles']
        check(particles['gpuPoints']==(0 if capture else 2) and particles['cpuExpandedPoints']==(2 if capture else 0),
              name+' wrong particle backend')
        print(name,result['sceneColor'],flush=True)
        return np.array(result['sceneColor'])
    base=record('normal',0)
    indirect=record('probe',8)
    check(np.allclose(base,indirect,atol=.003) and base[0,1]>.1 and base[1,0]>.1,
          'Probe-only does not agree with indirect lighting inside full coverage')
    check(np.allclose(indirect,record('probe-capture',8,True),atol=.003),'Capture probe mismatch')
    support=record('support',10)
    visible=record('visibility',11)
    check(np.min(support)>.4 and np.min(visible)>.2 and np.max(visible)<=1.001,'Invalid probe weights')
    check(np.allclose(record('large',12),[1,.35,.07],atol=.01),'Missing local sampling')
    emitter['initialize'][1]['size']['value']=.4
    check(np.allclose(record('small',12),[.08,.78,.9],atol=.01),'Missing vertex sampling')
    positive,negative=make_axis_maps(root/'Assets',right_only=True)
    emitter['outputs'][0]['sixWayLighting'].update(positiveAxesTextureGuid=positive,negativeAxesTextureGuid=negative)
    check(np.allclose(record('right',1),1,atol=.005) and np.allclose(record('left',4),0,atol=.005),
          'Orthogonal response mismatch')
    check(np.allclose(record('light-0',1000),1,atol=.005) and np.allclose(record('light-90',1090),0,atol=.005),
          'Rotating the diagnostic light did not track the selected axis')
    print('ParticleDiagnostic PASS world probe response, GPU, capture, support, visibility, sample path and rotation')


def gpu_pool_samples(executable, root, settings_path, baseline, report, results, reference=False, budget=0, forward=False):
    path = root / 'Assets/Particles/Smoke.particle'
    asset = read(path)
    emitter = asset['emitters'][0]
    surface = emitter['outputs'][0]
    config = read(root / 'room.json')
    settings = read(settings_path)

    def record(name, low, high, capture=False):
        settings['transparency']['enabled'] = capture
        write_json(settings_path, settings)
        config.update(expectedSurfaceInstances=low, maxSurfaceInstances=high, verifyParticleStreams=not capture,
                      expectedParticleDraws=2*len(emitter['outputs']))
        write_json(root / 'room.json', config)
        write_json(path, asset)
        result = run(executable, root, name, report, True)
        results[name] = result
        write_json(report / 'samples.json', results)
        p = result['particles']
        print(name, p, flush=True)
        if capture:
            check(p['instances'] == p['gpuPoints'] and not p['cpuExpandedPoints'] and
                  p['indirectDraws'] == p['draws'] and not p['sortedPoints'], 'Capture lost stable GPU order')
        else:
            check(p['instances'] == p['gpuPoints'] and not p['cpuExpandedPoints'] and
                  p['draws'] == p['verifiedCommands'] == p['indirectDraws'] and
                  p['verifiedInstances']+p['verifiedCulled'] == p['gpuPoints'] * len(emitter['outputs']) and
                  p['gpuPoints'] <= p['poolSlots'] < p['gpuPoints']*2, name + ' invalid draw or storage')
        return p

    emitter.update(backend='GPU')
    if not reference and not budget:
        record('fixed-sixway', 2, 2)
        fixed = np.asarray(results['fixed-sixway']['sceneColor'])
        check(fixed[0,1] > .1 and fixed[1,0] > .1 and fixed[0,0] < .01 and fixed[1,1] < .01,
              'Fixed six-way world-probe response missing')
        surface.update(renderSortMode='ByDistance')
        emitter['initialize'][0]['lifetime'] = dict(mode='RandomBetween', min=1.5, max=2.)
        emitter['update'] = [dict(module='GpuExpression', code='color.r *= 0.5; color.g *= 0.75;')]
        record('tinted-gi', 2, 2)
        if not forward: record('tinted-capture', 2, 2, True)
        expected = fixed * [.5, .75, 1.]
        for name in (['tinted-gi'] if forward else ['tinted-gi','tinted-capture']):
            check(np.allclose(results[name]['sceneColor'], expected, atol=.005), name + ' wrong six-way expression or GI')
        emitter['spawn']['bursts'] = [dict(time=t, count=n, cycles=1, interval=1)
                                      for t, n in [(0, 4097), (.25, 2051), (.5, 2045)]]
        emitter['maxParticles'] = 8193
        emitter['initialize'][0]['lifetime'] = dict(mode='RandomBetween', min=.35, max=1.65)
        emitter['initialize'][1]['size']['value'] = .018
        emitter['initialize'].append(dict(module='InitPositionOffset', minOffset=[-.36,-.36,0],
                                          maxOffset=[.36,.36,0], localCoordinates=False))
        # Three discrete depths intentionally produce stable ties across workgroups and bursts.
        emitter['update'] = [
            dict(module='UpdateSizeOverLifetime', curve=[dict(t=0.,value=.7),dict(t=1.,value=1.5)]),
            dict(module='GpuExpression', param=[.06,3.,0.,0.],
                 code='position.z = (seed * 3 - frac(seed * 3) - 1) * 0.25; position.x += sin(age * param.y + seed) * param.x;'),
            dict(module='GpuExpression', code='color.r = 0.4 + t; color.g = 1 - t * 0.6; color.a = 0.7; rotation += age;')]
        p = record('sorted-bursts', 8500, 16385)
        check(p['sortedPoints'] == p['programPoints'] == p['gpuPoints'] < p['poolSlots'] and
              p['gpuBatches'] == 6, 'Expected three partial pages per instance')
        emitter['outputs'].append(dict(type='Mesh', meshGuid=fixture_mesh(root), renderSortMode='None',
                                       lightingMode='UnlitFlipbook', textureGuid=surface['sixWayLighting']['positiveAxesTextureGuid']))
        p = record('mixed-order-mesh', 8500, 16385)
        check(p['sortedPoints'] == p['gpuPoints'] and p['draws'] == 4, 'Mesh did not share simulation')
        # Force more than 128 blocks, one partial final block, and both orderings.
        emitter['maxParticles'] = 32769
        emitter['spawn']['bursts'][0]['count'] = 32769
        emitter['spawn']['bursts'] = emitter['spawn']['bursts'][:1]
        emitter['initialize'][1]['size']['value'] = .01
        p = record('wide-prefix', 32770, 65537)
        check(p['poolSlots'] == 65538 and p['verifiedInstances'] == 2*p['gpuPoints'], 'Incomplete prefix or merge')
        emitter['outputs'].pop()
    # Reuse the project smoke initialization and age curves in the existing six-way fixture.
    # The original Volume output, start delay and turbulence stay untouched in the project.
    sample = read(baseline / 'Assets/Particles/VolumetricSmokeTest.particle')['emitters'][0]
    emitter.update(initialize=sample['initialize'], update=sample['update'], spawn=sample['spawn'], maxParticles=512)
    emitter['spawn']['rate'] = 2000
    emitter['initialize'][0]['lifetime'].update(min=.11, max=.56)
    emitter['update'][-1]['turbulence']['enabled'] = False
    emitter['update'].append(dict(module='GpuExpression', code='position.x += sin(age * 6 + seed) * 0.05; color.a *= 0.2;'))
    surface['renderSortMode'] = 'None'
    if not budget:
        p = record('smoke-rate', 550, 1024)
        check(p['gpuBatches'] > 8 and p['birthUploadBytes'] < p['poolSlots']*32 and p['programPoints'] == p['gpuPoints'] and p['sortedPoints'] == 0,
              'Rate pool failed to recycle or apply smoke curves')
    surface['renderSortMode'] = 'ByDistance'
    # Quantize to exercise equal-depth ties after page reclamation.
    emitter['update'][-1]['code'] += ' position.z = seed * 4 - frac(seed * 4) - 2;'
    if budget:
        settings['transparency']['captureBudgetMiB'] = budget
        name = 'smoke-capture-' + str(budget)
        record(name, 550, 1024, True)
        results[name]['captureBudgetMiB'] = budget
        write_json(report / 'samples.json', results)
        print(name, results[name]['sceneColor'])
        return
    record('smoke-rate-sorted', 550, 1024)
    if not forward: record('smoke-capture', 550, 1024, True)
    if reference:
        config.update(expandParticleReference=True, verifyParticleStreams=False)
        for capture, other in [(False, 'smoke-rate-sorted'), (True, 'smoke-capture')]:
            name = other + '-expanded'
            settings['transparency']['enabled'] = capture
            write_json(settings_path, settings)
            write_json(root / 'room.json', config)
            result = run(executable, root, name, report, True)
            p = result['particles']
            check(not p['gpuBatches'] and not p['indirectDraws'] and not p['cpuExpandedPoints'] and
                  p['instances'] == results[other]['particles']['instances'], 'Incorrect CPU reference')
            with Image.open(report / (name+'.png')) as img, Image.open(report / (other+'.png')) as original:
                diff = np.abs(np.array(img.convert('RGB'), dtype=np.int16) - np.array(original.convert('RGB'), dtype=np.int16))
                result['diff'] = dict(peak=int(diff.max()), pixels=int(np.count_nonzero(diff.max(axis=2)>3)))
            results[name] = result
            write_json(report / 'samples.json', results)
            print(name, result['sceneColor'], result['diff'], flush=True)
            check(np.allclose(result['sceneColor'], results[other]['sceneColor'], atol=.003) and
                  result['diff']['pixels'] < 30, name + ' CPU and GPU publication paths diverged')
        return
    names = ['sorted-bursts','smoke-rate','smoke-rate-sorted']
    if not forward: names.append('smoke-capture')
    for name in names:
        light = np.asarray(results[name]['sceneColor'])
        check(light[0,1] > .02 and light[1,0] > .02 and light[0,0] < .01 and light[1,1] < .01,
              name + ' lost directional probe lighting')
    print('GpuPool PASS fixed, burst, lifetime, ordered expressions, mixed mesh, rate and clipmap SixWayLit',
          'forward only' if forward else 'including capture')


def batch_samples(executable,root,settings_path,scene_path,report,results,sweep=False):
    path=root/'Assets/Particles/Smoke.particle'
    asset=read(path)
    emitter=asset['emitters'][0]
    out=emitter['outputs'][0]
    out.update(lightingMode='UnlitFlipbook',textureGuid=out.pop('sixWayLighting')['positiveAxesTextureGuid'])
    emitter['initialize'].extend([
        dict(module='InitPositionOffset',minOffset=[-.35,-.35,-.05],maxOffset=[.35,.35,.05],localCoordinates=False),
        dict(module='InitVelocity',mode='Box',minVelocity=[0,.4,0],maxVelocity=[0,.4,0])])
    emitter['update']=[dict(module='UpdateGravity',gravity=[0,-.3,0])]
    if not sweep:
        emitter['initialize'][0]['lifetime']['value'] = 2.
        emitter['update'].extend([
            dict(module='UpdateVelocityOverLifetime', drag=.35),
            dict(module='UpdateSizeOverLifetime', curve=[dict(t=0., value=.8), dict(t=1., value=1.4)]),
            dict(module='UpdateRotationOverLifetime', angularVelocity=dict(mode='Constant', value=75.)),
            dict(module='UpdateColorOverLifetime', scaleInitialAlpha=True, gradient=dict(stops=[
                dict(t=0., color=[1., .2, .05, 1.]), dict(t=1., color=[.05, .6, 1., .6])])),
            dict(module='UpdateAlphaFade', fadeIn=dict(enabled=True, durationMin=.55, durationMax=.55)),
            dict(module='UpdateSpriteAnim', columns=2, rows=2, fps=6.)])
    scene=read(scene_path)
    scene['entities']=[e for e in scene['entities'] if e['name'] not in ('RedWall','GreenWall')]
    write_json(scene_path,scene)
    job=read(root/'room.json')
    settings=read(settings_path)
    reference={}
    sizes = [(False, n) for n in (128, 1024, 4096, 32768)] if sweep else [(False,8193),(True,129)]
    for capture,n in sizes:
        route='capture' if capture else 'forward'
        settings['transparency']['enabled']=capture
        write_json(settings_path,settings)
        job['expectedSurfaceInstances']=n*2
        write_json(root/'room.json',job)
        emitter['maxParticles']=n
        emitter['spawn']['bursts'][0]['count']=n
        emitter['initialize'][1]['size']['value']=.055 if capture else .013
        for backend in (('CPU','GPU') if capture or sweep else ('CPU','GPU','Auto')):
            emitter['backend']=backend
            name=f'batch-{route}-{backend}' + (f'-{n}' if sweep else '')
            write_json(path,asset)
            result=run(executable,root,name,report,False)
            results[name]=result
            with Image.open(report/(name+'.png')) as image:
                rgb=np.asarray(image.convert('RGB')).astype('int16')
            p=result['particles']
            ys,xs=np.where(rgb.max(axis=2)>32)
            result['pixels']=int(xs.size)
            result['centerY']=float(np.mean(ys)) if ys.size else 0
            if backend=='CPU':
                reference[route]=rgb
            diff=np.abs(reference[route]-rgb)
            result['diff']=dict(peak=int(diff.max()),pixels=int(np.count_nonzero(diff.max(axis=2)>3)))
            write_json(report/'samples.json',results)
            print(name,result['pixels'],result['centerY'],result['diff'],p,flush=True)
            threshold = min(n//3, 1200) if sweep else 1200
            check(result['pixels']>threshold and 145<result['centerY']<178,name+' missing or stationary batch')
            check(result['diff']['pixels']<40,name+' CPU and GPU images differ')
            if backend=='CPU':
                check(p['gpuPoints']==0 and p['uploadBytes']>=n*2*48,name+' missing CPU reference')
            elif capture:
                check(p['gpuPoints']==0 and p['cpuExpandedPoints']==2*n,name+' missing capture expansion')
            else:
                check(p['gpuBatches']==2 and p['gpuPoints']==2*n and p['birthUploadBytes']==0 and
                      p['uploadBytes']<512 and not p['cpuExpandedPoints'] and p['indirectDraws']==2,name+' nonresident GPU output')
    print('ParticleBatch PASS', 'CPU vs GPU size sweep' if sweep else 'CPU vs GPU, Auto and capture expansion')


def fixture_mesh(root):
    # A folded triangle fan. Only the particle asset refers to this model.
    # Both sides have distinct depths, making the result distinguishable from a flat billboard.
    model = root / 'Assets/Models/ParticleShard.obj'
    model.write_text("""v -0.52 -0.44 -0.48
v 0.52 -0.44 -0.48
v 0 0.48 0.48
v 0 0 -0.1
vt 0 0
vt 1 0
vt 0.5 1
vt 0.5 0.5
vn 0 0 -1
f 1/1/1 4/4/1 2/2/1
f 2/2/1 4/4/1 3/3/1
f 3/3/1 4/4/1 1/1/1
""",encoding='utf-8')
    meta = read(root / 'Assets/Models/CrossingQuad.obj.meta')
    meta.update(guid=identifier(), subAssets={})
    meta['settings'].update(buildRayTracingData=False, keepCpuMeshData=False, loadMultiMesh=False)
    write_json(model.with_suffix('.obj.meta'),meta)
    return meta['guid']


def measure_mesh(report, name):
    with Image.open(report / (name+'.png')) as image:
        rgb = np.asarray(image.convert('RGB'))
    result = []
    for x in (253, 387):
        ys, xs = np.where(rgb[124:236,x-56:x+56].max(axis=2)>32)
        check(len(xs)>500,name+' missing mesh')
        w,h=int(np.ptp(xs)+1),int(np.ptp(ys)+1)
        top=float(xs[ys<=ys.min()+5].mean())
        bottom=float(xs[ys>=ys.max()-5].mean())
        result.append(dict(width=w,height=h,coverage=len(xs)/(w*h),skew=top-bottom))
    return result


def install_tinted_shader(root, shader):
    folder = root / 'Assets/Shaders/TintedParticle'
    folder.mkdir(parents=True)
    engine_particle = ENGINE / 'EngineAssets/Shaders/Particle'
    include = Path(os.path.relpath(engine_particle, folder)).as_posix()
    surface='return vec4(color.rgb*tint*inputs[3].x,color.a);'
    if shader.get('detailGuid') and shader.get('maskGuid'):
        surface=('vec4 d=texture(particleDetailTex,uv); vec4 m=texture(particleMaskTex,uv); '
                 'return vec4(d.rgb*tint*inputs[3].x*2.,color.a*m.a);')
    if 'bias' in shader.get('parameters',{}):
        surface=surface.replace('inputs[3].x','(inputs[3].x*inputs[3].y+inputs[3].z)')
    (folder/'Tint.glsl').write_text("""vec4 ShadeParticle(vec4 color, vec2 uv, vec3 position, vec4 inputs[4])
{
    vec3 tint=mix(inputs[0].rgb,inputs[2].rgb,smoothstep(.18,.4,length(uv-.5)));
    %s
}
""" % surface, encoding='utf-8')
    declarations = dict(tint=dict(slot=0, type='color', value=[1., 1., 1.]),
                        edge=dict(slot=2, type='color', value=[1., .3, .1]),
                        gain=dict(slot=3, type='float', value=1., min=0, max=2))
    if 'bias' in shader.get('parameters',{}):
        declarations['gain']['component']=0
        declarations.update(scale=dict(slot=3,component=1,type='float',value=0.),
                            bias=dict(slot=3,component=2,type='float',value=0.))
    for key, suffix, define in [('forward', '', ''), ('capture', 'Capture', '#define VANS_PARTICLE_CAPTURE'),
                                ('pathTracing', 'PT', '#define VANS_PT_PARTICLE')]:
        capture = key == 'capture'
        name = 'TintedParticle'+suffix
        program = dict(schemaVersion=1, name=name, kind='graphics', source=folder.relative_to(root).as_posix(),
                       passes=['transparencyCapture' if capture else 'transparent'], depthTest=True, depthWrite=False,
                       depthCompare='lessOrEqual', cull='none', alphaBlend=not capture, pushConstantSize=96 if capture else 80,
                       vertex=include+('/ParticleCapture.vert' if capture else '/Particle.vert'),
                       fragment=name+'.frag', parameters=declarations)
        if capture:
            program['colorAttachmentCount'] = 0
        shader[key+'Guid'] = identifier()
        write_json(folder/(name+'.vshader'), program)
        write_json(folder/(name+'.vshader.meta'), dict(guid=shader[key+'Guid'], importer='ShaderImporter',
                                                      version=1, settings={}, subAssets={}))
        (folder/(name+'.frag')).write_text(f"""#version 450
#extension GL_GOOGLE_include_directive : require
{define}
#include "{include}/ParticleProjectSurface.glsl"
#include "Tint.glsl"
""", encoding='utf-8')


def project_samples(executable, root, settings_path, report, results, trace=False, mesh=False):
    """Create actual project GLSL with named input reflection. Reuse the engine's particle pass wrappers."""
    path = root / 'Assets/Particles/Smoke.particle'
    asset = read(path)
    emitter = asset['emitters'][0]
    emitter['nodeId'] = 1
    for n, block in enumerate(emitter['initialize'], 2):
        block['nodeId'] = n
    out = emitter['outputs'][0]
    shader = {}
    out.update(nodeId=4, lightingMode='ProjectGLSL', projectShader=shader,
               textureGuid=out.pop('sixWayLighting')['positiveAxesTextureGuid'])
    if mesh:
        # The luminous side panels overlap the model silhouette in the binary mask.
        scene_path=root/read(root/'ForestProject.json')['defaultScene']
        scene=read(scene_path)
        scene['entities']=[e for e in scene['entities'] if e['name'] not in ('RedWall','GreenWall')]
        write_json(scene_path,scene)
        out.update(type='Mesh', meshGuid=fixture_mesh(root))
    shader['parameters'] = dict(gain=.1, tint=[.15, .4, 1.])
    asset['graph'] = dict(parameters=[dict(id=10, name='Gain', type='Float', value=.8)], expressions=[],
                          bindings=[dict(source=10, target=4, path='/projectShader/parameters/gain')])
    install_tinted_shader(root, shader)
    settings = read(settings_path)
    for route in ('forward', 'capture'):
        settings['transparency']['enabled'] = route == 'capture'
        write_json(settings_path, settings)
        for gain in ((.8,) if mesh else (.8, .4)):
            asset['graph']['parameters'][0]['value'] = gain
            write_json(path, asset)
            name = f'project-{route}-{int(10*gain)}'
            sample = run(executable, root, name, report, False)
            results[name] = sample
            if mesh:
                sample['models']=measure_mesh(report,name)
                write_json(report / 'samples.json', results)
                left,right=sample['models']
                check(all(.42<r['coverage']<.59 and 62<r['height']<85 for r in (left,right)), name+' wrong shape')
                check(10 < abs(left['skew']-right['skew']) < 46,name+' depth variation missing')
                check(all(rgb[2]>rgb[1]>rgb[0] for rgb in sample['sceneColor']), name+' lost project shader')
                if route=='capture':
                    for i,m in enumerate(sample['models']):
                        f=results['project-forward-8']['models'][i]
                        check(abs(m['coverage']-f['coverage'])<.03 and abs(m['skew']-f['skew'])<2, name+' route mismatch')
                continue
            write_json(report / 'samples.json', results)
            for rgb in sample['sceneColor']:
                check(np.allclose(rgb, np.array(shader['parameters']['tint'])*gain, atol=.01),
                      name+' shader parameter mismatch '+str(rgb))
    if mesh:
        print('ParticleMesh PASS project material, model dependency, perspective, forward and capture')
        return
    if trace:
        settings['transparency']['enabled'] = False
        write_json(settings_path, settings)
        results['pt'] = run(executable, root, 'project-pt', report, False)
        write_json(report / 'samples.json', results)
        for rgb in results['pt']['ptCenters']:
            check(rgb[2] > rgb[1] > rgb[0] and rgb[2] > 30, 'PT project material lost blue tint')
    print('ParticleProject PASS 3 project programs, two graph overrides, identical raster linear RGB')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--baseline-project', type=Path, required=True)
    parser.add_argument('--executable', type=Path, required=True)
    parser.add_argument('--report', type=Path, required=True)
    parser.add_argument('--scratch', type=Path, help='Existing parent for a fresh disposable test project')
    modes = parser.add_mutually_exclusive_group()
    parser.add_argument('--world-probes', action='store_true', help='Run the default scrolling world-probe suite')
    modes.add_argument('--region-filter', action='store_true', help='Verify isolation from local probe regions')
    modes.add_argument('--project-shader', action='store_true', help='Create project GLSL particles and bind named values')
    modes.add_argument('--material-preview', action='store_true', help='Check in-scene editor preview and teardown')
    modes.add_argument('--surface-outputs', action='store_true', help='Check light, decal and scene-color distortion')
    modes.add_argument('--lighting-views',action='store_true',help='Verify transient SixWayLit diagnostics and GPU particles')
    modes.add_argument('--batch-sweep', action='store_true', help='Compare CPU/GPU at four particle counts')
    modes.add_argument('--gpu-budget', type=int, choices=(256, 512, 1024), help='Test dense capture budget in MiB')
    modes.add_argument('--gpu-dense', action='store_true', help='Compare dense smoke with a CPU-expanded render snapshot')
    modes.add_argument('--gpu-pool-forward', action='store_true', help='Run GPU pool checks in ordinary raster only')
    modes.add_argument('--gpu-pool', action='store_true', help='Verify indirect arguments and all sorted GPU attributes')
    modes.add_argument('--device-batch', action='store_true', help='Compare CPU, GPU and Auto particle updates')
    modes.add_argument('--mesh', action='store_true', help='Load a model used exclusively by project shader particles')
    modes.add_argument('--project-pt', action='store_true', help='Include PT and return to raster after project GLSL tests')
    modes.add_argument('--lua', action='store_true', help='Drive one of two graph instances from a Lua component')
    modes.add_argument('--graph', action='store_true', help='Check graph-driven size and GI intensity')
    modes.add_argument('--trails', action='store_true', help='Check batched trajectory strips across transparency paths')
    modes.add_argument('--geometry', action='store_true', help='Check stretch and beam across surface shaders')
    modes.add_argument('--guard-band', action='store_true', help='Scroll a corner into the clipmap fade band')
    args = parser.parse_args()
    if args.project_pt or args.mesh:
        args.project_shader = True
    report = args.report.resolve()
    executable = args.executable.resolve(strict=True)
    report.mkdir(parents=True, exist_ok=False)
    results = {}
    with tempfile.TemporaryDirectory(prefix='SixWayRoom-', dir=args.scratch) as temp:
        root = Path(temp).resolve() / 'Project'
        create(args.baseline_project.resolve(strict=True), root, False, 48, True)
        project = read(root / 'ForestProject.json')
        settings_path = root / project['renderSettings']
        scene_path = root / project['defaultScene']
        if args.guard_band:
            scene = read(scene_path)
            scene['settings']['globalIllumination']['regions'][0]['gridDimensions'][0] = 12
            write_json(scene_path, scene)
        if args.region_filter:
            return region_samples(executable, root, settings_path, scene_path, report, results)
        if args.material_preview:
            return preview_samples(executable, root, settings_path, report, results)
        if args.surface_outputs:
            return output_samples(executable, root, settings_path, scene_path, report, results)
        if args.lighting_views:
            return diagnostic_samples(executable,root,settings_path,report,results)
        if args.gpu_pool or args.gpu_pool_forward or args.gpu_dense or args.gpu_budget:
            return gpu_pool_samples(executable, root, settings_path, args.baseline_project.resolve(), report, results,
                                    args.gpu_dense, args.gpu_budget, args.gpu_pool_forward)
        if args.device_batch or args.batch_sweep:
            return batch_samples(executable,root,settings_path,scene_path,report,results,args.batch_sweep)
        if args.project_shader:
            return project_samples(executable, root, settings_path, report, results, args.project_pt, args.mesh)
        if args.lua:
            return lua_samples(executable, root, scene_path, report, results)
        if args.graph:
            return graph_samples(executable, root, settings_path, report, results)
        if args.trails:
            return trail_samples(executable, root, settings_path, scene_path, report, results)
        if args.geometry:
            return geometry_samples(executable, root, settings_path, scene_path, report, results)
        def record(name):
            results[name] = run(executable, root, name, report)
            write_json(report / 'samples.json', results)

        record('forward')
        record('scroll')
        settings = read(settings_path)
        settings['transparency']['enabled'] = True
        write_json(settings_path, settings)
        record('capture')
        path = root / 'Assets/Particles/Smoke.particle'
        asset = read(path)
        outputs = asset['emitters'][0]['outputs']
        # Negative A is zero. A second, unlit surface must add a draw, no color
        # and no second copy of the geometry. Capture keeps separate motion data.
        outputs.append(dict(type='Billboard', lightingMode='UnlitFlipbook',
                            textureGuid=outputs[0]['sixWayLighting']['negativeAxesTextureGuid']))
        write_json(path, asset)
        record('multi-capture')
        settings['transparency']['enabled'] = False
        write_json(settings_path, settings)
        record('multi-forward')
        outputs.pop()
        lighting = outputs[0]['sixWayLighting']
        original = lighting.copy()
        positive, negative = make_axis_maps(root / 'Assets', right_only=True)
        lighting.update(positiveAxesTextureGuid=positive, negativeAxesTextureGuid=negative)
        write_json(path, asset)
        record('right')
        modules = asset['emitters'][0]['initialize']
        modules.append(dict(module='InitRotation', angle=dict(mode='Constant', value=180)))
        write_json(path, asset)
        record('rotated')
        modules.pop()
        outputs[0]['sixWayLighting'] = original
        write_json(path, asset)
        settings['transparency']['enabled'] = True
        write_json(settings_path, settings)
        scene = read(scene_path)
        a, b = [e['components'][1]['data'] for e in scene['entities'] if e['name'] in ('RedWall', 'GreenWall')]
        for key in ('materialOverrides', 'submeshMaterialOverrides'):
            a[key], b[key] = b[key], a[key]
        write_json(scene_path, scene)
        record('swapped')
        outputs[0]['sixWayLighting']['ambientIntensity'] = 0
        write_json(path, asset)
        record('off')
    validate(results)
    print(f'SixWayRoom PASS {len(results)} runs, fixed exposure, 16x16 RGB at both smoke centers')


if __name__ == '__main__':
    main()
