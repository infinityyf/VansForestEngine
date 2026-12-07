"""Extract at most six exact decoded native frames; no generated/retimed media.

Event-to-video timing is approximate observed wall time, not a same-frame engine
evaluation proof. The original continuous WGC video remains the review source.
"""
from pathlib import Path
import argparse, gzip, hashlib, json, sys
sys.dont_write_bytecode=True
from prepare_native import json_bytes, load, sha


def main():
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('--run',type=Path,required=True);parser.add_argument('--media-root',type=Path,required=True)
    parser.add_argument('--holster-review',action='store_true');args=parser.parse_args()
    report=load(args.run/'run.json');video=args.run/'native_window.mp4';assert video.exists()
    assert sha(video.read_bytes())==report['videoSHA256'],'Original video changed'
    sys.path.insert(0,str(args.media_root));import av
    event_path=args.run/report['eventFile']
    raw=gzip.decompress(event_path.read_bytes())if event_path.suffix=='.gz'else event_path.read_bytes()
    events=[json.loads(line)for line in raw.decode('utf-8').splitlines()if line]
    start=report['recordStartUnix'];wanted=[]
    for kind in ['acquired','contact_started','holster_contact','guard_opened','lever_receipt','released','entry_stopped']:
        matching=[e for e in events if e['kind']==kind]
        if matching:
            e=matching[0];wanted.append((kind,max(0.,e['observedUnix']-start),e.get('session')))
    paired=[e for e in events if e['kind']=='lever_receipt']
    if len(paired)>1 and len(wanted)<6:
        e=paired[-1];wanted.append(('second_empty_lamp_lever',max(0.,e['observedUnix']-start),e.get('session')))
    if args.holster_review:
        h=next(row for row in wanted if row[0]=='holster_contact')
        wanted=[row for row in wanted if row[0]not in ['acquired','contact_started']]
        wanted.extend([('holster_before',max(0.,h[1]-.18),h[2]),('holster_after',h[1]+.20,h[2])])
    assert len(wanted)<=6,'Keep only acceptance-essential keyframes'
    if not wanted:wanted=[('failure_context',2.,None)]
    selected={};previous=None
    with av.open(str(video))as container:
        for frame in container.decode(video=0):
            time=float(frame.time or 0)
            for name,target,session in wanted:
                if name in selected:continue
                if time>=target:
                    chosen=previous if previous is not None and abs(previous[0]-target)<abs(time-target)else(time,frame.to_image())
                    dest=args.run/f'key_{name}.png';chosen[1].save(dest,compress_level=6)
                    selected[name]={'path':str(dest),'ptsSeconds':chosen[0],'requestedApproxSeconds':target,'session':session,'sha256':sha(dest.read_bytes())}
            if len(selected)==len(wanted):break
            previous=(time,frame.to_image())
    assert selected,'No decodable native keyframe'
    output={'date':'2026-12-05','type':'Native WGC keyframes','sourceVideo':str(video),'sourceSHA256':report['videoSHA256'],
            'generatedFrames':False,'retimed':False,'resized':False,'keyframes':selected,
            'timingLimit':'Host-observed event log time plus WGC startup/poll delay; exact contact is judged in continuous native video and actual held-contact receipts.',
            'naturalnessAccepted':False}
    (args.run/'keyframes.json').write_bytes(json_bytes(output));print(json.dumps(output))


if __name__=='__main__':main()
