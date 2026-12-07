"""Check receipts from one focused native run. Does not judge movement or camera quality."""
import argparse,json,re
from pathlib import Path

def check(d):
    run=json.loads((d/'run.json').read_bytes())
    case=run['fixture']['scenario']
    text=(d/'stdout.log').read_text('utf8',errors='replace')
    def rows(tag):
        return [dict(re.findall(r'(\w+)=([^ ]+)',s)) for s in text.splitlines() if '['+tag+']' in s]
    frames=rows('EnemyNativeFrame')
    hits=[r for r in rows('EnemyNativeReceipt') if 'hit' in r]
    shots=[r for r in rows('EnemyNativeReceipt') if r.get('enemyImpact')=='true']
    choices=rows('PalmChoice')
    checks=dict(clean=run['configRestored'] and run['editorClosed'] and run['exitCode']==run['recorderExit']==0
                and '[ERROR]' not in text and 'fixture_closed' in text and 'characterRestricted=false' in text,
                actualFrames=len(frames)>10,inputs=run['noRuntimeTeleport'] and run['noHitInjection'] and run['noComputerUse'])
    # Count contacts between actual starts, including reset boundaries. A later hit
    # by a new action must not be attributed to a previous interrupted attack.
    segments=text.split('[PalmChoice]')[1:]
    checks['once']=all(s.count('[EnemyNativeReceipt] hit=')<=1 for s in segments)
    if case=='interrupt_early':
        checks['bothInterrupts']=len(shots)>=2 and len(segments)>=2 and all(
            '[PalmCancel] reason=hit' in s and 'phase='+phase in s.split('[PalmCancel]',1)[1].splitlines()[0]
            and '[EnemyNativeReceipt] hit=' not in s for s,phase in zip(segments,['prepare','active']))
    elif case=='release_range':
        checks['tail']=any(f['phase']=='release_tail' and f['cancelReason']=='out_of_range' and f['restricted']=='false' for f in frames)
    elif case=='miss':
        checks['missAndReturn']=len(choices)>=2 and not hits and not any(f['restricted']=='true' for f in frames)
    elif case=='unreachable':
        checks['unreachable']=any(r['topology']=='partial' for r in rows('PalmPath')) and not choices and not hits and all(
            f['motion']=='Idle' and f['engaged']=='false' for f in frames if f['sense']=='seen')
    elif case=='disable':
        checks['disabled']='cleared memory/path/engagement, restored=true' in text and any(
            f['phase']=='target_unavailable' and f['motion']=='Idle' and f['engaged']=='false' for f in frames)
    elif case=='path_reset':
        checks['renewed']='stale intent retired' in text and 'topology=complete' in text.split('stale intent retired')[-1]
    elif case=='reset':
        checks['reset']=bool(hits) and 'oldActiveCount=0' in text and 'cleared_pending=true' in text and frames[-1]['safe']=='true/settled'
    elif case=='brake':
        checks['supported']='supported stop safe' in text and 'begin PalmStop_' in text and 'resumed after support' in text and bool(choices)
    elif case=='cross':
        checks['movingFirst']=bool(choices) and abs(float(choices[0]['cross']))>.35 and choices[0]['hand']=='r'
    elif case=='flank':
        checks['orientFirst']=bool(re.search(r'PalmSense\] orient.*begin PalmTurn180.*PalmSense\] seen.*PalmChoice',text,re.S))
    elif case=='cover':
        checks['lostAndReacquired']=bool(re.search(r'PalmSense\] last_seen.*PalmSense\] lost.*PalmSense\] seen.*PalmChoice',text,re.S)) and 'reached=7 ' in text
    elif case=='crouch':
        samples=rows('EnemyCrouch')
        checks['posture']=all(any(a<float(r['t'])<b and r['seen']==visible and r['crouch']==low for r in samples)
                              for a,b,visible,low in [(6,7,'false','true'),(8,10,'true','false'),(11,12,'false','true')])
    elif case in ('east','west','original'):
        checks['arrival']=bool(hits) and 'topology=complete' in text
    elif case.startswith('burst'):
        absorbed=text.count('[PalmImpact] absorbed')
        checks['resisted']=len(shots)>absorbed>0 and bool(hits)
        if '[EnemyBrace]' in text:
            checks['overlay']=len({r['handle'] for r in rows('EnemyBrace') if float(r['weight'])>.95})==absorbed
    report=dict(case=case,checks=checks,passed=all(checks.values()),hits=len(hits),realEnemyImpacts=len(shots),
                choices=[r['hand'] for r in choices],scope='Recorded gameplay facts only. Inspect original motion separately.')
    (d/'receipt-check.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf8')
    print(d.name,report['passed'],[k for k,v in checks.items() if not v])
    return report['passed']

if __name__=='__main__':
    p=argparse.ArgumentParser()
    p.add_argument('runs',type=Path,nargs='+')
    raise SystemExit(int(not all([check(d) for d in p.parse_args().runs])))
