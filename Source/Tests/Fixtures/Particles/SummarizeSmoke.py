"""Summarize the raw, serialized Release captures from RunVolumeScene.py."""
import argparse
import csv
import json
from pathlib import Path

import numpy as np


def percentiles(values):
    return dict(zip(('p50','p95','p99','peak'),np.round(np.percentile(values,[50,95,99,100]),3).tolist()))


def summarize(path, skip):
    data=json.loads(path.read_text(encoding='utf-8'))
    timed=data['timings'][skip:]
    volumes=data['volumes']
    if not timed or not volumes:
        raise ValueError(f'{path}: no profiled frames after warmup')
    mode=path.name.removesuffix('-profile.json')
    job=data['config']
    if isinstance(job,str):
        job=json.loads((path.parent/(mode+'-job.json')).read_text(encoding='utf-8'))
    config=json.loads((path.parent/'settings.json').read_text(encoding='utf-8'))
    out=dict(scene=mode,profile=path.name,skip=skip,samples=len(timed),frames=len(volumes),
             resolution=config['outputResolution'],capture=config['transparency']['enabled'],
             validationRequested=not job.get('benchmark',False),comparable=all(r['comparable'] for r in timed))
    out['us']={k:percentiles([r[k] for r in timed]) for k in ('gpuUs','cpuUs')}
    out['us']['serialized']=percentiles(np.asarray(data['serializedFrameMs'][skip:])*1000.)
    for kind in ('cpuScopes','scopes'):
        keys=sorted({name for r in timed for name in r[kind]})
        out[kind]={name:percentiles([r[kind].get(name,0.) for r in timed]) for name in keys}
    out['firstImage']=next((v['frame'] for v in volumes if v['fine'] or v['coarse']),None)
    out['firstAllFine']=next((v['frame'] for v in volumes if v['fine'] and not v['missing']+v['coarse']+v['held']),None)
    out['peakBytes']={key:max(v[key] for v in volumes) for key in
                      ('allocations','blocks','heapUsage','heapBudget','hostBytes',
                       'textureBytes','lightingBytes','stagingBytes','tableBytes')}
    if 'screenBytes' in volumes[0]:
        out['peakBytes']['screenBytes']=max(v['screenBytes'] for v in volumes)
        out['screenExtent']=[volumes[-1]['screenWidth'],volumes[-1]['screenHeight']]
        out['historyFrames']=sum(v['historyUsed'] for v in volumes[skip:])
    for name,rows in [('all',volumes),('steady',volumes[skip:])]:
        out[name]={}
        for key in ('coarse','fine','distant','missing','held','canceled','throttled','corrupt','reads',
                    'readBytes','requestedBytes','uploadBytes','waitUs','decodeUs'):
            if key=='distant' and key not in rows[0]:
                continue  # Earlier captures did not distinguish LOD from I/O fallback.
            values=[r[key] for r in rows]
            out[name][key]=dict(percentiles(values),total=sum(values),frames=sum(x>0 for x in values))
    return out


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('reports',type=Path,nargs='+')
    parser.add_argument('--skip',type=int,default=32)
    parser.add_argument('--out',type=Path,required=True)
    args=parser.parse_args()
    if args.skip<0:
        parser.error('skip must be nonnegative')
    args.out.mkdir(parents=True,exist_ok=True)
    result={}
    for folder in args.reports:
        for path in sorted(folder.glob('*-profile.json')):
            name=path.relative_to(folder.parent).as_posix()
            result[name]=summarize(path,args.skip)
    if not result:
        parser.error('no profiles found')
    (args.out/'costs.json').write_text(json.dumps(result,indent=2),encoding='utf-8')
    scopes=['Smoke Moments','Particle Batch','Near Media Injection','Near Media Lighting',
            'Near Media Temporal','Near Media Integration','SVT Lighting','SVT Upload',
            'Scene Media Background','SVT Integrate','SVT Reconstruct','Raw Opaque Lighting Pass','Transparent PostProcess Pass',
            'Unified Transparency','Transparency Compact Replay']
    with (args.out/'costs.csv').open('w',encoding='utf-8-sig',newline='') as f:
        w=csv.writer(f)
        w.writerow(['profile','n','width','capture','validation','comparable']+
                   [f'{kind}_{pct}' for kind in ('gpuUs','cpuUs') for pct in ('p50','p95','p99','peak')]+
                   [k+'_p50_us' for k in scopes]+['VMA_peak_bytes','heap_peak_bytes','read_bytes','upload_bytes',
                                                  'steady_missing','steady_held','steady_coarse','errors',
                                                  'steady_distant','peak_volume_texture_bytes','peak_volume_lighting_bytes',
                                                  'screen_width','screen_height','peak_volume_screen_bytes','steady_history_frames'])
        for name,row in result.items():
            w.writerow([name,row['samples'],row['resolution']['width'],row['capture'],row['validationRequested'],row['comparable']]+
                       [row['us'][kind][pct] for kind in ('gpuUs','cpuUs') for pct in ('p50','p95','p99','peak')]+
                       [row['scopes'].get(k,{}).get('p50','') for k in scopes]+
                       [row['peakBytes']['allocations'],row['peakBytes']['heapUsage'],
                        row['all']['readBytes']['total'],row['all']['uploadBytes']['total'],
                        row['steady']['missing']['frames'],row['steady']['held']['frames'],
                        row['steady']['coarse']['frames'],row['all']['corrupt']['total'],
                        row['steady'].get('distant',{}).get('frames',''),
                        row['peakBytes']['textureBytes'],row['peakBytes']['lightingBytes'],
                        *row.get('screenExtent',['','']),row['peakBytes'].get('screenBytes',''),row.get('historyFrames','')])


if __name__=='__main__':
    main()
