"""阶段2二进制资产专项；不启动渲染、不读 EngineDoc 作为测试输入。"""
from pathlib import Path
import argparse, hashlib, json, math, struct

def load(path):
    raw=path.read_bytes()
    assert raw[:10]==b'VCLIP\0\1\0\0\0',path
    header_size,body_size=struct.unpack_from('<IQ',raw,10)
    assert len(raw)==22+header_size+body_size,path
    header=json.loads(raw[22:22+header_size]);body=raw[22+header_size:]
    bones=[];offset=0
    for b in header['bones']:
        rows=[]
        for _ in range(b['keyframeCount']):
            rows.append(struct.unpack_from('<11f',body,offset));offset+=44
        bones.append(rows)
    assert offset==len(body)
    return header,bones

def main():
    ap=argparse.ArgumentParser();ap.add_argument('--project',required=True,type=Path)
    ap.add_argument('--output',required=True,type=Path);args=ap.parse_args()
    root=args.project.resolve();candidate=root/'SourceAssets/WarehouseEnemy_20261205/Candidate'
    animator=json.loads((candidate/'Assets/Crowd/CitySample/TownJacket.vanimator').read_bytes())
    report=[]
    for clip in animator['clips']:
        if not clip['name'].startswith('PalmCancel_'):continue
        path=candidate/clip['asset']['pathHint'];header,tracks=load(path)
        assert abs(header['duration']-1)<1e-6
        maxnorm=0.;minqdot=1.
        for track in tracks:
            assert len(track)==61
            assert abs(track[0][0])<1e-6 and abs(track[-1][0]-1)<1e-6
            assert all(a[0]<b[0] for a,b in zip(track,track[1:]))
            for row in track:
                assert all(math.isfinite(x) for x in row)
                maxnorm=max(maxnorm,abs(math.sqrt(sum(x*x for x in row[4:8]))-1))
            for a,b in zip(track,track[1:]):
                minqdot=min(minqdot,sum(x*y for x,y in zip(a[4:8],b[4:8])))
        assert maxnorm<1e-5 and minqdot>=0
        meta=json.loads(path.with_suffix('.vclip.meta').read_bytes())
        assert meta['guid']==clip['asset']['guid']
        report.append({'clip':clip['name'],'bones':len(tracks),'frames':61,
                       'maxQuaternionNormError':maxnorm,'minimumAdjacentQuaternionDot':minqdot,
                       'sha256':hashlib.sha256(path.read_bytes()).hexdigest()})
    assert len(report)==4
    # 新 clip 身份必须在所有现有项目资产身份之外，且左右/早晚互不重复。
    guids=[c['asset']['guid'] for c in animator['clips'] if c['name'].startswith('PalmCancel_')]
    assert len(set(guids))==4
    owned={Path(c['asset']['pathHint']).with_suffix('.vclip.meta').as_posix():c['asset']['guid'] for c in animator['clips'] if c['name'].startswith('PalmCancel_')}
    for p in (root/'Assets').rglob('*.meta'):
        identity=json.loads(p.read_bytes()).get('guid')
        if identity in guids:
            assert owned.get(p.relative_to(root).as_posix())==identity,('duplicate asset identity',p)
    result={'scope':'offline binary asset invariants only; Lua/native/body-naturalness are untested',
            'passed':True,'clips':report}
    args.output.parent.mkdir(parents=True,exist_ok=True)
    args.output.write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')
    print(json.dumps({'passed':True,'clipCount':4,'framesPerClip':61,'nativeAcceptance':False}))

if __name__=='__main__':main()
