"""Compare existing profiler captures, reporting actual measurement scope."""
import argparse
import json
from pathlib import Path


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cloth',type=Path,required=True)
    parser.add_argument('--pbr',type=Path,required=True)
    parser.add_argument('--report',type=Path,required=True)
    args=parser.parse_args()
    captures=[json.loads((p/'profile_capture.json').read_text(encoding='utf-8')) for p in (args.cloth,args.pbr)]
    memory=[json.loads((p/'gpu_memory_snapshot.json').read_text(encoding='utf-8')) for p in (args.cloth,args.pbr)]
    if not all(c['accepted'] and c['phase']=='complete' and c['stableWindows']==3 and c['invalidFrames']==0 for c in captures):
        raise ValueError('Both captures must pass existing timing stability gates')
    scopes=['gpuTimestampSpanUs','GPU Graphics Queue/Raw Opaque Lighting Pass','GPU Graphics Queue/GBuffer Pass',
        'GPU Graphics Queue/DDGI.RayTrace','GPU Graphics Queue/Compute Between GBuffer And Deferred']
    comparisons={}
    for scope in scopes:
        values=[c['gpuTimestampSpanUs'] if scope=='gpuTimestampSpanUs' else c['gpuScopesUs'][scope] for c in captures]
        comparisons[scope]={}
        for key in ('median','p95'):
            cloth,pbr=(v[key] for v in values)
            comparisons[scope][key]=dict(cloth_ms=cloth/1000,pbr_ms=pbr/1000,delta_ms=(cloth-pbr)/1000,relative_delta=(cloth-pbr)/pbr)
    span=comparisons['gpuTimestampSpanUs']['p95']
    report=dict(scope='same geometry/lights; Cloth versus PBR optical paths, not old-Cloth regression or whole-engine equivalence',
        units='milliseconds',samples=[c['sampleCount'] for c in captures],observed_frames=[c['observedFrames'] for c in captures],
        scopes=comparisons,device_local_bytes=[m['deviceLocalAllocationBytes'] for m in memory],
        device_local_delta_bytes=memory[0]['deviceLocalAllocationBytes']-memory[1]['deviceLocalAllocationBytes'],
        observed_span_within_five_percent=span['relative_delta']<=.05,
        final_performance_acceptance='pending: this is PBR comparison, not the frozen old-Cloth baseline',
        limitations=['GPU timestamp span is the recorded scope envelope, not display cadence.',
            'PBR and Cloth have different BRDFs. This measures the complete chosen Cloth path overhead.',
            'SSR and GI work differ between materials; a lower total span cannot hide an increased Cloth lighting cost.',
            'Single device and sequential runs; repeat comparisons when changing shaders or resolving stability concerns.'])
    args.report.write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    print(json.dumps(report,indent=2))


if __name__=='__main__':main()
